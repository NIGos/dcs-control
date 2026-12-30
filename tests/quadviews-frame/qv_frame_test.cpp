// Whole frames through the built Quad Views DLL, on a WARP device before a pretend runtime: one sharpened picture for
// both eyes (dcsvr_shared_sharpening, patch 0046) against a picture per eye. Every image the layer submits must be the
// same to the byte, and the sharpened pictures must take the memory the key promises.
// And a scene of directions in space seen through each view layout of view_layouts.h, the head turning, the gaze moving
// and the lenses drifting apart: every texel submitted must show the colour of its own direction, in both eyes, and
// neither eye may get fewer pixels than its view asks for (patches 0049-0050). With Far depth, the right focus image a
// little narrower than the left one: the warp must run on every frame that has depth (patch 0052). And with the focus
// views' field of view handed back as DCS can: the next frame's, located while this one was drawn (patch 0054). And with
// the runtime giving each eye another view from the fifth frame on (the lenses moved), in the same session or in a new one
// (patch 0055): what is submitted must be the eye's view of that frame. With two layers the runtime reads each by its
// swapchain's format, Pimax's the stored bytes: the focus must show the scene's colours on both. And each thing the layer
// makes on the device for its first frame failing once: the frame after it must be the right one. And how often the layer
// reads the band match's state back from the device, and how much it writes to its log when every frame fails. And Far
// depth's key on a pretend keyboard.
// Usage: qv_frame_test <layer.dll> <empty folder>          every case, key 0 and key 1, each in a process of its own
//        qv_frame_test <layer.dll> <folder> <case> <file>  one of them (settings.cfg in <folder>), its result to <file>
#include "../quadviews-locate/pretend_runtime.h"
#include "../native/fake_keys.h"
#include "dcsvr_depth_export.h"
#include "dcsvr_depthwarp.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

// What stands in for frame generation's layer (LoadFrameGeneration).
static int g_fgMode = 0;
extern "C" __declspec(dllexport) int OFXR_FgModeV1() { return g_fgMode; }
extern "C" __declspec(dllexport) void SetFgMode(int mode) { g_fgMode = mode; }

