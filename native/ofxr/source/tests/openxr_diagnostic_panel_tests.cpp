// DCS VR Control diagnostic panel through the real OpenXrFpsOverlay on WARP:
// lazy second swapchain, layer budget, live Cheeky status block, GPU pixels.
#include "xrfg/dcsvr_flight_keys.h"
#include "xrfg/openxr_fps_overlay.hpp"
#include <openxr/openxr_platform.h>
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace {
void check(bool pass, const char* message) { if (!pass) throw std::runtime_error(message); }
template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }
const auto session = handle<XrSession>(2);
const auto overlay_space = handle<XrSpace>(4);
bool d3d11{};
ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> queue;
ComPtr<ID3D11Device> device11;
struct Chain {
    std::uint32_t width{}, height{}, acquired{}, released{}, acquires{};
    std::vector<ComPtr<ID3D12Resource>> textures;
    std::vector<ComPtr<ID3D11Texture2D>> textures11;
};
std::map<std::uintptr_t, Chain> chains;
std::uintptr_t next_chain{5};
unsigned destroyed{}, max_layers{4}, observed_count{};
std::vector<const XrCompositionLayerQuad*> observed_quads;
std::vector<XrExtent2Di> observed_extents; // of those quads: they are gone when xrEndFrame returns

XrResult XRAPI_CALL create_space(XrSession, const XrReferenceSpaceCreateInfo*, XrSpace* output) { *output = overlay_space; return XR_SUCCESS; }
XrResult XRAPI_CALL destroy_space(XrSpace) { return XR_SUCCESS; }
XrResult XRAPI_CALL formats(XrSession, std::uint32_t capacity, std::uint32_t* count, std::int64_t* output) {
    *count = 1; if (capacity) output[0] = DXGI_FORMAT_R8G8B8A8_UNORM; return XR_SUCCESS;
}
XrResult XRAPI_CALL properties(XrInstance, XrSystemId, XrSystemProperties* output) {
    output->graphicsProperties = {4096, 4096, max_layers}; return XR_SUCCESS;
}
XrResult XRAPI_CALL create_chain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* output) {
    check(info->arraySize == 1 && info->format == DXGI_FORMAT_R8G8B8A8_UNORM &&
        (info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT), "overlay swapchain description");
    auto& chain = chains[next_chain];
    chain.width = info->width; chain.height = info->height;
    if (d3d11) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = info->width; desc.Height = info->height; desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        chain.textures11.resize(3);
        for (auto& texture : chain.textures11) check(SUCCEEDED(device11->CreateTexture2D(&desc, nullptr, &texture)), "D3D11 texture");
    } else {
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = info->width; desc.Height = info->height; desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        chain.textures.resize(3);
        for (auto& texture : chain.textures) check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
            &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&texture))), "D3D12 texture");
    }
    *output = handle<XrSwapchain>(next_chain++);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL destroy_chain(XrSwapchain) { ++destroyed; return XR_SUCCESS; }
