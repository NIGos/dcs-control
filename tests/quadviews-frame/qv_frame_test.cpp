// Whole frames through the built Quad Views DLL, on a WARP device before a pretend runtime: one sharpened picture for
// both eyes (dcsvr_shared_sharpening, patch 0046) against a picture per eye. Every image the layer submits must be the
// same to the byte, and the sharpened pictures must take the memory the key promises.
// Usage: qv_frame_test <layer.dll> <empty folder>          every case, key 0 and key 1, each in a process of its own
//        qv_frame_test <layer.dll> <folder> <case> <file>  one of them (settings.cfg in <folder>), its result to <file>
#include "../quadviews-locate/pretend_runtime.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
    struct Size {
        uint32_t w, h;
    };
    struct Case {
        const wchar_t* name;
        const char* settings;
        Size focus[2], periphery[2];
        bool resize;        // the swapchains made again at another size after three frames, and back after six
        uint64_t saved;     // bytes of sharpened pictures the key saves in the last frame
        const char* says;   // what the log says with the key on ("" nothing)
    };
#define COMMON "smoothen_focus_view_edges=0.2\ndcsvr_sharpen_taper=1\n"
    constexpr uint64_t Texels(Size s) { return uint64_t(s.w) * s.h * 8; }
    constexpr Size F{620, 612}, P{402, 394}, F2{556, 612}, P2{370, 394};
    const Case Cases[] = {
        {L"round", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\n", {F, F}, {P, P}, false,
         Texels(F) + Texels(P), "one for both eyes"},
        {L"wide-shape", COMMON "sharpen_focus_view=0.4\nfocus_view_shape=8\ndcsvr_periphery_sharpen=0.3\n", {F, F}, {P, P}, false,
         Texels(F) + Texels(P), "one for both eyes"},
        {L"rectangle", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=0\ndcsvr_periphery_sharpen=0.3\n", {F, F}, {P, P}, false,
         Texels(F) + Texels(P), "one for both eyes"},
        {L"focus-only", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0\n", {F, F}, {P, P}, false, Texels(F),
         "one for both eyes"},
        {L"periphery-only", COMMON "sharpen_focus_view=0\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\n", {F, F}, {P, P}, false,
         Texels(P), "one for both eyes"},
        {L"nothing-sharpened", COMMON "sharpen_focus_view=0\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0\n", {F, F}, {P, P}, false, 0, ""},
        {L"other-right-eye", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\n", {F, F2}, {P, P2}, false, 0,
         "the right eye's own (another size)"},
        {L"resized", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\n", {F, F}, {P, P}, true,
         Texels(F) + Texels(P), "one for both eyes"},
        {L"stability", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\ndcsvr_temporal=1\ndcsvr_temporal_tau_ms=40\n",
         {F, F}, {P, P}, false, Texels(F) + Texels(P), "one for both eyes"},
        {L"two-layers", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\n",
         {F, F}, {P, P}, false, Texels(F) + Texels(P), "one for both eyes"},
    };
    constexpr int Frames = 9;

    ComPtr<ID3D11Device> g_device;
    ComPtr<ID3D11DeviceContext> g_context;

    // The live sharpened pictures (half float, read and written by compute, one of the views' sizes): a tag on each
    // texture that goes with it.
    std::map<const void*, uint64_t> g_live;
    struct Tag : IUnknown {
        ULONG refs = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { return *out = nullptr, E_NOINTERFACE; }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG left = --refs;
            if (!left) {
                g_live.erase(this);
                delete this;
            }
            return left;
        }
    };
    const GUID TagId = {0x5d0c1f0a, 0x3a53, 0x4be1, {0x9c, 0x11, 0x20, 0x46, 0x4b, 0x34, 0x01, 0x02}};
    using CreateTexture2DFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
    CreateTexture2DFn g_createTexture = nullptr;
    HRESULT STDMETHODCALLTYPE CountedCreateTexture2D(ID3D11Device* device, const D3D11_TEXTURE2D_DESC* desc,
                                                     const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D** texture) {
        const HRESULT hr = g_createTexture(device, desc, data, texture);
        if (SUCCEEDED(hr) && texture && *texture && desc->Format == DXGI_FORMAT_R16G16B16A16_FLOAT && (desc->BindFlags & D3D11_BIND_UNORDERED_ACCESS)) {
            Tag* tag = new Tag;
            g_live[tag] = uint64_t(desc->Width) * desc->Height * desc->ArraySize * 8;
            (*texture)->SetPrivateDataInterface(TagId, tag);
            tag->Release();
        }
        return hr;
    }
    void CountTextures() {
        void** table = *reinterpret_cast<void***>(g_device.Get());
        DWORD old = 0;
        Need(VirtualProtect(&table[5], sizeof(void*), PAGE_READWRITE, &old), "the device's table");
        g_createTexture = reinterpret_cast<CreateTexture2DFn>(table[5]);
        table[5] = reinterpret_cast<void*>(CountedCreateTexture2D);
        VirtualProtect(&table[5], sizeof(void*), old, &old);
    }

    struct Chain {
        XrSwapchainCreateInfo info{};
        std::vector<ComPtr<ID3D11Texture2D>> images;
        uint32_t next = 0, last = 0;
    };
    std::map<XrSwapchain, std::unique_ptr<Chain>> g_chains;
    uint64_t g_handles = 100;
    std::vector<uint8_t> g_out;  // every texel the layer submitted, frame after frame
    int g_submitted = 0;

    XrResult XRAPI_CALL MakeChain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* chain) {
        auto made = std::make_unique<Chain>();
        made->info = *info;
        made->info.next = nullptr;
        for (int i = 0; i < 3; i++) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = info->width;
            desc.Height = info->height;
            desc.ArraySize = info->arraySize;
            desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;  // as the runtimes make them
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> image;
            if (FAILED(g_device->CreateTexture2D(&desc, nullptr, image.GetAddressOf()))) return XR_ERROR_RUNTIME_FAILURE;
            made->images.push_back(image);
        }
        *chain = (XrSwapchain)++g_handles;
        g_chains[*chain] = std::move(made);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL DropChain(XrSwapchain chain) { return g_chains.erase(chain) ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID; }
    XrResult XRAPI_CALL ChainImages(XrSwapchain chain, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* images) {
        Chain& c = *g_chains.at(chain);
        *count = static_cast<uint32_t>(c.images.size());
        for (uint32_t i = 0; images && i < capacity && i < *count; i++)
            reinterpret_cast<XrSwapchainImageD3D11KHR*>(images)[i].texture = c.images[i].Get();
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL Acquire(XrSwapchain chain, const XrSwapchainImageAcquireInfo*, uint32_t* index) {
        Chain& c = *g_chains.at(chain);
        *index = c.last = c.next;
        c.next = (c.next + 1) % static_cast<uint32_t>(c.images.size());
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL WaitImage(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
    XrResult XRAPI_CALL ReleaseImage(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return XR_SUCCESS; }

    void ReadImage(const XrSwapchainSubImage& sub) {
        Chain& c = *g_chains.at(sub.swapchain);
        ID3D11Texture2D* image = c.images[c.last].Get();
        D3D11_TEXTURE2D_DESC desc{};
        image->GetDesc(&desc);
        const UINT slice = sub.imageArrayIndex;
        desc.ArraySize = 1;
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        Need(SUCCEEDED(g_device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf())), "a read-back texture");
        g_context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, image, slice, nullptr);
        D3D11_MAPPED_SUBRESOURCE map{};
        Need(SUCCEEDED(g_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)), "the read-back");
        for (UINT y = 0; y < desc.Height; y++) {
            const uint8_t* row = static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch;
            g_out.insert(g_out.end(), row, row + size_t(desc.Width) * 4);
        }
        g_context->Unmap(staging.Get(), 0);
    }
    XrResult XRAPI_CALL Submit(XrSession, const XrFrameEndInfo* frame) {
        g_submitted++;
        for (uint32_t i = 0; i < frame->layerCount; i++) {
            const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(frame->layers[i]);
            for (uint32_t v = 0; v < layer->viewCount; v++) ReadImage(layer->views[v].subImage);
        }
        return XR_SUCCESS;
    }

    // A picture of its own for every frame and view: hard edges and noise, so the sharpening changes nearly every texel
    // and a texel of the other eye cannot pass for the right one.
    std::vector<uint8_t> Picture(Size s, uint32_t seed) {
        std::vector<uint8_t> p(size_t(s.w) * s.h * 4);
        uint32_t r = seed * 2654435761u + 1;
        for (uint32_t y = 0; y < s.h; y++)
            for (uint32_t x = 0; x < s.w; x++) {
                r = r * 1664525u + 1013904223u;
                const uint32_t block = ((x + seed * 5) / 7 + (y + seed * 3) / 9) & 1 ? 150 : 40;
                uint8_t* t = &p[(size_t(y) * s.w + x) * 4];
                for (int c = 0; c < 3; c++) t[c] = static_cast<uint8_t>(block + ((r >> (8 + 6 * c)) & 63) + seed % 13);
                t[3] = 255;
            }
        return p;
    }

    int One(wchar_t** argv) {
        const Case* test = nullptr;
        for (const Case& c : Cases)
            if (!wcscmp(c.name, argv[3])) test = &c;
        Need(test, "a known case");
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", (std::wstring(argv[2]) + L"\\settings.cfg").c_str());
        g_createSwapchain = MakeChain;
        g_destroySwapchain = DropChain;
        g_swapchainImages = ChainImages;
        g_acquireImage = Acquire;
        g_waitImage = WaitImage;
        g_releaseImage = ReleaseImage;
        g_endFrame = Submit;
        const Layer layer = StartLayer(argv[1]);
        GET(xrGetSystem);
        GET(xrEnumerateViewConfigurationViews);
        GET(xrCreateSession);
        GET(xrBeginSession);
        GET(xrLocateViews);
        GET(xrWaitFrame);
        GET(xrBeginFrame);
        GET(xrEndFrame);
        GET(xrCreateSwapchain);
        GET(xrDestroySwapchain);
        GET(xrEnumerateSwapchainImages);
        GET(xrAcquireSwapchainImage);
        GET(xrWaitSwapchainImage);
        GET(xrReleaseSwapchainImage);
        GET(xrDestroySession);
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(layer.instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");
        uint32_t views = 0;
        XrViewConfigurationView config[4];
        for (auto& v : config) v = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
        Need(xrEnumerateViewConfigurationViews(layer.instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, 4, &views, config) == XR_SUCCESS &&
                 views == 4, "four views are offered");
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, g_device.GetAddressOf(), nullptr,
                                         g_context.GetAddressOf())), "a WARP device");
        CountTextures();
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, g_device.Get()};
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        XrSession session = XR_NULL_HANDLE;
        Need(xrCreateSession(layer.instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
        Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");

        XrSwapchain chains[4]{};
        Size sizes[4]{};
        const auto makeChains = [&](bool other) {
            for (int v = 0; v < 4; v++) {
                if (chains[v]) Need(xrDestroySwapchain(chains[v]) == XR_SUCCESS, "a swapchain is destroyed");
                sizes[v] = v < 2 ? test->periphery[v] : test->focus[v - 2];
                if (other) sizes[v] = {sizes[v].w - 60, sizes[v].h - 44};
                XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
                info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
                info.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
                info.width = sizes[v].w;
                info.height = sizes[v].h;
                Need(xrCreateSwapchain(session, &info, &chains[v]) == XR_SUCCESS, "a swapchain is made");
            }
        };
        makeChains(false);
        for (int f = 0; f < Frames; f++) {
            if (test->resize && (f == 3 || f == 6)) makeChains(f == 3);
            XrFrameState frameState{XR_TYPE_FRAME_STATE};
            Need(xrWaitFrame(session, nullptr, &frameState) == XR_SUCCESS && xrBeginFrame(session, nullptr) == XR_SUCCESS, "a frame begins");
            const XrTime time = 1'000'000'000 + f * 11'000'000ll;
            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, time, (XrSpace)3};
            XrViewState state{XR_TYPE_VIEW_STATE};
            XrView located[4];
            for (XrView& v : located) v = {XR_TYPE_VIEW};
            uint32_t count = 0;
            Need(xrLocateViews(session, &locate, &state, 4, &count, located) == XR_SUCCESS && count == 4, "four views located");
            XrCompositionLayerProjectionView submitted[4];
            for (int v = 0; v < 4; v++) {
                uint32_t index = 0;
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
                Need(xrAcquireSwapchainImage(chains[v], nullptr, &index) == XR_SUCCESS && xrWaitSwapchainImage(chains[v], &wait) == XR_SUCCESS, "an image is acquired");
                uint32_t images = 0;
                XrSwapchainImageD3D11KHR textures[3]{{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}};
                Need(xrEnumerateSwapchainImages(chains[v], 3, &images, reinterpret_cast<XrSwapchainImageBaseHeader*>(textures)) == XR_SUCCESS && index < images, "its images");
                g_context->UpdateSubresource(textures[index].texture, 0, nullptr, Picture(sizes[v], uint32_t(f * 4 + v)).data(), sizes[v].w * 4, 0);
                Need(xrReleaseSwapchainImage(chains[v], nullptr) == XR_SUCCESS, "it is released");
                submitted[v] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, located[v].pose, located[v].fov,
                                {chains[v], {{0, 0}, {int32_t(sizes[v].w), int32_t(sizes[v].h)}}, 0}};
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, 0, (XrSpace)3, 4, submitted};
            const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)};
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, time, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, layers};
            Need(xrEndFrame(session, &end) == XR_SUCCESS, "the frame is submitted");
            g_context->Flush();
        }
        Need(g_submitted == Frames, "every frame reached the runtime");
        uint64_t live = 0;
        for (const auto& texture : g_live) live += texture.second;
        xrDestroySession(session);
        g_context->ClearState();
        g_context->Flush();
        uint64_t left = 0;
        for (const auto& texture : g_live) left += texture.second;
        std::ofstream file(argv[4], std::ios::binary);
        file.write(reinterpret_cast<const char*>(&live), sizeof(live));
        file.write(reinterpret_cast<const char*>(&left), sizeof(left));
        file.write(reinterpret_cast<const char*>(g_out.data()), std::streamsize(g_out.size()));
        return file.good() ? 0 : 1;
    }

    struct Result {
        uint64_t live = 0, left = 0;
        std::vector<uint8_t> out;
        std::string log;
    };
    std::string ReadAll(const std::wstring& path) {
        std::ifstream f(path.c_str(), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    }
    void WriteText(const std::wstring& path, const std::string& text) { std::ofstream(path.c_str(), std::ios::binary) << text; }

    bool Run(const wchar_t* dll, const std::wstring& folder, const Case& c, int key, Result& r) {
        const std::wstring own = folder + L"\\" + c.name + (key ? L"-1" : L"-0");
        CreateDirectoryW(own.c_str(), nullptr);
        CreateDirectoryW((own + L"\\Quad-Views-Foveated").c_str(), nullptr);
        const std::wstring result = own + L"\\result.bin", log = own + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log";
        DeleteFileW(result.c_str());
        DeleteFileW(log.c_str());
        // Key 0 leaves it out: a settings file from before it.
        WriteText(own + L"\\settings.cfg", std::string(c.settings) + (key ? "dcsvr_shared_sharpening=1\n" : ""));
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + dll + L"\" \"" + own + L"\" " + c.name + L" \"" + result + L"\"";
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION process{};
        fflush(stdout);
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process)) return false;
        const bool ended = WaitForSingleObject(process.hProcess, 120'000) == WAIT_OBJECT_0;
        DWORD code = 1;
        if (ended) GetExitCodeProcess(process.hProcess, &code);
        else TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        r.log = ReadAll(log);
        const std::string bytes = ReadAll(result);
        DeleteFileW(result.c_str());
        if (code != 0 || bytes.size() < 16) {
            printf("the run ended with %lu; its log:\n%s\n", code, r.log.c_str());
            return false;
        }
        memcpy(&r.live, bytes.data(), 8);
        memcpy(&r.left, bytes.data() + 8, 8);
        r.out.assign(bytes.begin() + 16, bytes.end());
        return true;
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 5) return One(argv);
    Need(argc == 3, "usage: qv_frame_test <layer.dll> <folder>");
    CreateDirectoryW(argv[2], nullptr);
    std::map<std::wstring, std::vector<uint8_t>> outputs;
    for (const Case& c : Cases) {
        char name[64]{};
        WideCharToMultiByte(CP_UTF8, 0, c.name, -1, name, sizeof(name), nullptr, nullptr);
        const std::string n = std::string(name) + ": ";
        Result off, on;
        if (!Run(argv[1], argv[2], c, 0, off) || !Run(argv[1], argv[2], c, 1, on)) {
            Check(false, n + "both runs end well");
            continue;
        }
        size_t different = off.out.size() == on.out.size() ? 0 : ~size_t(0);
        if (!different)
            for (size_t i = 0; i < off.out.size(); i++) different += off.out[i] != on.out[i];
        char text[256];
        snprintf(text, sizeof(text), "%zu bytes in %d frames, %zu differ", on.out.size(), Frames, different);
        Check(!on.out.empty() && different == 0, n + "the submitted images are the same: " + text);
        snprintf(text, sizeof(text), "%.2f MB of sharpened pictures against %.2f MB, %.2f MB less", on.live / 1e6, off.live / 1e6, (double(off.live) - double(on.live)) / 1e6);
        Check(off.live - on.live == c.saved, n + text);
        Check(off.left == 0 && on.left == 0, n + "none is left after the session");
        Check(off.log.find("picture made") == std::string::npos, n + "without the key the log says nothing of it");
        if (*c.says) Check(on.log.find(c.says) != std::string::npos, n + "the log says \"" + c.says + "\"");
        else Check(on.log.find("picture made") == std::string::npos, n + "nothing is made");
        outputs[c.name] = std::move(off.out);
    }
    // The comparison can see the sharpening at all: with it off (either one) the images are others.
    const auto differ = [&](const wchar_t* a, const wchar_t* b) { return !outputs[a].empty() && !outputs[b].empty() && outputs[a] != outputs[b]; };
    Check(differ(L"round", L"focus-only") && differ(L"round", L"periphery-only") && differ(L"focus-only", L"nothing-sharpened") &&
              differ(L"periphery-only", L"nothing-sharpened"), "each sharpening changes the submitted images");
    printf(g_failed ? "qv_frame_test: %d check(s) failed\n" : "qv_frame_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