namespace {
    struct Size {
        uint32_t w, h;
    };
    // The field of view the application hands back for the focus views in xrEndFrame. The pictures are drawn with the
    // frame's own, except where it says so.
    enum class Back {
        Own,
        Next,         // the next frame's, located before this one ends; the next frame draws with it
        FirstOfTwo,   // the frame located twice, the gaze elsewhere the second time: drawn with and handed back the first
        SecondOfTwo,  // or the second
        Unknown,      // the frame ends with a display time that was never located
        DrawnNext,    // the next frame's, and drawn with it (no DCS): it stands
    };
    enum class Lenses {
        Still,
        Moved,       // each eye's field of view another one from the fifth frame on
        MovedAnew,   // the same, with the session destroyed and a new one begun
    };
    struct Case {
        const wchar_t* name;
        const char* settings;
        Size focus[2], periphery[2];
        bool resize;        // the swapchains made again at another size after three frames, and back after six
        uint64_t saved;     // bytes of sharpened pictures the key saves in the last frame
        const char* says;   // what the log says with the key on ("" nothing)
        bool scene = false; // the scene of directions: its layout is the name's part before the '+'
        bool tracked = false;
        Back back = Back::Own;
        const char* application = "DCS";
        Lenses lenses = Lenses::Still;
        const char* runtime = "Test runtime";
        enum Kind { Pictures, Failures, Band, Errors, Probe } kind = Pictures;
        bool keys = false;  // Far depth's key is pressed (PressKeys)
        const char* layersSent = nullptr;  // frame generation is there and paused in the frames that go out as one layer (1),
                                           // or with the runtime refusing the one picture's images (0: two layers stay)
    };
    constexpr const char* Pimax = "Pimax OpenXR";
    constexpr Case Special(const wchar_t* name, const char* settings, Case::Kind kind) {
        return {name, settings, {{124, 122}, {124, 122}}, {{80, 78}, {80, 78}}, false, 0, "", false, false, Back::Own, "DCS", Lenses::Still, "Test runtime", kind};
    }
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
        {L"two-layers-pimax", COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\n",
         {F, F}, {P, P}, false, Texels(F) + Texels(P), "one for both eyes", false, false, Back::Own, "DCS", Lenses::Still, Pimax},
#define SCENE COMMON "turbo_mode=0\nfocus_multiplier=1.1\nperipheral_multiplier=0.5\nfocus_view_shape=2\nsharpen_focus_view=0.7\n" \
              "dcsvr_periphery_sharpen=0.3\ndcsvr_shared_sharpening=1\nhorizontal_fixed_section=0.4\nvertical_fixed_section=0.36\n"
#define STEADY SCENE "dcsvr_temporal=1\ndcsvr_temporal_tau_ms=40\ndcsvr_edge_match=1\n"
#define LAYERS SCENE "dcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\ndcsvr_focus_distance=-1\n"  // the others: the default
#define FAR_DEPTH SCENE "dcsvr_far_depth=1\ndcsvr_far_depth_allow_unmasked=1\ndcsvr_far_depth_gating=immediate\n"
#define THROUGH(layout) {L##layout "+fixed", SCENE "force_no_eye_tracking=1\n", {}, {}, false, 0, "", true, false}, \
                        {L##layout "+tracked", STEADY, {}, {}, false, 0, "", true, true},                          \
                        {L##layout "+layers", LAYERS, {}, {}, false, 0, "", true, true},                          \
                        {L##layout "+far", FAR_DEPTH, {}, {}, false, 0, "", true, true}
        THROUGH("a"), THROUGH("b"), THROUGH("b-right"), THROUGH("c"), THROUGH("c-heights"), THROUGH("d"), THROUGH("e"), THROUGH("f"),
        THROUGH("f-uneven"), THROUGH("g"),
#define BACK(how, settings, back, ...) {L"a+tracked-" how, settings, {}, {}, false, 0, "", true, true, back, ##__VA_ARGS__}
        BACK(L"next", STEADY, Back::Next), BACK(L"next-layers", LAYERS, Back::Next), BACK(L"next-far", FAR_DEPTH, Back::Next),
        BACK(L"next-dcs-world", STEADY, Back::Next, "DCS World"), BACK(L"first-of-two", STEADY, Back::FirstOfTwo),
        BACK(L"second-of-two", STEADY, Back::SecondOfTwo), BACK(L"unknown", STEADY, Back::Unknown),
        BACK(L"other-application", STEADY, Back::DrawnNext, "Another"),
#define LENSES(name, settings, tracked, lenses) {name, settings, {}, {}, false, 0, "", true, tracked, Back::Own, "DCS", lenses}
        LENSES(L"a+fixed-lenses", SCENE "force_no_eye_tracking=1\n", false, Lenses::Moved), LENSES(L"a+tracked-lenses", STEADY, true, Lenses::Moved),
        LENSES(L"a+layers-lenses", LAYERS, true, Lenses::Moved), LENSES(L"b+far-lenses", FAR_DEPTH, true, Lenses::Moved),
        LENSES(L"f+tracked-lenses", STEADY, true, Lenses::Moved), LENSES(L"a+fixed-session", SCENE "force_no_eye_tracking=1\n", false, Lenses::MovedAnew),
        LENSES(L"b+tracked-session", STEADY, true, Lenses::MovedAnew), LENSES(L"a+far-session", FAR_DEPTH, true, Lenses::MovedAnew),
        {L"a+layers-pimax", LAYERS, {}, {}, false, 0, "", true, true, Back::Own, "DCS", Lenses::Still, Pimax},
#define EVERYTHING COMMON "sharpen_focus_view=0.7\nfocus_view_shape=2\ndcsvr_periphery_sharpen=0.3\ndcsvr_far_depth=1\n"
        Special(L"failures", EVERYTHING, Case::Failures),
        Special(L"failures-shared", EVERYTHING "dcsvr_shared_sharpening=1\n", Case::Failures),
        Special(L"failures-two-layers", EVERYTHING "dcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\n", Case::Failures),
#define BAND COMMON "focus_view_shape=2\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\ndcsvr_band_match=1\n"
        Special(L"errors", COMMON, Case::Errors), Special(L"probe", COMMON, Case::Probe),
        Special(L"band", BAND, Case::Band), Special(L"band-stats", BAND "dcsvr_band_stats=1\n", Case::Band),
        {L"a+far-key", FAR_DEPTH "dcsvr_far_depth_toggle=119:6\n", {}, {}, false, 0, "", true, true, Back::Own, "DCS", Lenses::Still, "Test runtime", Case::Pictures, true},
#define PAUSED(name, settings, sent) {name, settings, {}, {}, false, 0, "", true, true, Back::Own, "DCS", Lenses::Still, "Test runtime", Case::Pictures, false, sent}
        PAUSED(L"a+layers-paused", LAYERS, "222111122"), PAUSED(L"f+layers-paused-start", LAYERS, "111122211"),
        PAUSED(L"a+layers-generating", LAYERS, "222222222"),
        PAUSED(L"a+layers-refused", LAYERS, "220002200"),
    };
    constexpr int Frames = 9;
    const Case* g_test = nullptr;

    ComPtr<ID3D11Device> g_device;
    ComPtr<ID3D11DeviceContext> g_context;

    template <typename Call> struct AtEnd {
        Call call;
        ~AtEnd() { call(); }
    };
    template <typename Call> AtEnd<Call> MakeAtEnd(Call call) { return {call}; }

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

    // Whatever is made on the device while a frame ends is counted, and the g_failAt-th fails (0 none): video memory out at
    // that moment. The argument lists differ, so each is passed on at its longest.
    bool g_ending = false, g_making = false;
    int g_made = 0, g_failAt = 0;
    template <int Slot> struct Creation {
        using Fn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);
        static inline Fn real = nullptr;
        static HRESULT STDMETHODCALLTYPE Counted(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h, void* i, void* j) {
            if (g_ending && !g_making && ++g_made == g_failAt) return E_OUTOFMEMORY;
            return real(a, b, c, d, e, f, g, h, i, j);
        }
        static void Hook(void** table) {
            real = reinterpret_cast<Fn>(table[Slot]);
            table[Slot] = reinterpret_cast<void*>(Counted);
        }
    };
    template <int... Slot> void CountCreations(std::integer_sequence<int, Slot...>) {
        void** table = *reinterpret_cast<void***>(g_device.Get());
        DWORD old = 0;
        Need(VirtualProtect(table, 32 * sizeof(void*), PAGE_READWRITE, &old), "the device's table");
        (Creation<Slot + 3>::Hook(table), ...);  // CreateBuffer to CreateDeferredContext
        VirtualProtect(table, 32 * sizeof(void*), old, &old);
    }

    // What the layer reads back while a frame ends.
    int g_reads = 0;
    using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
    MapFn g_map = nullptr;
    HRESULT STDMETHODCALLTYPE CountedMap(ID3D11DeviceContext* context, ID3D11Resource* what, UINT part, D3D11_MAP how, UINT flags, D3D11_MAPPED_SUBRESOURCE* map) {
        g_reads += g_ending && how == D3D11_MAP_READ;
        return g_map(context, what, part, how, flags, map);
    }
    // Asked for whenever the layer waits for an image: with its own state in the context, that has another table.
    bool g_countReads = false;
    void CountReads() {
        void** table = *reinterpret_cast<void***>(g_context.Get());
        if (!g_countReads || table[14] == reinterpret_cast<void*>(CountedMap)) return;
        DWORD old = 0;
        Need(VirtualProtect(&table[14], sizeof(void*), PAGE_READWRITE, &old), "the context's table");
        Need(!g_map || g_map == reinterpret_cast<MapFn>(table[14]), "one Map for all of the context's tables");
        g_map = reinterpret_cast<MapFn>(table[14]);
        table[14] = reinterpret_cast<void*>(CountedMap);
        VirtualProtect(&table[14], sizeof(void*), old, &old);
    }

    struct Chain {
        XrSwapchainCreateInfo info{};
        std::vector<ComPtr<ID3D11Texture2D>> images;
        uint32_t next = 0, last = 0;
        bool waited = false;  // an image waited for and not released: the runtimes refuse the next wait until it is
    };
    std::map<XrSwapchain, std::unique_ptr<Chain>> g_chains;
    uint64_t g_handles = 100;
    std::vector<uint8_t> g_out;  // every texel the layer submitted, frame after frame
    int g_submitted = 0;

    // Two layers: a swapchain the runtime refuses means one composed picture for the rest of the session, by design. So
    // the runtime's own images do not fail there.
    bool g_twoLayers = false;
    bool g_refuseChains = false;
    int g_allowed = 0;  // while they are refused: this many are still made

    XrResult XRAPI_CALL MakeChain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* chain) {
        if (g_refuseChains && g_allowed-- <= 0) return XR_ERROR_LIMIT_REACHED;
        g_making = g_twoLayers;
        const auto done = MakeAtEnd([] { g_making = false; });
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
    XrResult XRAPI_CALL WaitImage(XrSwapchain chain, const XrSwapchainImageWaitInfo*) {
        CountReads();
        return std::exchange(g_chains.at(chain)->waited, true) ? XR_ERROR_CALL_ORDER_INVALID : XR_SUCCESS;
    }
    XrResult XRAPI_CALL ReleaseImage(XrSwapchain chain, const XrSwapchainImageReleaseInfo*) {
        return std::exchange(g_chains.at(chain)->waited, false) ? XR_SUCCESS : XR_ERROR_CALL_ORDER_INVALID;
    }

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

    // ---- The scene of directions ---------------------------------------------------------------------------------
    // The colour of a direction in the world, smooth: a picture resampled, sharpened or blended keeps it, one put in the
    // wrong place does not (a degree is 5 levels).
    void Colour(const XrPosef& pose, double x, double y, double (&rgb)[3]) {
        const double n = std::sqrt(x * x + y * y + 1);
        const XrVector3f d = Turn(pose.orientation, {float(x / n), float(y / n), float(-1 / n)});
        const double across = std::atan2(double(d.x), -double(d.z)), up = std::asin(std::clamp(double(d.y), -1.0, 1.0));
        rgb[0] = 128 + 100 * std::sin(3 * across);
        rgb[1] = 128 + 100 * std::sin(3 * up);
        rgb[2] = 128 + 100 * std::sin(2 * (across - up));
    }
    struct Tangent {
        double left, right, down, up;
        explicit Tangent(const XrFovf& f)
            : left(std::tan(double(f.angleLeft))), right(std::tan(double(f.angleRight))), down(std::tan(double(f.angleDown))), up(std::tan(double(f.angleUp))) {}
        double X(uint32_t x, uint32_t w) const { return left + (right - left) * (x + 0.5) / w; }
        double Y(uint32_t y, uint32_t h) const { return up + (down - up) * (y + 0.5) / h; }
    };
    std::vector<uint8_t> View(const XrView& view, Size s) {
        const Tangent t(view.fov);
        std::vector<uint8_t> p(size_t(s.w) * s.h * 4, 255);
        for (uint32_t y = 0; y < s.h; y++)
            for (uint32_t x = 0; x < s.w; x++) {
                double rgb[3];
                Colour(view.pose, t.X(x, s.w), t.Y(y, s.h), rgb);
                for (int c = 0; c < 3; c++) p[(size_t(y) * s.w + x) * 4 + c] = static_cast<uint8_t>(std::lround(rgb[c]));
            }
        return p;
    }
    double g_worst[2]{};     // the farthest texel of each eye, in levels
    uint64_t g_far[2]{}, g_texels[2]{};
    bool g_small = false, g_other = false;
    int64_t g_focusFormat = 0;
    // The level the runtime shows for a stored byte: OpenXR has a swapchain that is not sRGB hold linear light. Pimax's
    // compositor shows both alike.
    double Shown(uint8_t stored, int64_t format) {
        if (format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || g_test->runtime == Pimax) return stored;
        const double c = stored / 255.0;
        return 255 * (c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055);
    }
    // Against the eye's true place in this frame, not what the layer says of it: both must be right.
    void CheckScene(uint32_t eye, const XrCompositionLayerProjectionView& view, bool whole, bool focus) {
        const XrSwapchainSubImage& sub = view.subImage;
        g_out.clear();
        ReadImage(sub);
        const Chain& c = *g_chains.at(sub.swapchain);
        const uint32_t w = static_cast<uint32_t>(sub.imageRect.extent.width), h = static_cast<uint32_t>(sub.imageRect.extent.height);
        Need(w == c.info.width && h == c.info.height, "the whole image is shown");
        if (focus) g_focusFormat = c.info.format;
        if (whole) g_small = g_small || w < uint32_t(1.1 * g_eyes.size[eye].width) || h < uint32_t(1.1 * g_eyes.size[eye].height);
        if (whole)  // the eye's view as the runtime gives it now
            for (int i = 0; i < 4; i++) g_other = g_other || std::fabs((&view.fov.angleLeft)[i] - (&g_eyes.fov[eye].angleLeft)[i]) > 1e-5f;
        const Tangent t(view.fov);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t* texel = &g_out[(size_t(y) * w + x) * 4];
                if (!whole && texel[3] != 255) continue;  // the focus layer's soft edge
                double rgb[3], off = 0;
                Colour(EyePose(eye), t.X(x, w), t.Y(y, h), rgb);
                for (int k = 0; k < 3; k++) off = std::max(off, std::fabs(Shown(texel[k], c.info.format) - rgb[k]));
                g_worst[eye] = std::max(g_worst[eye], off);
                g_far[eye] += off > 4;
                g_texels[eye]++;
            }
    }