XrResult XRAPI_CALL enumerate(XrSwapchain swapchain, std::uint32_t capacity, std::uint32_t* count, XrSwapchainImageBaseHeader* output) {
    auto& chain = chains.at(reinterpret_cast<std::uintptr_t>(swapchain));
    *count = 3;
    if (capacity) for (unsigned i = 0; i < 3; ++i) {
        if (d3d11) reinterpret_cast<XrSwapchainImageD3D11KHR*>(output)[i].texture = chain.textures11[i].Get();
        else reinterpret_cast<XrSwapchainImageD3D12KHR*>(output)[i].texture = chain.textures[i].Get();
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL acquire(XrSwapchain swapchain, const XrSwapchainImageAcquireInfo*, std::uint32_t* index) {
    auto& chain = chains.at(reinterpret_cast<std::uintptr_t>(swapchain));
    chain.acquired = chain.acquires++ % 3; *index = chain.acquired; return XR_SUCCESS;
}
XrResult XRAPI_CALL wait(XrSwapchain, const XrSwapchainImageWaitInfo* info) {
    check(info->timeout == 0, "blocking image wait"); return XR_SUCCESS;
}
XrResult XRAPI_CALL release(XrSwapchain swapchain, const XrSwapchainImageReleaseInfo*) {
    auto& chain = chains.at(reinterpret_cast<std::uintptr_t>(swapchain));
    chain.released = chain.acquired; return XR_SUCCESS;
}
// The next xrEndFrame stays inside the runtime until let go, as a busy compositor holds the presenter's.
std::atomic<bool> hold_end{}, end_held{};
XrResult XRAPI_CALL end(XrSession, const XrFrameEndInfo* info) {
    if (hold_end.load()) {
        end_held = true;
        while (hold_end.load()) std::this_thread::yield();
        end_held = false;
    }
    observed_count = info->layerCount;
    check(info->layerCount <= max_layers, "exceeded maxLayerCount");
    observed_quads.clear();
    observed_extents.clear();
    for (std::uint32_t i = 1; i < info->layerCount; ++i) {
        const auto* quad = reinterpret_cast<const XrCompositionLayerQuad*>(info->layers[i]);
        if (quad->type != XR_TYPE_COMPOSITION_LAYER_QUAD) continue;
        check(quad->space == overlay_space && quad->layerFlags == XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT &&
            chains.count(reinterpret_cast<std::uintptr_t>(quad->subImage.swapchain)), "invalid overlay quad");
        observed_quads.push_back(quad);
        observed_extents.push_back(quad->subImage.imageRect.extent);
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL get(XrInstance, const char* name, PFN_xrVoidFunction* output) {
#define FN(n, f) if (std::strcmp(name, n) == 0) { *output = reinterpret_cast<PFN_xrVoidFunction>(f); return XR_SUCCESS; }
    FN("xrCreateReferenceSpace", create_space) FN("xrDestroySpace", destroy_space)
    FN("xrCreateSwapchain", create_chain) FN("xrDestroySwapchain", destroy_chain)
    FN("xrEnumerateSwapchainFormats", formats) FN("xrEnumerateSwapchainImages", enumerate)
    FN("xrAcquireSwapchainImage", acquire) FN("xrWaitSwapchainImage", wait) FN("xrReleaseSwapchainImage", release)
    FN("xrGetSystemProperties", properties)
#undef FN
    *output = nullptr; return XR_ERROR_FUNCTION_UNSUPPORTED;
}

// Test-only readback of the last released image of `chain`.
std::size_t pixel_count(const Chain& chain, std::uint32_t wanted) {
    std::size_t result{};
    if (d3d11) {
        D3D11_TEXTURE2D_DESC desc{}; chain.textures11[chain.released]->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(SUCCEEDED(device11->CreateTexture2D(&desc, nullptr, &staging)), "staging11");
        ComPtr<ID3D11DeviceContext> context; device11->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), chain.textures11[chain.released].Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map11");
        for (unsigned y = 0; y < chain.height; ++y) {
            const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch);
            for (unsigned x = 0; x < chain.width; ++x) result += row[x] == wanted;
        }
        context->Unmap(staging.Get(), 0);
        return result;
    }
    auto* texture = chain.textures[chain.released].Get();
    const auto desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT64 bytes{};
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{}; buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes; buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback; ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list; ComPtr<ID3D12Fence> fence;
    check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "readback12");
    check(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))), "allocator12");
    check(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))), "list12");
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = texture; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{}, dest{};
    source.pResource = texture; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dest.pResource = readback.Get(); dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dest.PlacedFootprint = footprint;
    list->CopyTextureRegion(&dest, 0, 0, 0, &source, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter); list->ResourceBarrier(1, &barrier);
    check(SUCCEEDED(list->Close()), "close12");
    ID3D12CommandList* lists[]{list.Get()}; queue->ExecuteCommandLists(1, lists);
    check(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))), "fence12");
    check(SUCCEEDED(queue->Signal(fence.Get(), 1)), "signal12");
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    check(event && SUCCEEDED(fence->SetEventOnCompletion(1, event)), "event12");
    check(WaitForSingleObject(event, 60000) == WAIT_OBJECT_0, "GPU readback timed out"); CloseHandle(event);
    void* mapped{}; const D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)};
    check(SUCCEEDED(readback->Map(0, &range, &mapped)), "map12");
    for (unsigned y = 0; y < chain.height; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(mapped) + footprint.Offset + y * footprint.Footprint.RowPitch);
        for (unsigned x = 0; x < chain.width; ++x) result += row[x] == wanted;
    }
    const D3D12_RANGE empty{}; readback->Unmap(0, &empty);
    return result;
}
const Chain* panel_chain() {
    for (const auto& [id, chain] : chains) if (chain.width == xrfg::kDiagnosticPanelWidth) return &chain;
    return nullptr;
}
void write_position(const std::filesystem::path& ini, const char* position) {
    std::ofstream(ini, std::ios::binary | std::ios::trunc) << "[overlay]\r\nposition=" << position << "\r\n";
}

