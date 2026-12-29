// The soft edge of "Fast head-turn compensation" (dcsvr_edge_rim, native/quadviews/dcsvr_edge_rim.h, docs/EDGE_LEAD.md): whole frames through
// the built Quad Views DLL, on a WARP device before a pretend runtime (on the graphics card with
// DCSVR_QV_HARDWARE=1).
//   - The pixels it adds and the field of view that belongs to them (no DLL).
//   - At a Pimax Crystal Super's size: without the key and with 0 every submitted byte is the same; with 2 the picture itself
//     is (99.9 % of the bytes, the rest one step), the soft edge is no darker and no brighter than the picture beside it, begins
//     in its colour, has no steps, and the submitted field of view is wider by exactly its pixels.
//   - Off and on again in flight; none where the runtime hides the view's edges, says the field of view cannot change, or
//     takes no wider image; a picture enlarged by stereo_output_multiplier that it refuses comes at the recommended size; none for a frame with depth.
// Usage: qv_rim_test <layer.dll> <folder>                 everything, each case in a process of its own
//        qv_rim_test <layer.dll> <folder> <case> <file>   one case, its images to <file>
#include "../quadviews-locate/pretend_runtime.h"
#include "dcsvr_edge_rim.h"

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
    constexpr double Degree = 57.29577951308232;
    constexpr double Left = 1.5293, Right = 1.0324, High = 1.2648;  // tangents, the left eye's; the right eye mirrors them
    constexpr Size Full{5424, 5356}, Small{600, 592};

    ComPtr<ID3D11Device> g_device;
    ComPtr<ID3D11DeviceContext> g_context;
    struct Chain {
        Size size{};
        ComPtr<ID3D11Texture2D> image;
    };
    std::map<XrSwapchain, std::unique_ptr<Chain>> g_chains;
    uint64_t g_handles = 100;
    uint32_t g_widest = 16384;  // a wider image is refused
    bool g_mesh = false, g_fixedFov = false;
    int g_read = 0;  // images are read back in this frame

    struct Shown {
        XrFovf fov{};
        XrRect2Di rect{};
        Size image{};
        std::vector<uint32_t> texels;
        uint32_t At(uint32_t x, uint32_t y) const { return texels[size_t(y) * image.w + x]; }
    } g_shown[2];

    XrResult XRAPI_CALL MakeChain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* chain) {
        if (info->width > g_widest) return XR_ERROR_SIZE_INSUFFICIENT;
        auto made = std::make_unique<Chain>();
        made->size = {info->width, info->height};
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_TYPELESS, info->width, info->height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        if (FAILED(g_device->CreateTexture2D(&desc, nullptr, &made->image))) return XR_ERROR_RUNTIME_FAILURE;
        *chain = (XrSwapchain)++g_handles;
        g_chains[*chain] = std::move(made);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL DropChain(XrSwapchain chain) { return g_chains.erase(chain) ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID; }
    XrResult XRAPI_CALL ChainImages(XrSwapchain chain, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* images) {
        *count = 1;
        if (images && capacity) reinterpret_cast<XrSwapchainImageD3D11KHR*>(images)->texture = g_chains.at(chain)->image.Get();
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL Acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t* index) { return *index = 0, XR_SUCCESS; }
    XrResult XRAPI_CALL WaitImage(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
    XrResult XRAPI_CALL ReleaseImage(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return XR_SUCCESS; }

    XrResult XRAPI_CALL Submit(XrSession, const XrFrameEndInfo* frame) {
        Need(frame->layerCount == 1, "one layer is submitted");
        const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(frame->layers[0]);
        Need(layer->viewCount == 2, "with two views");
        for (uint32_t eye = 0; eye < 2; eye++) {
            const Chain& c = *g_chains.at(layer->views[eye].subImage.swapchain);
            Shown& s = g_shown[eye];
            s.fov = layer->views[eye].fov;
            s.rect = layer->views[eye].subImage.imageRect;
            s.image = c.size;
            s.texels.clear();
            if (!g_read) continue;
            const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_TYPELESS, c.size.w, c.size.h, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
            ComPtr<ID3D11Texture2D> staging;
            D3D11_MAPPED_SUBRESOURCE map{};
            Need(SUCCEEDED(g_device->CreateTexture2D(&desc, nullptr, &staging)), "a read-back texture");
            g_context->CopyResource(staging.Get(), c.image.Get());
            Need(SUCCEEDED(g_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)), "the read-back");
            s.texels.resize(size_t(c.size.w) * c.size.h);
            for (uint32_t y = 0; y < c.size.h; y++) memcpy(&s.texels[size_t(y) * c.size.w], static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch, size_t(c.size.w) * 4);
            g_context->Unmap(staging.Get(), 0);
        }
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL Mesh(XrSession, XrViewConfigurationType, uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR* mask) {
        mask->vertexCountOutput = mask->indexCountOutput = g_mesh ? 3 : 0;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL Properties(XrInstance, XrSystemId, XrViewConfigurationType type, XrViewConfigurationProperties* properties) {
        properties->viewConfigurationType = type;
        properties->fovMutable = g_fixedFov ? XR_FALSE : XR_TRUE;
        return XR_SUCCESS;
    }
    PFN_xrVoidFunction More(const char* name) {
        if (!strcmp(name, "xrGetVisibilityMaskKHR")) return reinterpret_cast<PFN_xrVoidFunction>(Mesh);
        if (!strcmp(name, "xrGetViewConfigurationProperties")) return reinterpret_cast<PFN_xrVoidFunction>(Properties);
        return nullptr;
    }

    // Smooth, with blocks: never darker than 40 nor brighter than 215.
    std::vector<uint32_t> Picture(Size s, uint32_t seed) {
        std::vector<uint32_t> p(size_t(s.w) * s.h);
        for (uint32_t y = 0; y < s.h; y++)
            for (uint32_t x = 0; x < s.w; x++) {
                uint32_t texel = 0xff000000u;
                const int block = ((x * 40 / s.w + seed) ^ (y * 40 / s.h)) & 1 ? 20 : 0;
                for (int c = 0; c < 3; c++) {
                    const double wave = std::sin(9.0 * x / s.w + c + seed) + std::sin((11.0 + 2 * c) * y / s.h);
                    texel |= uint32_t(std::lround(117 + 38 * wave) + block) << (8 * c);
                }
                p[size_t(y) * s.w + x] = texel;
            }
        return p;
    }

    struct Case {
        const wchar_t* name;
        const char* key;  // the settings' line
        Size size;
        bool mesh = false, fixedFov = false, narrow = false, depth = false, live = false;
    };
    const Case Cases[] = {
        {L"without", "", Full},
        {L"zero", "dcsvr_edge_rim=0\n", Full},
        {L"two", "dcsvr_edge_rim=2\n", Full},
        {L"small", "", Small},
        {L"nan", "dcsvr_edge_rim=nan\n", Small},
        {L"mesh", "dcsvr_edge_rim=2\n", Small, true},
        {L"fixed-view", "dcsvr_edge_rim=2\n", Small, false, true},
        {L"narrow", "dcsvr_edge_rim=2\n", Small, false, false, true},
        {L"refused", "stereo_output_multiplier=1.5\n", Small, false, false, true},
        {L"refused-rim", "stereo_output_multiplier=1.5\ndcsvr_edge_rim=2\n", Small, false, false, true},
        {L"depth", "dcsvr_edge_rim=2\n", Small, false, false, false, true},
        {L"in-flight", "dcsvr_edge_rim=2\n", Small, false, false, false, false, true},
    };
    bool Hardware() { return GetEnvironmentVariableW(L"DCSVR_QV_HARDWARE", nullptr, 0) != 0; }
    void Settings(const std::wstring& folder, const std::string& key) {
        std::ofstream(folder + L"\\settings.cfg", std::ios::binary)
            << "turbo_mode=0\nfocus_multiplier=1\nperipheral_multiplier=0.2\nsmoothen_focus_view_edges=0.2\nfocus_view_shape=2\nsharpen_focus_view=0.7\n"
               "dcsvr_periphery_sharpen=0.3\nhorizontal_fixed_section=0.36\nvertical_fixed_section=0.36\nforce_no_eye_tracking=1\n" << key;
    }
    std::vector<uint32_t> Inner(const Shown& s, uint32_t width) {
        const uint32_t from = (s.image.w - width) == 0 ? 0 : uint32_t(&s == &g_shown[0] ? dcsvr::rim::Measure({float(-Left), float(Right)}, int32_t(width), 2).left
                                                                                      : dcsvr::rim::Measure({float(-Right), float(Left)}, int32_t(width), 2).left);
        std::vector<uint32_t> out;
        out.reserve(size_t(width) * s.image.h);
        for (uint32_t y = 0; y < s.image.h; y++) out.insert(out.end(), &s.texels[size_t(y) * s.image.w + from], &s.texels[size_t(y) * s.image.w + from] + width);
        return out;
    }
    bool IsPlain(const Shown& s, uint32_t eye, uint32_t width) {
        return uint32_t(s.rect.extent.width) == width && !memcmp(&s.fov, &g_eyes.fov[eye], sizeof(s.fov));
    }

    int One(wchar_t** argv) {
        const Case* test = nullptr;
        for (const Case& c : Cases)
            if (!wcscmp(c.name, argv[3])) test = &c;
        Need(test, "the case");
        const std::wstring folder = argv[2];
        const uint32_t width = test->size.w, height = test->size.h;
        for (int e = 0; e < 2; e++) {
            g_eyes.fov[e] = {float(-std::atan(e ? Right : Left)), float(std::atan(e ? Left : Right)), float(std::atan(High)), float(-std::atan(High))};
            g_eyes.size[e] = {int32_t(width), int32_t(height)};
        }
        g_mesh = test->mesh, g_fixedFov = test->fixedFov;
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", (folder + L"\\settings.cfg").c_str());
        g_createSwapchain = MakeChain, g_destroySwapchain = DropChain, g_swapchainImages = ChainImages;
        g_acquireImage = Acquire, g_waitImage = WaitImage, g_releaseImage = ReleaseImage, g_endFrame = Submit;
        g_moreFunctions = More;
        const Layer layer = StartLayer(argv[1]);
        GET(xrGetSystem); GET(xrEnumerateViewConfigurationViews); GET(xrGetViewConfigurationProperties); GET(xrGetVisibilityMaskKHR);
        GET(xrCreateSession); GET(xrBeginSession); GET(xrDestroySession); GET(xrLocateViews); GET(xrWaitFrame); GET(xrBeginFrame); GET(xrEndFrame);
        GET(xrCreateSwapchain); GET(xrDestroySwapchain); GET(xrEnumerateSwapchainImages); GET(xrAcquireSwapchainImage); GET(xrWaitSwapchainImage);
        GET(xrReleaseSwapchainImage);
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(layer.instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");
        const auto quad = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
        uint32_t count = 0;
        XrViewConfigurationView config[4];
        for (auto& v : config) v = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
        XrViewConfigurationProperties properties{XR_TYPE_VIEW_CONFIGURATION_PROPERTIES};
        Need(xrEnumerateViewConfigurationViews(layer.instance, system, quad, 4, &count, config) == XR_SUCCESS && count == 4 &&
                 xrGetViewConfigurationProperties(layer.instance, system, quad, &properties) == XR_SUCCESS, "four views are offered");
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, Hardware() ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_device, nullptr, &g_context)), "a device");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, g_device.Get()};
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        XrSession session = XR_NULL_HANDLE;
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, quad};
        Need(xrCreateSession(layer.instance, &sessionInfo, &session) == XR_SUCCESS && xrBeginSession(session, &begin) == XR_SUCCESS, "the session begins");
        XrVisibilityMaskKHR mask{XR_TYPE_VISIBILITY_MASK_KHR};
        for (uint32_t v = 0; v < 4; v++) Need(xrGetVisibilityMaskKHR(session, quad, v, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &mask) == XR_SUCCESS, "the mesh");

        XrSwapchain chains[4]{};
        for (int v = 0; v < 4; v++) {
            XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            info.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
            info.width = config[v].recommendedImageRectWidth, info.height = config[v].recommendedImageRectHeight;
            Need(xrCreateSwapchain(session, &info, &chains[v]) == XR_SUCCESS, "a swapchain is made");
            const auto picture = Picture({info.width, info.height}, uint32_t(v));
            g_context->UpdateSubresource(g_chains.at(chains[v])->image.Get(), 0, nullptr, picture.data(), info.width * 4, 0);
        }
        if (test->narrow) g_widest = width;
        int64_t time = 1'000'000'000;
        const auto frame = [&](bool read) {
            g_read = read;
            time += 11'000'000;
            XrFrameState frameState{XR_TYPE_FRAME_STATE};
            Need(xrWaitFrame(session, nullptr, &frameState) == XR_SUCCESS && xrBeginFrame(session, nullptr) == XR_SUCCESS, "a frame begins");
            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, quad, time, (XrSpace)3};
            XrViewState state{XR_TYPE_VIEW_STATE};
            XrView view[4]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            Need(xrLocateViews(session, &locate, &state, 4, &count, view) == XR_SUCCESS && count == 4, "four views located");
            XrCompositionLayerProjectionView submitted[4];
            XrCompositionLayerDepthInfoKHR depth{XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR};
            for (int v = 0; v < 4; v++) {
                uint32_t index = 0;
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
                Need(xrAcquireSwapchainImage(chains[v], nullptr, &index) == XR_SUCCESS && xrWaitSwapchainImage(chains[v], &wait) == XR_SUCCESS &&
                         xrReleaseSwapchainImage(chains[v], nullptr) == XR_SUCCESS, "an image goes through");
                const Size s = g_chains.at(chains[v])->size;
                submitted[v] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, view[v].pose, view[v].fov, {chains[v], {{0, 0}, {int32_t(s.w), int32_t(s.h)}}, 0}};
                depth.subImage = submitted[v].subImage;
                if (test->depth) submitted[v].next = &depth;
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, 0, (XrSpace)3, 4, submitted};
            const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)};
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, time, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, layers};
            Need(xrEndFrame(session, &end) == XR_SUCCESS, "the frame is submitted");
        };
        frame(true);
        if (test->live) {
            const auto plain = [&] { return IsPlain(g_shown[0], 0, width) && IsPlain(g_shown[1], 1, width); };
            const auto until = [&](bool off) {  // the layer looks at its file once a second
                for (const ULONGLONG start = GetTickCount64(); plain() != off && GetTickCount64() - start < 30'000; Sleep(20)) frame(false);
                frame(true);
                return plain() == off;
            };
            const uint32_t images = g_shown[0].image.w;
            const auto on = Inner(g_shown[0], width);
            Check(!plain() && images > width, "in flight: the session begins with the soft edge");
            Settings(folder, "");
            const bool went = until(true);
            Check(went && g_shown[0].image.w == images && g_shown[0].rect.offset.x > 0 && Inner(g_shown[0], width) == on,
                  "in flight: switched off, the same images are shown without it, and the picture is the same");
            Settings(folder, "dcsvr_edge_rim=3\n");
            Check(until(false) && g_shown[0].image.w == images && uint32_t(g_shown[0].rect.extent.width) == images && Inner(g_shown[0], width) == on,
                  "in flight: on again, as wide as the images are, whatever width the key asks for");
        } else if (test->size.w == Small.w && *test->key) {
            const bool plain = IsPlain(g_shown[0], 0, width) && IsPlain(g_shown[1], 1, width);
            char name[32]{};
            WideCharToMultiByte(CP_UTF8, 0, test->name, -1, name, sizeof(name), nullptr, nullptr);
            Check(plain, std::string(name) + ": no soft edge is shown");
        }
        std::ofstream file(argv[4], std::ios::binary);
        for (uint32_t eye = 0; eye < 2; eye++) {
            const Shown& s = g_shown[eye];
            file.write(reinterpret_cast<const char*>(&s.fov), sizeof(s.fov));
            file.write(reinterpret_cast<const char*>(&s.rect), sizeof(s.rect));
            file.write(reinterpret_cast<const char*>(&s.image), sizeof(s.image));
            file.write(reinterpret_cast<const char*>(s.texels.data()), std::streamsize(s.texels.size() * 4));
        }
        file.close();
        xrDestroySession(session);
        fflush(stdout);
        return file.good() && !g_failed ? 0 : 1;
    }

    bool Run(const wchar_t* dll, const std::wstring& folder, const Case& c, Shown (&shown)[2]) {
        const std::wstring own = folder + L"\\" + c.name, result = own + L"\\result.bin";
        CreateDirectoryW(own.c_str(), nullptr);
        CreateDirectoryW((own + L"\\Quad-Views-Foveated").c_str(), nullptr);
        Settings(own, c.key);
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + dll + L"\" \"" + own + L"\" " + c.name + L" \"" + result + L"\"";
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION process{};
        fflush(stdout);
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process)) return false;
        const bool ended = WaitForSingleObject(process.hProcess, 300'000) == WAIT_OBJECT_0;
        DWORD code = 1;
        if (ended) GetExitCodeProcess(process.hProcess, &code);
        else TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        {
            std::ifstream file(result, std::ios::binary);
            for (Shown& s : shown) {
                file.read(reinterpret_cast<char*>(&s.fov), sizeof(s.fov));
                file.read(reinterpret_cast<char*>(&s.rect), sizeof(s.rect));
                file.read(reinterpret_cast<char*>(&s.image), sizeof(s.image));
                if (!file || s.image.w > 16384 || s.image.h > 16384) return false;
                s.texels.resize(size_t(s.image.w) * s.image.h);
                file.read(reinterpret_cast<char*>(s.texels.data()), std::streamsize(s.texels.size() * 4));
            }
            if (!file) return false;
        }
        DeleteFileW(result.c_str());
        return code == 0;
    }

    int Code(uint32_t texel, int channel) { return int(texel >> (8 * channel) & 255); }
    int Apart(uint32_t a, uint32_t b) {
        int most = 0;
        for (int c = 0; c < 3; c++) most = std::max(most, std::abs(Code(a, c) - Code(b, c)));
        return most;
    }
    bool Same(const Shown (&a)[2], const Shown (&b)[2]) {
        for (int e = 0; e < 2; e++)
            if (memcmp(&a[e].fov, &b[e].fov, sizeof(XrFovf)) || memcmp(&a[e].rect, &b[e].rect, sizeof(XrRect2Di)) || a[e].image.w != b[e].image.w || a[e].texels != b[e].texels) return false;
        return !a[0].texels.empty();
    }

    void CheckMeasure() {
        using namespace dcsvr::rim;
        const float l = float(-Left), r = float(Right), h = float(High), none = std::nanf("");
        const Pixels two = Measure({l, r, h, -h}, 5424, 2), right = Measure({-r, -l, h, -h}, 5424, 2);
        Check(two.left == 261 && two.right == 158 && right.left == 158 && right.right == 261, "2 degrees at a Crystal Super's size: 261 pixels outside, 158 at the nose");
        Check(!Measure({l, r, h, -h}, 5424, 0).Both() && !Measure({-5.f, 1.f, 1.f, -1.f}, 5424, 2).Both() && !Measure({none, 1.f, 1.f, -1.f}, 5424, 2).Both() &&
                  !Measure({1.f, 1.f, 1.f, -1.f}, 5424, 2).Both() && !Measure({l, r, h, -h}, 0, 2).Both(), "none for 0, for a view beyond 80 degrees and for what is no view");
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 5) return One(argv);
    Need(argc == 3, "usage: qv_rim_test <layer.dll> <folder>");
    CreateDirectoryW(argv[2], nullptr);
    CheckMeasure();
    Shown today[2], shown[2], smallView[2];
    char text[320];
    for (const Case& c : Cases) {
        const std::wstring name = c.name;
        char n[32]{};
        WideCharToMultiByte(CP_UTF8, 0, c.name, -1, n, sizeof(n), nullptr, nullptr);
        Shown(&into)[2] = name == L"without" ? today : name == L"small" ? smallView : shown;
        const bool ran = Run(argv[1], argv[2], c, into);
        Check(ran, std::string(n) + ": the run ends well");
        if (!ran) continue;
        if (name == L"zero") Check(Same(today, shown), "0 is the same as no key, to the byte");
        if (name == L"nan" || name == L"fixed-view" || name == L"narrow" || name == L"refused" || name == L"refused-rim") Check(Same(smallView, shown), std::string(n) + ": the same as no key, to the byte");
        if (name != L"two") continue;
        uint64_t equal = 0, outside = 0, alpha = 0;
        int off = 0, seam = 0, step = 0, own = 0, darkest = 255, brightest = 0;
        double view = 0;
        bool widened = true;
        const uint32_t w = Full.w, h = Full.h;
        for (uint32_t eye = 0; eye < 2; eye++) {
            const Shown &was = today[eye], &is = shown[eye];
            const uint32_t first = eye ? 158 : 261, end = first + w;
            widened = widened && was.image.w == w && is.image.w == w + 261 + 158 && uint32_t(is.rect.extent.width) == is.image.w && uint32_t(is.rect.extent.height) == h &&
                      is.rect.offset.x == 0 && is.fov.angleUp == was.fov.angleUp && is.fov.angleDown == was.fov.angleDown;
            if (!widened) break;
            const auto tangent = [](float angle) { return std::tan(double(angle)); };
            const double l = tangent(is.fov.angleLeft), pitch = (tangent(is.fov.angleRight) - l) / is.image.w, one = (Left + Right) / w;
            view = std::max({view, std::fabs(l + first * pitch - tangent(was.fov.angleLeft)) / one, std::fabs(l + end * pitch - tangent(was.fov.angleRight)) / one});
            for (const uint32_t texel : was.texels)
                for (int c3 = 0; c3 < 3; c3++) darkest = std::min(darkest, Code(texel, c3)), brightest = std::max(brightest, Code(texel, c3));
            for (uint32_t y = 0; y < h; y++) {
                for (uint32_t x = 0; x < w; x++) {
                    if (is.At(first + x, y) == was.At(x, y)) equal++;
                    else off = std::max(off, (is.At(first + x, y) ^ was.At(x, y)) >> 24 ? 255 : Apart(is.At(first + x, y), was.At(x, y)));
                    if (x && (x < 300 || x > w - 300)) own = std::max(own, Apart(was.At(x, y), was.At(x - 1, y)));
                }
                for (uint32_t x = 0; x < is.image.w; x++) {
                    if (x == first) x = end;
                    const uint32_t texel = is.At(x, y);
                    alpha += texel >> 24 != 255;
                    for (int c3 = 0; c3 < 3; c3++) outside += Code(texel, c3) < darkest - 1 || Code(texel, c3) > brightest + 1;
                    if (x + 1 != first && x + 1 != is.image.w) step = std::max(step, Apart(texel, is.At(x + 1, y)));
                }
                seam = std::max({seam, Apart(is.At(first - 1, y), is.At(first, y)), Apart(is.At(end, y), is.At(end - 1, y))});
            }
        }
        Check(widened, "2 degrees: the images are 419 pixels wider and shown whole");
        snprintf(text, sizeof(text), "2 degrees: the picture's borders stand where they were, to %.4f pixels (0.02 allowed)", view);
        Check(widened && view < 0.02, text);
        // Not all of it: a place counted from the wider image's edge differs in its last bit, and now and then a colour in
        // its last step.
        snprintf(text, sizeof(text), "2 degrees: %.4f %% of the picture is the same to the byte (99.9 wanted), the rest %d of 255 off (1 allowed)",
                 100.0 * double(equal) / (2.0 * w * h), off);
        Check(widened && double(equal) >= 0.999 * 2.0 * w * h && off <= 1, text);
        snprintf(text, sizeof(text), "2 degrees: the soft edge has %llu channels darker or brighter than the picture (%d to %d), %llu texels not opaque; seam %d codes (2 allowed), neighbours %d (the picture's own beside it: %d)",
                 static_cast<unsigned long long>(outside), darkest, brightest, static_cast<unsigned long long>(alpha), seam, step, own);
        Check(widened && !outside && !alpha && seam <= 2 && step <= std::max(own, 2), text);
    }
    printf(g_failed ? "qv_rim_test: %d check(s) failed\n" : "qv_rim_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