    std::string g_layersSent;  // how many layers each frame had
    XrResult XRAPI_CALL Submit(XrSession, const XrFrameEndInfo* frame) {
        g_layersSent += static_cast<char>('0' + frame->layerCount);
        const bool ending = std::exchange(g_ending, false);
        const auto done = MakeAtEnd([&] { g_ending = ending; });
        g_submitted++;
        if (g_test->scene) {
            for (uint32_t i = 0; i < frame->layerCount; i++) {
                const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(frame->layers[i]);
                for (uint32_t v = 0; v < layer->viewCount; v++) CheckScene(v, layer->views[v], frame->layerCount == 1, i > 0);
            }
            return XR_SUCCESS;
        }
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

    // The engine's part of Far depth: both focus views' depth, everything 1 km away, in a texture larger than the view.
    void PushDepth(const wchar_t* dll, const XrView (&located)[4], const Size (&sizes)[4], uint64_t frame) {
        const auto push = reinterpret_cast<PFN_DcsVr_QuadViewsDepth>(GetProcAddress(GetModuleHandleW(dll), "DcsVr_QuadViewsDepth"));
        Need(push, "the depth export");
        for (int v = 2; v < 4; v++) {
            const Size view{sizes[v].w * 58 / 100, sizes[v].h * 58 / 100};
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = view.w + 16;
            desc.Height = view.h + 12;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            struct Texel {
                float depth;
                uint32_t stencil;
            };
            const std::vector<Texel> texels(size_t(desc.Width) * desc.Height, {0.02f / 1000.f, 0});
            const D3D11_SUBRESOURCE_DATA data{texels.data(), UINT(desc.Width * sizeof(Texel)), 0};
            ComPtr<ID3D11Texture2D> depth;
            Need(SUCCEEDED(g_device->CreateTexture2D(&desc, &data, depth.GetAddressOf())), "a depth texture");
            const Tangent t(located[v].fov);
            const auto proj = dcsvr::ProjectionParams::Make(float(t.left), float(t.right), float(t.up), float(t.down), 0.02f);
            DcsVrDepthView d{};
            d.structSize = sizeof(d);
            d.version = 1;
            d.hmdView = uint32_t(v);
            d.flags = DCSVR_DEPTH_VALID | DCSVR_DEPTH_REVERSE_Z | DCSVR_DEPTH_INFINITE_FAR | DCSVR_DEPTH_HAS_STENCIL;
            d.engineFrame = frame;
            d.generation = 1;
            d.format = desc.Format;
            d.texture = depth.Get();
            d.texWidth = desc.Width;
            d.texHeight = desc.Height;
            d.sampleCount = 1;
            const float viewport[6] = {8, 6, float(view.w), float(view.h), 0, 1};
            std::copy(viewport, viewport + 6, d.viewport);
            std::copy(proj.begin(), proj.end(), d.proj);
            Need(push(&d) == DCSVR_DEPTH_PUSH_ACCEPTED, "the layer takes the depth");
        }
    }

    // The key saved as Alt+Shift+F8: AltGr+Shift+F8 in the third frame, then Alt+Shift+F8 in the sixth while another
    // program's window is in front (the layer switches at most every 300 ms).
    constexpr const char* KeyStates = "110001111";  // Far depth on (1) or off by its key, frame by frame
    void PressKeys(int f) {
        if (f == 2) fake_keys::Hold({VK_LCONTROL, VK_RMENU, VK_LSHIFT, VK_F8});
        if (f == 3) fake_keys::Hold({}), Sleep(310);
        if (f == 5) fake_keys::dcs_in_front = false, fake_keys::Hold({VK_LMENU, VK_LSHIFT, VK_F8});
        if (f == 6) fake_keys::Hold({});
    }

    // Frame generation's layer: this program again, under that layer's name. Loaded so, it runs nothing but the export,
    // which needs nothing of its own.
    using SetMode = void (*)(int);
    SetMode LoadFrameGeneration(const std::wstring& folder) {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const std::wstring copy = folder + L"\\XR_APILAYER_XRFrameBridge_diagnostic.dll";
        Need(CopyFileW(self, copy.c_str(), FALSE), "frame generation's layer is copied");
        const HMODULE module = LoadLibraryW(copy.c_str());
        Need(module, "frame generation's layer is loaded");
        const auto set = reinterpret_cast<SetMode>(GetProcAddress(module, "SetFgMode"));
        Need(set && GetProcAddress(module, "OFXR_FgModeV1"), "frame generation's exports");
        return set;
    }

    int One(wchar_t** argv) {
        const Case* test = nullptr;
        for (const Case& c : Cases)
            if (!wcscmp(c.name, argv[3])) test = &c;
        Need(test, "a known case");
        g_test = test;
        bool farDepth = false;
        int warped = 0;
        if (test->scene) {
            const std::wstring name(test->name);
            for (const auto& layout : layouts::All)
                if (name.substr(0, name.find(L'+')) == layout.name) SetEyes(layout, 200);
            farDepth = test->keys || test->settings == std::string(FAR_DEPTH);
            g_tracker = test->tracked;
            g_gazeValid = true;
        }
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", (std::wstring(argv[2]) + L"\\settings.cfg").c_str());
        g_createSwapchain = MakeChain;
        g_destroySwapchain = DropChain;
        g_swapchainImages = ChainImages;
        g_acquireImage = Acquire;
        g_waitImage = WaitImage;
        g_releaseImage = ReleaseImage;
        g_endFrame = Submit;
        g_application = test->application;
        g_runtime = test->runtime;
        if (test->kind == Case::Probe) {
            // The runtime fails while the layer asks a first, throwaway instance what it can do.
            g_refuseProperties = 1;
            const char* text = "a runtime that fails the question for optional extensions: the instance is created all the same";
            try {
                StartLayer(argv[1]);
            } catch (const std::exception&) {
                text = "an exception left the layer's DLL";
            }
            std::ofstream(argv[4], std::ios::binary) << text << ", " << g_instances << " left";
            return *text == 'a' && text[1] == ' ' && g_instances == 1 ? 0 : 1;
        }
        const SetMode setMode = test->layersSent ? LoadFrameGeneration(argv[2]) : nullptr;
        const Layer layer = StartLayer(argv[1]);
        std::string keyStates;
        if (test->keys) Need(fake_keys::Install(GetModuleHandleW(argv[1])), "the layer's keyboard is the test's");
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
                if (test->scene) sizes[v] = {config[v].recommendedImageRectWidth - (farDepth && v == 3 ? 24 : 0), config[v].recommendedImageRectHeight};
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
        // The lenses moved: every edge of each eye's view another one.
        const auto moveLenses = [&] {
            const double by[2][4] = {{1.07, 0.96, 1.03, 0.98}, {0.95, 1.04, 0.97, 1.05}};  // left, right, up, down
            for (int e = 0; e < 2; e++)
                for (int i = 0; i < 4; i++) {
                    float& angle = (&g_eyes.fov[e].angleLeft)[i];
                    angle = float(std::atan(std::tan(double(angle)) * by[e][i]));
                }
        };
        const float apart[2] = {g_eyes.inHead[0].position.x, g_eyes.inHead[1].position.x};
        // The head turns 1.5 degrees a frame, the gaze goes the other way, the lenses drift apart by 1 mm.
        const auto pose = [&](int f, float aside) {
            const float turn = 0.0131f * float(f), look = -0.02f * float(f - 3) + aside;
            g_head.orientation = Times({0.f, std::sin(turn), 0.f, std::cos(turn)}, {std::sin(turn / 2), 0.f, 0.f, std::cos(turn / 2)});
            g_gaze.orientation = {0.f, std::sin(look), 0.f, std::cos(look)};
            for (int e = 0; e < 2; e++) g_eyes.inHead[e].position.x = apart[e] + (e ? 1.f : -1.f) * 0.0000625f * float(f + 1);
        };
        const auto timeOf = [](int f) { return XrTime(1'000'000'000 + f * 11'000'000ll); };
        struct Four {
            XrView view[4];
        };
        const auto locateViews = [&](int f) {
            XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, timeOf(f), (XrSpace)3};
            XrViewState state{XR_TYPE_VIEW_STATE};
            Four four;
            for (XrView& v : four.view) v = {XR_TYPE_VIEW};
            uint32_t count = 0;
            Need(xrLocateViews(session, &locate, &state, 4, &count, four.view) == XR_SUCCESS && count == 4, "four views located");
            return four;
        };
        const auto focusApart = [](const Four& a, const Four& b) { return std::fabs(a.view[2].fov.angleLeft - b.view[2].fov.angleLeft); };
        const bool ahead = test->back == Back::Next || test->back == Back::DrawnNext, twice = test->back == Back::FirstOfTwo || test->back == Back::SecondOfTwo;
        const auto newSession = [&] {
            for (XrSwapchain& chain : chains) {
                Need(xrDestroySwapchain(chain) == XR_SUCCESS, "a swapchain is destroyed");
                chain = XR_NULL_HANDLE;
            }
            Need(xrDestroySession(session) == XR_SUCCESS && xrCreateSession(layer.instance, &sessionInfo, &session) == XR_SUCCESS &&
                     xrBeginSession(session, &begin) == XR_SUCCESS, "a new session begins");
            makeChains(false);
        };
        // With Failures every two frames are a session of their own. In the first one the next creation fails.
        const bool failures = test->kind == Case::Failures, band = test->kind == Case::Band;
        const int frames = band ? 90 : test->kind == Case::Errors ? 200 : Frames;
        g_refuseChains = test->kind == Case::Errors;
        g_countReads = band;
        if (failures) CountCreations(std::make_integer_sequence<int, 25>{});
        g_twoLayers = strstr(test->settings, "dcsvr_two_layers=2") != nullptr;
        std::vector<uint8_t> right;
        int refused = 0, wrong = 0, firstWrong = 0;
        Four next{};
        for (int f = 0; failures || f < frames; f++) {
            const int seed = failures ? f % 2 : f;
            if (failures && f && !seed) newSession();
            if (test->resize && (f == 3 || f == 6)) makeChains(f == 3);
            if (test->lenses != Lenses::Still && f == 4) {
                moveLenses();
                if (test->lenses == Lenses::MovedAnew) newSession();
            }
            XrFrameState frameState{XR_TYPE_FRAME_STATE};
            Need(xrWaitFrame(session, nullptr, &frameState) == XR_SUCCESS && xrBeginFrame(session, nullptr) == XR_SUCCESS, "a frame begins");
            if (test->scene) pose(f, 0);
            Four own = ahead && f ? next : locateViews(f);
            if (twice) {
                // Elsewhere by more than the gaze filter holds still.
                pose(f, 0.06f);
                const Four second = locateViews(f);
                Need(focusApart(own, second) > 0.02f, "the second time the focus is elsewhere");
                if (test->back == Back::SecondOfTwo) own = second;
            }
            if (ahead) {
                pose(f + 1, 0);
                next = locateViews(f + 1);
                Need(f == 0 || focusApart(own, next) > 0.01f, "the next frame's focus is elsewhere");
            }
            if (test->scene) pose(f, 0);
            XrView (&located)[4] = own.view;
            if (test->back == Back::DrawnNext)
                for (int v = 2; v < 4; v++) located[v].fov = next.view[v].fov;
            XrCompositionLayerProjectionView submitted[4];
            for (int v = 0; v < 4; v++) {
                uint32_t index = 0;
                XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
                Need(xrAcquireSwapchainImage(chains[v], nullptr, &index) == XR_SUCCESS && xrWaitSwapchainImage(chains[v], &wait) == XR_SUCCESS, "an image is acquired");
                uint32_t images = 0;
                XrSwapchainImageD3D11KHR textures[3]{{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR}};
                Need(xrEnumerateSwapchainImages(chains[v], 3, &images, reinterpret_cast<XrSwapchainImageBaseHeader*>(textures)) == XR_SUCCESS && index < images, "its images");
                const std::vector<uint8_t> picture = test->scene ? View(located[v], sizes[v]) : Picture(sizes[v], uint32_t(seed * 4 + v));
                g_context->UpdateSubresource(textures[index].texture, 0, nullptr, picture.data(), sizes[v].w * 4, 0);
                Need(xrReleaseSwapchainImage(chains[v], nullptr) == XR_SUCCESS, "it is released");
                submitted[v] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, located[v].pose, (ahead && v > 1 ? next.view : located)[v].fov,
                                {chains[v], {{0, 0}, {int32_t(sizes[v].w), int32_t(sizes[v].h)}}, 0}};
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, 0, (XrSpace)3, 4, submitted};
            const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)};
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, timeOf(f) + (test->back == Back::Unknown ? 3'000'000 : 0), XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, layers};
            if (test->keys) PressKeys(f);
            if (setMode) setMode(test->layersSent[f] != '2' ? 0x101 : 0x200);  // the key's override beside the pause bit
            // No depth while the key holds it off: the engine stops its copies then.
            if (farDepth && (keyStates.empty() || keyStates.back() == '1')) PushDepth(argv[1], located, sizes, uint64_t(f) + 1);
            if (failures) {
                g_failAt = seed ? 0 : f / 2;
                g_made = 0;
                g_out.clear();
                g_ending = true;
                const bool ended = xrEndFrame(session, &end) == XR_SUCCESS;
                g_ending = false;
                g_context->Flush();
                if (!seed && g_failAt > g_made) break;  // each has failed once
                if (!seed) refused += !ended;
                else if (f == 1) right = g_out;
                else if ((!ended || g_out != right) && !wrong++) firstWrong = f / 2;
                continue;
            }
            if (test->kind == Case::Errors) {
                Need(xrEndFrame(session, &end) != XR_SUCCESS, "the frame ends in the error");
                continue;
            }
            g_ending = band;
            g_refuseChains = test->layersSent && test->layersSent[f] == '0';
            g_allowed = g_refuseChains;  // one eye's
            const size_t chainsBefore = g_chains.size();
            Need(xrEndFrame(session, &end) == XR_SUCCESS, "the frame is submitted");
            Need(!g_refuseChains || g_chains.size() == chainsBefore, "one eye's images alone are not kept");
            g_ending = false;
            if (farDepth) warped += (reinterpret_cast<uint32_t (*)()>(GetProcAddress(GetModuleHandleW(argv[1]), "DcsVr_QuadViewsDisparityStatus"))() & 2) != 0;
            if (test->keys) keyStates += reinterpret_cast<uint64_t (*)()>(GetProcAddress(GetModuleHandleW(argv[1]), "DcsVr_QuadViewsDisparityStatus2"))() & 1 ? '1' : '0';
            g_context->Flush();
        }
        if (failures) {
            char text[200];
            snprintf(text, sizeof(text), "%d creations failed, once each: %d frames ended in the error, the frame after it was wrong or missing %d times%s%s", g_failAt - 1,
                     refused, wrong, wrong ? ", the first time after creation " : "", wrong ? std::to_string(firstWrong).c_str() : "");
            std::ofstream(argv[4], std::ios::binary) << text;
            return g_failAt > 20 && refused < g_failAt - 1 && !wrong && !right.empty() ? 0 : 1;
        }
        if (test->kind == Case::Errors) {
            std::ifstream log((std::wstring(argv[2]) + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log").c_str());
            int lines = 0;
            for (std::string line; std::getline(log, line);) lines += line.find("xrEndFrame") != std::string::npos;
            std::ofstream(argv[4], std::ios::binary) << lines << " lines in the log for " << frames << " frames that failed";
            return lines > 0 && lines <= 100 ? 0 : 1;
        }
        Need(g_submitted == frames, "every frame reached the runtime");
        if (band) {
            uint64_t sum = 14695981039346656037ull;
            for (const uint8_t byte : g_out) sum = (sum ^ byte) * 1099511628211ull;
            char text[120];
            snprintf(text, sizeof(text), "%d read-backs in %d frames; pictures %016llx", g_reads, frames, static_cast<unsigned long long>(sum));
            std::ofstream(argv[4], std::ios::binary) << text;
            return 0;
        }
        uint64_t live = 0;
        for (const auto& texture : g_live) live += texture.second;
        xrDestroySession(session);
        g_context->ClearState();
        g_context->Flush();
        uint64_t left = 0;
        for (const auto& texture : g_live) left += texture.second;
        std::ofstream file(argv[4], std::ios::binary);
        if (test->scene) {
            // For the process that started this one: what it saw, and whether it is right.
            char text[200];
            for (int e = 0; e < 2; e++) {
                snprintf(text, sizeof(text), "%s eye %llu texels, %llu off by more than 4 levels, the farthest by %.1f; ", e ? "right" : "left",
                         static_cast<unsigned long long>(g_texels[e]), static_cast<unsigned long long>(g_far[e]), g_worst[e]);
                file << text;
            }
            if (farDepth) file << warped << " of " << Frames << " frames with the Far depth warp, focus " << sizes[2].w << "x" << sizes[2].h << " and " << sizes[3].w << "x" << sizes[3].h << "; ";
            file << (g_small ? "an eye's picture is smaller than its view asks for" : "each eye has the pixels its view asks for");
            std::string layersWanted = test->layersSent ? test->layersSent : "";
            std::replace(layersWanted.begin(), layersWanted.end(), '0', '2');
            if (test->layersSent) file << "; layers sent " << g_layersSent << ", wanted " << layersWanted;
            if (g_other) file << "; a view was submitted that is not the eye's";
            if (g_focusFormat) file << "; the focus in format " << g_focusFormat;
            // Pimax blends the focus right only in UNORM (tools/runtime-probe).
            const bool format = !g_focusFormat || (g_focusFormat == DXGI_FORMAT_R8G8B8A8_UNORM) == (test->runtime == Pimax);
            if (test->keys) file << "; Far depth by its key " << keyStates << ", wanted " << KeyStates;
            const bool sent = !test->layersSent || g_layersSent == layersWanted;
            const bool warps = test->keys ? keyStates == KeyStates && warped == std::count(keyStates.begin(), keyStates.end(), '1') : !farDepth || warped == Frames;
            return file.good() && format && sent && !g_small && !g_other && g_texels[0] && g_texels[1] && !g_far[0] && !g_far[1] && warps ? 0 : 1;
        }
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

    // Runs go side by side. A child inherits the handles that are open when it starts: no file of another run may be then.
    std::mutex g_files;
    bool Run(const wchar_t* dll, const std::wstring& folder, const Case& c, int key, Result& r) {
        std::unique_lock files(g_files);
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
        files.unlock();
        const bool ended = WaitForSingleObject(process.hProcess, 120'000) == WAIT_OBJECT_0;
        DWORD code = 1;
        if (ended) GetExitCodeProcess(process.hProcess, &code);
        else TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        files.lock();
        r.log = ReadAll(log);
        const std::string bytes = ReadAll(result);
        DeleteFileW(result.c_str());
        if (c.scene || c.kind != Case::Pictures) {
            r.log = bytes.empty() ? "the run ended with " + std::to_string(code) : bytes;
            return code == 0;
        }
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
    // Every run first, four at a time (each draws on the processor with threads of its own), then judged in the cases' order.
    const auto twice = [](const Case& c) { return !c.scene && c.kind == Case::Pictures; };  // with the key off and on
    struct Ran {
        bool right = false;
        Result result;
    };
    Ran ran[std::size(Cases)][2];
    std::vector<std::pair<size_t, int>> runs;
    for (size_t i = 0; i < std::size(Cases); i++)
        for (int key = 0; key < (twice(Cases[i]) ? 2 : 1); key++) runs.push_back({i, key});
    std::atomic<size_t> next = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; i++)
        workers.emplace_back([&] {
            for (size_t at; (at = next++) < runs.size();) {
                const auto [which, key] = runs[at];
                ran[which][key].right = Run(argv[1], argv[2], Cases[which], key, ran[which][key].result);
            }
        });
    for (std::thread& worker : workers) worker.join();
    std::map<std::wstring, std::vector<uint8_t>> outputs;
    std::vector<std::string> bands;
    for (size_t i = 0; i < std::size(Cases); i++) {
        const Case& c = Cases[i];
        char name[64]{};
        WideCharToMultiByte(CP_UTF8, 0, c.name, -1, name, sizeof(name), nullptr, nullptr);
        const std::string n = std::string(name) + ": ";
        if (!twice(c)) {
            const Result& r = ran[i][0].result;
            Check(ran[i][0].right, n + r.log);
            if (c.kind == Case::Band) bands.push_back(r.log);
            continue;
        }
        Result &off = ran[i][0].result, &on = ran[i][1].result;
        if (!ran[i][0].right || !ran[i][1].right) {
            Check(false, n + "both runs end well");
            continue;
        }
        size_t different = off.out.size() == on.out.size() ? 0 : ~size_t(0);
        if (!different)
            for (size_t at = 0; at < off.out.size(); at++) different += off.out[at] != on.out[at];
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
        on.out = {};
    }
    const auto pictures = [&](size_t i) { return bands[i].substr(std::min(bands[i].find("pictures"), bands[i].size())); };
    Check(bands.size() == 2 && bands[0].rfind("2 read-backs", 0) == 0 && bands[1].rfind("88 read-backs", 0) == 0 && !pictures(0).empty() && pictures(0) == pictures(1),
          "the band match is read back one frame in 45, with dcsvr_band_stats every frame, and the pictures are the same");
    // The comparison can see the sharpening at all: with it off (either one) the images are others.
    const auto differ = [&](const wchar_t* a, const wchar_t* b) { return !outputs[a].empty() && !outputs[b].empty() && outputs[a] != outputs[b]; };
    Check(differ(L"round", L"focus-only") && differ(L"round", L"periphery-only") && differ(L"focus-only", L"nothing-sharpened") &&
              differ(L"periphery-only", L"nothing-sharpened"), "each sharpening changes the submitted images");
    {
        // The focus's format is the only difference between the runtimes: frame generation joins the stored bytes.
        const std::vector<uint8_t>&a = outputs[L"two-layers"], &b = outputs[L"two-layers-pimax"];
        size_t others = a.size() == b.size() ? 0 : ~size_t(0);
        int worst = 0;
        for (size_t i = 0; !a.empty() && i < a.size() && i < b.size(); i++) others += a[i] != b[i], worst = std::max(worst, std::abs(a[i] - b[i]));
        char text[160];
        snprintf(text, sizeof(text), "Pimax and another runtime get the same bytes in two layers: %zu bytes, %zu differ, by %d at most", a.size(), others, worst);
        Check(!a.empty() && others == 0, text);
    }
    printf(g_failed ? "qv_frame_test: %d check(s) failed\n" : "qv_frame_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