unsigned key_held{}; // the virtual key held down now
bool key_down(const xrfg::DiagnosticHotkey& key) { return key.virtual_key == key_held; }

// What a refresh draws while the presenter is inside xrEndFrame is not lost: its upload waits for the application's
// next frame, not for the next refresh; and until then nothing drawn before the panel, the key's line or the counter
// was hidden comes back.
void test_drawn_while_presenting(XrFrameEndInfo& info, const std::filesystem::path& ini) {
    constexpr unsigned kPanelKey = 123, kFgKey = 122;
    SetEnvironmentVariableW(L"DCSVR_DIAG_OVERLAY", nullptr);
    SetEnvironmentVariableW(L"DCSVR_FG_HOTKEY", L"122:6");
    chains.clear();
    write_position(ini, "upper_right");
    xrfg::set_overlay_keys_for_tests(&key_down);
    {
        xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
            device.Get(), queue.Get(), device11.Get(), ini, nullptr);
        overlay.set_fg_mode_key_handler([] { return xrfg::FgMode::fixed2; });
        const auto frame = [&](unsigned key) {
            key_held = key;
            overlay.application_frame(&info);
        };
        const auto press = [&](unsigned key) { frame(key); frame(0); };
        const auto press_while_presenting = [&](unsigned key) {
            hold_end = true;
            std::thread presenter([&] { static_cast<void>(overlay.end_frame(&info, true)); });
            while (!end_held.load()) std::this_thread::yield();
            press(key);
            hold_end = false;
            presenter.join();
        };
        // The quads the next xrEndFrame carries: the counter's, the panel's rows (0: none).
        struct Shown { bool counter{}; int rows{}; };
        const auto shown = [&] {
            check(overlay.end_frame(&info, false) == XR_SUCCESS, "end frame");
            Shown result;
            for (const XrExtent2Di& extent : observed_extents) {
                if (extent.width == static_cast<int>(xrfg::kDiagnosticPanelWidth)) result.rows = extent.height;
                else result.counter = true;
            }
            return result;
        };
        constexpr int kWhole = xrfg::kDiagnosticPanelHeight, kLine = xrfg::kDiagnosticPanelFlashHeight;
        xrfg::GenerationStatus native{true, true, true, false, false, 2}; // the one green line here
        native.native = true;
        overlay.set_generation_status(native);
        press(kPanelKey);
        check(shown().rows == kWhole && pixel_count(*panel_chain(), 0xff70eb40u) > 0, "late: the panel, native 1x");
        press(kPanelKey);
        check(shown().rows == 0, "late: the panel hidden");
        overlay.set_generation_status({true, false, true, false, false, 2});
        press_while_presenting(kPanelKey);
        check(overlay.diagnostic_visible() && shown().rows == 0, "late: the panel came back with what it showed before");
        frame(0);
        check(shown().rows == kWhole && pixel_count(*panel_chain(), 0xff70eb40u) == 0,
            "late: the panel is not there on the application's next frame");
        press(kPanelKey);
        check(shown().rows == 0, "late: the panel hidden again");
        press_while_presenting(kFgKey);
        check(shown().rows == 0, "late: the key's line shows the panel's old image");
        frame(0);
        check(shown().rows == kLine, "late: the key's line is not there on the application's next frame");
        press(kPanelKey);
        check(shown().rows == kWhole, "late: the panel beside the key's line");
        press_while_presenting(kPanelKey);
        check(shown().rows == 0, "late: the hidden panel's image is shown as the key's line");
        frame(0);
        check(shown().rows == kLine, "late: the key's line alone again");
        // The counter off and on.
        const auto refresh = [&](const char* where) {
            write_position(ini, where);
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
        };
        refresh("off");
        frame(0);
        check(!shown().counter, "late: the counter off");
        refresh("upper_right");
        press_while_presenting(0);
        check(!shown().counter, "late: the counter came back with its old number");
        frame(0);
        check(shown().counter, "late: the counter is not there on the application's next frame");
    }
    xrfg::set_overlay_keys_for_tests(nullptr);
    SetEnvironmentVariableW(L"DCSVR_FG_HOTKEY", nullptr);
}

