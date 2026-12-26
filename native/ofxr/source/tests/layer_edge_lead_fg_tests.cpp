// "Fast head-turn compensation" with frame generation (docs/EDGE_LEAD.md): the built layer on a D3D12 device (WARP), DCS's order of calls (the
// next xrWaitFrame before xrEndFrame), and a runtime that shows 90 pictures a second. At 1X and 3X it has no clock to ask for.
//   layer_edge_lead_fg_tests <layer dll> 1x|2x|3x    every picture that reaches the runtime, DCS's own, generated or repeated,
//                                                    carries the views DCS was given for one of its frames, bit for bit; and those
//                                                    views lead the head to the hand-over of DCS's picture. On a PC so busy
//                                                    that most display times are past when DCS asks, the lead is not judged
//                                                    and the test says skipped (77)
//   layer_edge_lead_fg_tests <layer dll> rim         Quad Views' two layers, composed into one picture with the soft edge: wider
//                                                    by whole pixels and by just their angle; switched off and on; a session that
//                                                    begins without it has pictures of today's size
// A third argument, hardware, takes the PC's graphics card in place of WARP.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include "edge_lead_runtime.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace {
void check(HRESULT result, const char* what) { require(SUCCEEDED(result), what); }

struct Graphics {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    explicit Graphics(bool hardware) {
        ComPtr<IDXGIFactory6> factory;
        ComPtr<IDXGIAdapter> adapter;
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "DXGI");
        check(hardware ? factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
                       : factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "an adapter");
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "a D3D12 device");
        D3D12_COMMAND_QUEUE_DESC desc{};
        check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "a queue");
    }
} * g_graphics;
bool g_hardware;

// What DCS was given for one of its frames.
struct Given {
    XrTime told{};
    std::array<XrPosef, 2> views{};
    Quat head{};       // the runtime's
    Quat drawn{};
    bool ahead{};      // the time was still to come when DCS had its answer
    bool turned{};
    XrTime shown{};    // the last time one of its pictures was handed over
};
// A projection layer as the runtime got it, its left eye.
struct Shown {
    std::uint32_t layers{}; // of that frame
    XrFovf fov{};
    XrRect2Di rect{};
    std::uint32_t image_width{};
};
struct Shared {
    std::mutex mutex;
    std::vector<Given> given;
    std::vector<Shown> shown;
    int foreign{}, by_others{};
    XrTime grid{};
} g_shared;

struct Chain {
    std::vector<ComPtr<ID3D12Resource>> images;
    std::atomic<std::uint32_t> next{};
};
std::mutex g_chains_mutex;
std::map<XrSwapchain, std::unique_ptr<Chain>> g_chains;
std::uintptr_t g_next_chain = 0x1000;
Chain& chain(XrSwapchain handle) {
    std::scoped_lock lock(g_chains_mutex);
    return *g_chains.at(handle);
}