// A GPU that never gets to the overlay's last upload does not hold the session's end.
void test_teardown_with_a_stopped_queue(XrFrameEndInfo& info, const std::filesystem::path& ini) {
    if (d3d11) return;
    SetEnvironmentVariableW(L"DCSVR_DIAG_OVERLAY", nullptr);
    write_position(ini, "upper_right");
    auto overlay = std::make_unique<xrfg::OpenXrFpsOverlay>(handle<XrInstance>(1), session, 1, get, end,
        device.Get(), queue.Get(), device11.Get(), ini, nullptr);
    ComPtr<ID3D12Fence> gate;
    check(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))) &&
        SUCCEEDED(queue->Wait(gate.Get(), 1)), "stopped queue");
    overlay->application_frame(&info);
    const auto begun = std::chrono::steady_clock::now();
    auto gone = std::async(std::launch::async, [&] { overlay.reset(); });
    const bool in_time = gone.wait_for(std::chrono::seconds(8)) == std::future_status::ready;
    const auto took = std::chrono::steady_clock::now() - begun;
    check(SUCCEEDED(gate->Signal(1)), "stopped queue: let go");
    gone.wait();
    check(in_time, "the overlay waits without end for its last upload");
    check(took >= std::chrono::milliseconds(1900), "the overlay did not wait for its last upload");
}
}