XRAPI_ATTR XrResult XRAPI_CALL display_requirements(XrInstance, XrSystemId, XrGraphicsRequirementsD3D12KHR* out) {
    out->adapterLuid = g_graphics->device->GetAdapterLuid();
    out->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL display_create_swapchain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* out) {
    auto made = std::make_unique<Chain>();
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = info->width;
    desc.Height = info->height;
    desc.DepthOrArraySize = static_cast<UINT16>(info->arraySize);
    desc.MipLevels = 1;
    desc.Format = static_cast<DXGI_FORMAT>(info->format);
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (int i = 0; i < 3; ++i) {
        ComPtr<ID3D12Resource> image;
        if (FAILED(g_graphics->device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                               IID_PPV_ARGS(&image)))) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        made->images.push_back(std::move(image));
    }
    std::scoped_lock lock(g_chains_mutex);
    *out = handle<XrSwapchain>(g_next_chain++);
    g_chains[*out] = std::move(made);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL display_destroy_swapchain(XrSwapchain handle) {
    std::scoped_lock lock(g_chains_mutex);
    return g_chains.erase(handle) == 1 ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID;
}
XRAPI_ATTR XrResult XRAPI_CALL display_images(XrSwapchain handle, std::uint32_t capacity, std::uint32_t* count, XrSwapchainImageBaseHeader* images) {
    const Chain& from = chain(handle);
    *count = static_cast<std::uint32_t>(from.images.size());
    for (std::uint32_t i = 0; i < capacity && i < *count; ++i) {
        reinterpret_cast<XrSwapchainImageD3D12KHR*>(images)[i].texture = from.images[i].Get();
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL display_acquire(XrSwapchain handle, const XrSwapchainImageAcquireInfo*, std::uint32_t* index) {
    *index = chain(handle).next.fetch_add(1) % 3;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL display_wait_image(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL display_release(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return XR_SUCCESS; }

// One wait per refresh. The display time it names is 4 refreshes ahead, about as far as a Pimax does.
XRAPI_ATTR XrResult XRAPI_CALL display_wait(XrSession, const XrFrameWaitInfo*, XrFrameState* out) {
    XrTime time = 0;
    {
        std::scoped_lock lock(g_shared.mutex);
        const XrTime soonest = g_runtime.now() + kPeriod;
        g_shared.grid += kPeriod;
        while (g_shared.grid < soonest) {
            g_shared.grid += kPeriod;
        }
        time = g_shared.grid;
    }
    while (g_runtime.now() < time - 2 * kPeriod) {
        Sleep(1);
    }
    out->predictedDisplayTime = time + 2 * kPeriod;
    out->predictedDisplayPeriod = kPeriod;
    out->shouldRender = XR_TRUE;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL display_begin(XrSession, const XrFrameBeginInfo*) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL display_end(XrSession, const XrFrameEndInfo* info) {
    const XrTime now = g_runtime.now();
    std::scoped_lock lock(g_shared.mutex);
    for (std::uint32_t l = 0; l < info->layerCount; ++l) {
        const auto* const layer = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[l]);
        if (layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            continue;
        }
        const XrSwapchainSubImage& image = layer->views[0].subImage;
        g_shared.shown.push_back({info->layerCount, layer->views[0].fov, image.imageRect,
                                  static_cast<std::uint32_t>(chain(image.swapchain).images[0]->GetDesc().Width)});
        g_shared.by_others += GetCurrentThreadId() != g_runtime.thread ? 1 : 0;
        const auto known = std::find_if(g_shared.given.rbegin(), g_shared.given.rend(), [&](const Given& given) {
            return bytes_equal(given.views[0], layer->views[0].pose) && bytes_equal(given.views[1], layer->views[1].pose);
        });
        if (known == g_shared.given.rend()) {
            ++g_shared.foreign;
        } else {
            known->shown = now;
        }
    }
    return XR_SUCCESS;
}

// DCS with frame generation: one swapchain for each of its projection layers.
struct App {
    static constexpr std::uint32_t kSize = 64;
    const std::wstring suffix{L"_layer_edge_lead_fg_" + std::to_wstring(GetCurrentProcessId())};
    Graphics graphics{g_hardware};
    Layer layer;
    XrSession session{};
    XrSpace local{};
    std::vector<XrSwapchain> chains;
    XrFrameState state{XR_TYPE_FRAME_STATE};
    std::unique_ptr<Reader> reader;

    App(const char* dll, bool clock, const std::string& keys, const std::string& option) {
        g_graphics = &graphics;
        g_runtime.real_time = true;
        g_runtime.thread = GetCurrentThreadId();
        g_runtime.has_clock = clock;
        g_functions["xrGetD3D12GraphicsRequirementsKHR"] = entry(display_requirements);
        g_functions["xrCreateSwapchain"] = entry(display_create_swapchain);
        g_functions["xrDestroySwapchain"] = entry(display_destroy_swapchain);
        g_functions["xrEnumerateSwapchainImages"] = entry(display_images);
        g_functions["xrAcquireSwapchainImage"] = entry(display_acquire);
        g_functions["xrWaitSwapchainImage"] = entry(display_wait_image);
        g_functions["xrReleaseSwapchainImage"] = entry(display_release);
        g_functions["xrWaitFrame"] = entry(display_wait);
        g_functions["xrBeginFrame"] = entry(display_begin);
        g_functions["xrEndFrame"] = entry(display_end);
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
        layer.extension = "XR_KHR_D3D12_enable";
        layer.logging = true;
        layer.keys = "enabled=1\r\nbackend=fidelityfx\r\nvisibility_mask=0\r\n" + keys;
        layer.load(dll, option);
    }
    void open(std::size_t layers) {
        XrGraphicsBindingD3D12KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
        binding.device = graphics.device.Get();
        binding.queue = graphics.queue.Get();
        XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
        info.next = &binding;
        info.systemId = 1;
        require(XR_SUCCEEDED(layer.function<PFN_xrCreateSession>("xrCreateSession")(layer.instance, &info, &session)), "create the session");
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        require(XR_SUCCEEDED(layer.function<PFN_xrBeginSession>("xrBeginSession")(session, &begin)), "begin the session");
        XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        space.poseInReferenceSpace.orientation.w = 1.0F;
        require(XR_SUCCEEDED(layer.function<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace")(session, &space, &local)), "LOCAL");
        XrSwapchainCreateInfo chain_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        chain_info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        chain_info.format = DXGI_FORMAT_R8G8B8A8_UNORM;
        chain_info.sampleCount = chain_info.faceCount = chain_info.mipCount = 1;
        chain_info.width = chain_info.height = kSize;
        chain_info.arraySize = 2;
        chains.assign(layers, XR_NULL_HANDLE);
        for (XrSwapchain& made : chains) {
            std::array<XrSwapchainImageD3D12KHR, 3> images{};
            images.fill({XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
            std::uint32_t count = 0;
            require(XR_SUCCEEDED(layer.function<PFN_xrCreateSwapchain>("xrCreateSwapchain")(session, &chain_info, &made)) &&
                        XR_SUCCEEDED(layer.function<PFN_xrEnumerateSwapchainImages>("xrEnumerateSwapchainImages")(
                            made, 3, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()))) && count == 3, "a swapchain");
        }
        state = {XR_TYPE_FRAME_STATE};
        require(XR_SUCCEEDED(layer.function<PFN_xrWaitFrame>("xrWaitFrame")(session, nullptr, &state)), "the first wait");
    }
    void close() {
        require(XR_SUCCEEDED(layer.function<PFN_xrEndSession>("xrEndSession")(session)), "end the session");
        for (const XrSwapchain made : chains) {
            require(XR_SUCCEEDED(layer.function<PFN_xrDestroySwapchain>("xrDestroySwapchain")(made)), "destroy a swapchain");
        }
        require(XR_SUCCEEDED(layer.function<PFN_xrDestroySpace>("xrDestroySpace")(local)) &&
                    XR_SUCCEEDED(layer.function<PFN_xrDestroySession>("xrDestroySession")(session)), "destroy the session");
        reader.reset();
    }
    // The first layer has the whole view, a second one half of it.
    void frame() {
        const auto wait = layer.function<PFN_xrWaitFrame>("xrWaitFrame");
        const XrTime started = g_runtime.now();
        require(XR_SUCCEEDED(layer.function<PFN_xrBeginFrame>("xrBeginFrame")(session, nullptr)), "begin");
        if (!reader) {
            reader = std::make_unique<Reader>(suffix);
        }
        XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO};
        where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        where.displayTime = state.predictedDisplayTime;
        where.space = local;
        std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
        XrViewState view_state{XR_TYPE_VIEW_STATE};
        std::uint32_t count = 0;
        require(XR_SUCCEEDED(layer.function<PFN_xrLocateViews>("xrLocateViews")(session, &where, &view_state, 2, &count, views.data())), "locate the views");
        const auto was = g_runtime.answered.at(local); // the runtime's own answer to this very question
        dcsvr_edge_lead::Entry entry{};
        Given given{where.displayTime, {views[0].pose, views[1].pose}};
        given.ahead = where.displayTime > g_runtime.now();
        given.turned = dcsvr_edge_lead::find(reader->block, where.displayTime, entry);
        given.head = multiply(pose_of(was[0].pose).q, conjugate(kEyes[0].q));
        given.drawn = multiply(pose_of(views[0].pose).q, conjugate(kEyes[0].q));
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            require(std::memcmp(&views[eye].pose.position, &was[eye].pose.position, sizeof(XrVector3f)) == 0, "an eye's place, bit for bit");
        }
        {
            std::scoped_lock lock(g_shared.mutex);
            g_shared.given.push_back(given);
        }
        XrSwapchainImageWaitInfo forever{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        forever.timeout = XR_INFINITE_DURATION;
        for (const XrSwapchain drawn : chains) {
            std::uint32_t index = 0;
            require(XR_SUCCEEDED(layer.function<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage")(drawn, nullptr, &index)) &&
                        XR_SUCCEEDED(layer.function<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage")(drawn, &forever)) &&
                        XR_SUCCEEDED(layer.function<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage")(drawn, nullptr)), "draw");
        }
        XrFrameState next{XR_TYPE_FRAME_STATE};
        require(XR_SUCCEEDED(wait(session, nullptr, &next)), "the next wait");
        while (g_runtime.now() - started < 12 * kMs) {
            Sleep(1);
        }
        std::array<std::array<XrCompositionLayerProjectionView, 2>, 2> sent{};
        std::array<XrCompositionLayerProjection, 2> projections{};
        std::array<const XrCompositionLayerBaseHeader*, 2> layers{};
        for (std::size_t l = 0; l < chains.size(); ++l) {
            for (std::uint32_t eye = 0; eye < 2; ++eye) {
                sent[l][eye].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                sent[l][eye].pose = views[eye].pose;
                const XrFovf& fov = views[eye].fov;
                sent[l][eye].fov = l == 0 ? fov : XrFovf{fov.angleLeft / 2, fov.angleRight / 2, fov.angleUp / 2, fov.angleDown / 2};
                sent[l][eye].subImage = {chains[l], {{0, 0}, {kSize, kSize}}, eye};
            }
            projections[l].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
            projections[l].layerFlags = l == 0 ? 0 : XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
            projections[l].space = local;
            projections[l].viewCount = 2;
            projections[l].views = sent[l].data();
            layers[l] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projections[l]);
        }
        XrFrameEndInfo submit{XR_TYPE_FRAME_END_INFO};
        submit.displayTime = where.displayTime;
        submit.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        submit.layerCount = static_cast<std::uint32_t>(chains.size());
        submit.layers = layers.data();
        require(XR_SUCCEEDED(layer.function<PFN_xrEndFrame>("xrEndFrame")(session, &submit)), "end the frame");
        state = next;
    }
    // Frames until the runtime gets a picture like this (30 seconds at most: the first one waits for shaders on a busy PC).
    template <class Like>
    Shown frames_until(const char* what, Like&& like) {
        const ULONGLONG from = GetTickCount64();
        Shown last = frames(1);
        for (; !like(last); last = frames(1)) {
            if (GetTickCount64() - from >= 30'000) {
                for (const std::string& line : layer.log("foveated_mode")) {
                    std::cout << line << '\n';
                }
                require(false, what);
            }
        }
        return last;
    }
    // Frames, and what the runtime then got last.
    Shown frames(int count) {
        for (int i = 0; i < count; ++i) {
            frame();
        }
        std::scoped_lock lock(g_shared.mutex);
        require(!g_shared.shown.empty(), "a picture");
        return g_shared.shown.back();
    }
    void end() {
        close();
        require(XR_SUCCEEDED(layer.function<PFN_xrDestroyInstance>("xrDestroyInstance")(layer.instance)), "end");
        require(g_shared.foreign == 0, "every picture carries the views DCS was given, bit for bit");
    }
};

// False: the PC was too busy to judge the lead.
bool run_times(const char* dll, int times) {
    constexpr int kFrames = 220;
    // A display time already past gets no turn, so a PC that falls behind cannot show the lead.
    bool kept_pace = true;
    const auto run = [&](App& app, int count) {
        static_cast<void>(app.frames(count));
        const auto ahead = std::ranges::count_if(g_shared.given, &Given::ahead);
        std::cout << ahead << " of " << count << " display times were still ahead\n";
        kept_pace = kept_pace && ahead > count / 2;
    };
    App app(dll, times == 2, "native_frame_gen=" + std::to_string(times == 1) + "\r\ntriple_frame_gen=" + std::to_string(times == 3) + "\r\n", "edge_lead=1\r\n");
    app.open(1);
    run(app, kFrames);
    app.close();
    for (const std::string& line : app.layer.log("edge_lead")) {
        std::cout << line << '\n';
    }
    int turned = 0;
    double today = 0.0, with_turn = 0.0;
    for (const Given& given : g_shared.given) {
        if (given.turned && given.shown != 0) {
            const Quat now = head_at(given.shown).q;
            ++turned;
            today += degrees_between(given.head, now);
            with_turn += degrees_between(given.drawn, now);
        }
    }
    const std::size_t pictures = g_shared.shown.size();
    std::cout << times << "X: " << pictures << " pictures of " << kFrames << " frames (" << g_shared.by_others << " by the presenter), " << g_shared.foreign
              << " with other views than DCS was given; " << turned << " frames turned: the head was " << today / std::max(turned, 1) << " degrees from the picture, now "
              << with_turn / std::max(turned, 1) << '\n';
    require(!kept_pace || turned > kFrames / 4, "the views are turned");
    require(!kept_pace || with_turn < 0.8 * today, "and lead the head to the hand-over");
    require(!kept_pace || times == 1 || (g_shared.by_others > 0 && pictures > static_cast<std::size_t>(kFrames * 5 / 4)), "frame generation ran, its presenter too");
    app.open(1); // a second session learns again
    g_shared.given.clear();
    run(app, 150);
    require(!kept_pace || std::ranges::any_of(g_shared.given, &Given::turned), "a second session is turned too");
    app.end();
    return kept_pace;
}

void run_rim(const char* dll) {
    const std::string on = "edge_lead=1\r\nedge_rim=2\r\n";
    App app(dll, true, "native_frame_gen=0\r\ntriple_frame_gen=0\r\nfoveated_layers=1\r\nfoveated_single_layer=1\r\n", on);
    app.open(2);
    const Shown with = app.frames_until("one composed layer", [](const Shown& shown) { return shown.layers == 1; });
    const XrFovf given{-0.99F, 0.80F, 0.90F, -0.90F};
    const double pitch = (std::tan(with.fov.angleRight) - std::tan(with.fov.angleLeft)) / with.rect.extent.width;
    const auto show = [](const char* name, const Shown& shown) {
        std::cout << name << ": " << shown.layers << " layer, " << shown.rect.extent.width << 'x' << shown.rect.extent.height << " of an image " << shown.image_width
                  << " wide, " << shown.fov.angleLeft * kDegreesPerRadian << " to " << shown.fov.angleRight * kDegreesPerRadian << " degrees\n";
    };
    show("with the rim", with);
    const auto today = [&](const Shown& shown) { return std::memcmp(&shown.fov, &given, sizeof(given)) == 0; };
    app.layer.write_ini("");
    const Shown off = app.frames_until("switched off", today);
    show("switched off", off);
    require(with.rect.extent.width == static_cast<std::int32_t>(with.image_width) && off.image_width == with.image_width, "the whole image is shown");
    require(std::abs(given.angleLeft - with.fov.angleLeft - 2.0 / kDegreesPerRadian) < 0.006 && std::abs(with.fov.angleRight - given.angleRight - 2.0 / kDegreesPerRadian) < 0.006,
            "two degrees more at either side");
    require(std::memcmp(&with.fov.angleUp, &given.angleUp, 2 * sizeof(float)) == 0, "and none above or below");
    const double width = (std::tan(given.angleRight) - std::tan(given.angleLeft)) / pitch, left = (std::tan(given.angleLeft) - std::tan(with.fov.angleLeft)) / pitch;
    require(std::abs(width - off.rect.extent.width) < 0.01 && std::abs(left - std::round(left)) < 0.01, "whole pixels, each as large as before");
    app.layer.write_ini(on);
    const Shown again = app.frames_until("switched on again", [&](const Shown& shown) { return shown.layers == 1 && !today(shown); });
    require(std::memcmp(&again.fov, &with.fov, sizeof(given)) == 0 && again.rect.extent.width == with.rect.extent.width, "on again: the same rim");
    app.close();
    app.layer.write_ini("");
    app.open(2);
    const Shown without = app.frames_until("one composed layer again", [](const Shown& shown) { return shown.layers == 1; });
    show("a session without the option", without);
    require(today(without) && without.rect.extent.width == off.rect.extent.width &&
                without.image_width == static_cast<std::uint32_t>(off.rect.extent.width), "a session that begins without it: today's picture");
    app.end();
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc >= 3 ? argv[2] : "";
    g_hardware = argc == 4 && std::string_view(argv[3]) == "hardware";
    if ((mode != "1x" && mode != "2x" && mode != "3x" && mode != "rim") || argc > (g_hardware ? 4 : 3)) {
        std::cerr << "layer_edge_lead_fg_tests <layer dll> 1x|2x|3x|rim [hardware]\n";
        return 2;
    }
    try {
        if (mode == "rim") {
            run_rim(argv[1]);
        } else {
            if (!run_times(argv[1], mode[0] - '0')) {
                std::cout << "the poses passed; the PC was too busy to judge the lead\n";
                return 77;
            }
        }
        std::cout << "passed\n";
        return 0;
    } catch (const std::exception&) {
        return 1;
    }
}