int main(int argc, char** argv) {
    const auto ini = std::filesystem::temp_directory_path() /
        (L"ofxr-diagnostic-panel-test-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    HANDLE mapping{};
    void* view{};
    try {
        d3d11 = argc > 1 && std::string(argv[1]) == "d3d11";
        if (d3d11) {
            check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device11, nullptr, nullptr)), "WARP D3D11");
        } else {
            ComPtr<IDXGIFactory4> factory; ComPtr<IDXGIAdapter> warp;
            check(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))), "WARP adapter");
            check(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))), "WARP D3D12");
            D3D12_COMMAND_QUEUE_DESC desc{};
            check(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))), "queue12");
        }
        XrCompositionLayerProjectionView projection_view{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        projection_view.fov = {-0.8f, 0.8f, 0.8f, -0.8f};
        projection_view.subImage.imageRect.extent = {2688, 2784};
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        projection.viewCount = 1; projection.views = &projection_view;
        std::array<const XrCompositionLayerBaseHeader*, 4> layers{};
        layers.fill(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection));
        XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO}; info.layerCount = 1; info.layers = layers.data();
        write_position(ini, "upper_right");

        // Hidden by default: no second swapchain is ever made.
        SetEnvironmentVariableW(L"DCSVR_DIAG_OVERLAY", nullptr);
        SetEnvironmentVariableW(L"DCSVR_DIAG_HOTKEY", L"123:6");
        {
            xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr);
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "counter missing");
            check(chains.size() == 1 && !overlay.diagnostic_visible(), "hidden panel created a swapchain");
        }
        // DCS Control: presses handed over without the keyboard. This test never owns the foreground window: each
        // one is taken, as DCS's own frame would, under its key's rule (dcsvr_keys::ForDcs): the panel's Alt+Shift+F12 works
        // from anywhere, a key without modifiers only with DCS in front.
        {
            namespace fk = dcsvr_flight_keys;
            wchar_t block_name[64]; fk::BlockName(GetCurrentProcessId(), block_name);
            const HANDLE keys = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(fk::Block), block_name);
            check(keys != nullptr, "flight keys mapping");
            auto* block = static_cast<fk::Block*>(MapViewOfFile(keys, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(fk::Block)));
            check(block != nullptr, "flight keys view");
            const auto press = [block](fk::Action action) {
                block->pressedAt[action] = static_cast<LONG>(GetTickCount());
                InterlockedIncrement(&block->presses[action]);
            };
            SetEnvironmentVariableW(L"DCSVR_FG_HOTKEY", L"128:0");
            int cycled = 0;
            const auto make = [&] { return std::make_unique<xrfg::OpenXrFpsOverlay>(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr); };
            auto overlay = make();
            check(block->listening[fk::kPanel] == 1 && block->listening[fk::kFrameGen] == 0, "the panel listens, frame generation only with a handler");
            overlay->set_fg_mode_key_handler([&cycled] { ++cycled; return xrfg::FgMode::automatic; });
            check(block->listening[fk::kFrameGen] == 1, "frame generation does not listen");
            press(fk::kPanel); press(fk::kFrameGen);
            overlay->application_frame(&info);
            check(block->taken[fk::kPanel] == block->presses[fk::kPanel] && block->taken[fk::kFrameGen] == block->presses[fk::kFrameGen], "a press was not taken by the next frame");
            check(overlay->diagnostic_visible() && cycled == 0, "a press handed over does not follow its key's foreground rule");
            const auto stands = [block](fk::Action action) { return static_cast<std::uint32_t>(block->state[action]); };
            check(stands(fk::kPanel) == 0x10202 && stands(fk::kFrameGen) == 0, "the panel says it is on, by one press; a press not meant for DCS switches nothing");
            xrfg::GenerationStatus generation; generation.known = generation.enabled = generation.adaptive = true;
            overlay->set_generation_status(generation);
            check(stands(fk::kFrameGen) == fk::kFgAuto + 1, "frame generation says its mode without a press");
            // A new session's overlay is made before the old one goes.
            overlay = make();
            check(block->listening[fk::kPanel] == 1 && block->listening[fk::kFrameGen] == 0, "after a new session");
            press(fk::kPanel); overlay->application_frame(&info);
            check(block->taken[fk::kPanel] == block->presses[fk::kPanel], "the new session does not take presses");
            overlay.reset();
            check(block->listening[fk::kPanel] == 0, "still listening without an overlay");
            check((stands(fk::kPanel) & 0xFF) == 0 && stands(fk::kPanel) >> 16 == 2, "a state is left behind without an overlay");
            SetEnvironmentVariableW(L"DCSVR_FG_HOTKEY", nullptr);
            UnmapViewOfFile(block); CloseHandle(keys);
        }
        chains.clear();
        destroyed = 0;

        // Cheeky's status block, published the way the runtime does.
        const auto name = L"Local\\DcsVrControlStatus-" + std::to_wstring(GetCurrentProcessId());
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        check(mapping != nullptr, "status mapping");
        view = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(xrfg::DcsVrStatusV1));
        check(view != nullptr, "status view");
        auto& status = *static_cast<xrfg::DcsVrStatusV1*>(view);
        status.magic = xrfg::kDcsVrStatusMagic; status.version = xrfg::kDcsVrStatusVersion;
        status.structure_size = sizeof(status); status.sequence = 2;
        status.flags = xrfg::dcsvr_nr_enabled | xrfg::dcsvr_quad_focus | xrfg::dcsvr_graphics_ready;
        status.nr_evaluations_per_second = 90; status.focus_views_mapped = 2; status.nr_gpu_ms = 1.5f;
        status.publish_tick_ms = GetTickCount64();

        SetEnvironmentVariableW(L"DCSVR_DIAG_OVERLAY", L"1");
        {
            xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr);
            check(overlay.diagnostic_visible(), "DCSVR_DIAG_OVERLAY=1 did not start visible");
            overlay.set_generation_status({true, true, true, false, false, 2});
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, true) == XR_SUCCESS && observed_count == 3, "counter + panel not submitted");
            const auto* panel = panel_chain();
            check(chains.size() == 2 && panel && panel->height == xrfg::kDiagnosticPanelHeight, "panel swapchain");
            check(observed_quads.size() == 2 && observed_quads[1]->size.width > observed_quads[0]->size.width,
                "panel must follow the counter");
            check(observed_quads[1]->pose.position.y < observed_quads[0]->pose.position.y, "panel not below the counter");
            // Green "DLSS 5: ON (2 focus views, 1.5 ms)" and the translucent background reached the GPU image.
            check(pixel_count(*panel, 0xff70eb40u) > 200, "panel DLSS line missing on GPU");
            check(pixel_count(*panel, 0x99000000u) > static_cast<std::size_t>(panel->width) * panel->height / 2,
                "panel background missing on GPU");

            // NR off in Cheeky and framegen off here: no green line remains.
            overlay.set_generation_status({true, false, true, false, false, 2});
            status.sequence = 3; status.flags &= ~xrfg::dcsvr_nr_enabled; status.publish_tick_ms = GetTickCount64(); status.sequence = 4;
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 3, "panel lost on refresh");
            check(pixel_count(*panel, 0xff70eb40u) == 0 && pixel_count(*panel, 0xffa5a5a5u) > 100,
                "DLSS 5 OFF not redrawn");

            // One free layer: the counter keeps its place, the panel waits for room.
            info.layerCount = max_layers - 1;
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == max_layers &&
                observed_quads.size() == 1 && observed_quads[0]->subImage.imageRect.extent.width !=
                    static_cast<int>(xrfg::kDiagnosticPanelWidth), "layer budget");
            info.layerCount = max_layers;
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == max_layers, "full frame changed");
            info.layerCount = 1;

            // Counter off: the panel stays.
            write_position(ini, "off");
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2 &&
                observed_quads.size() == 1 && observed_quads[0]->subImage.imageRect.extent.width ==
                    static_cast<int>(xrfg::kDiagnosticPanelWidth), "panel without counter");
            check(!overlay.marker_placement(), "counter marker while counter is off");

            // Manual stop removes everything at once.
            overlay.suspend();
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 1, "suspend kept the panel");
        }
        check(destroyed == 2, "panel swapchain leaked");
        test_teardown_with_a_stopped_queue(info, ini);
        test_drawn_while_presenting(info, ini);
        UnmapViewOfFile(view); CloseHandle(mapping);
        std::filesystem::remove(ini);
        std::cout << "Diagnostic panel " << (d3d11 ? "D3D11" : "D3D12")
                  << " lazy swapchain, status block, layer budget, GPU text and lifetime passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        if (view) UnmapViewOfFile(view);
        if (mapping) CloseHandle(mapping);
        std::error_code ignored; std::filesystem::remove(ini, ignored);
        return 1;
    }
}
