// The D3D11 bridge's three paths against real devices on one adapter: the
// direct one, the depth one (shared if the driver allows, copied if not) and
// the multisampled one (resolved). No runtime, no layer: a "runtime image" is
// a D3D12 texture in the state the runtime would hold it in, and the check
// is what that texture holds after a release.

#include "xrfg/d3d11_bridge.hpp"
#include "xrfg/frame_gpu_timer.hpp"
#include "xrfg/latency_control.hpp" // DCS Control (0148)

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <thread>
#include <cstring>
#include <iostream>
#include <vector>

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

int g_failures = 0;

void expect(bool condition, const char* description) {
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

struct Devices {
    ComPtr<ID3D11Device> d3d11;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D12Device> d3d12;
    ComPtr<ID3D12CommandQueue> queue;
};

[[nodiscard]] bool create_devices(Devices* devices) {
    D3D_FEATURE_LEVEL level{};
    if (FAILED(D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            devices->d3d11.GetAddressOf(), &level,
            devices->context.GetAddressOf()))) {
        return false;
    }
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(devices->d3d11.As(&dxgi_device)) ||
        FAILED(dxgi_device->GetAdapter(adapter.GetAddressOf())) ||
        FAILED(D3D12CreateDevice(
            adapter.Get(), D3D_FEATURE_LEVEL_11_0,
            IID_PPV_ARGS(devices->d3d12.GetAddressOf())))) {
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC queue_description{};
    queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    return SUCCEEDED(devices->d3d12->CreateCommandQueue(
        &queue_description, IID_PPV_ARGS(devices->queue.GetAddressOf())));
}

// A runtime image: what XR_KHR_D3D12_enable hands out, resting in
// RENDER_TARGET or DEPTH_WRITE.
[[nodiscard]] ComPtr<ID3D12Resource> create_runtime_image(
    ID3D12Device* device, DXGI_FORMAT format, bool depth, UINT array_size,
    UINT mip_levels = 1) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = 8;
    description.Height = 8;
    description.DepthOrArraySize = static_cast<UINT16>(array_size);
    description.MipLevels = static_cast<UINT16>(mip_levels);
    description.Format = format;
    description.SampleDesc.Count = 1;
    description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    description.Flags = depth
        ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
        : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> image;
    if (FAILED(device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &description,
            depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE
                  : D3D12_RESOURCE_STATE_RENDER_TARGET,
            nullptr, IID_PPV_ARGS(image.GetAddressOf())))) {
        return nullptr;
    }
    return image;
}

// Mip 0, slice 0 of a runtime image, read back through the queue.
[[nodiscard]] bool read_back(
    const Devices& devices, ID3D12Resource* image, bool depth,
    std::vector<std::uint8_t>* bytes, UINT* row_pitch) {
    const D3D12_RESOURCE_DESC description = image->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total = 0;
    devices.d3d12->GetCopyableFootprints(
        &description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(devices.d3d12->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, IID_PPV_ARGS(readback.GetAddressOf()))) ||
        FAILED(devices.d3d12->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
        FAILED(devices.d3d12->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(list.GetAddressOf()))) ||
        FAILED(devices.d3d12->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) {
        return false;
    }
    const D3D12_RESOURCE_STATES resting = depth
        ? D3D12_RESOURCE_STATE_DEPTH_WRITE
        : D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = image;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = resting;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = image;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = resting;
    list->ResourceBarrier(1, &barrier);
    if (FAILED(list->Close())) {
        return false;
    }
    ID3D12CommandList* const lists[] = {list.Get()};
    devices.queue->ExecuteCommandLists(1, lists);
    if (FAILED(devices.queue->Signal(fence.Get(), 1))) {
        return false;
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return false;
    }
    bool completed = false;
    if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
        completed = WaitForSingleObject(event, 60000) == WAIT_OBJECT_0;
    }
    CloseHandle(event);
    if (!completed) {
        return false;
    }
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
    if (FAILED(readback->Map(0, &range, &mapped))) {
        return false;
    }
    bytes->assign(
        static_cast<const std::uint8_t*>(mapped),
        static_cast<const std::uint8_t*>(mapped) + total);
    const D3D12_RANGE none{0, 0};
    readback->Unmap(0, &none);
    *row_pitch = footprint.Footprint.RowPitch;
    return true;
}

void test_direct(const Devices& devices) {
    std::array<ComPtr<ID3D12Resource>, 2> runtime;
    for (auto& image : runtime) {
        image = create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 2);
    }
    expect(runtime[0] && runtime[1], "direct: runtime images created");
    const ID3D12Resource* const raw[] = {runtime[0].Get(), runtime[1].Get()};
    std::vector<ID3D12Resource*> images{const_cast<ID3D12Resource*>(raw[0]), const_cast<ID3D12Resource*>(raw[1])};

    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    requested.requested_sample_count = 1;
    std::uint32_t stage = 0;
    const HRESULT init = bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), "direct: bridge initialised");
    if (FAILED(init)) {
        std::cerr << "  stage " << stage << " hr 0x" << std::hex << init << std::dec << '\n';
        return;
    }
    expect(bridge.path() == xrfg::D3D11BridgePath::direct, "direct: path is direct");
    expect(bridge.d3d11_images().size() == 2, "direct: two application textures");

    // The application paints image 1 and releases it.
    std::vector<std::uint8_t> pixels(8 * 8 * 4, 0);
    for (std::size_t index = 0; index < pixels.size(); index += 4) {
        pixels[index] = 200;
        pixels[index + 3] = 255;
    }
    expect(SUCCEEDED(bridge.before_write(1)), "direct: before_write");
    devices.context->UpdateSubresource(
        bridge.d3d11_images()[1], 0, nullptr, pixels.data(), 8 * 4, 0);
    expect(SUCCEEDED(bridge.release(1)), "direct: release");
    expect(SUCCEEDED(bridge.mark_read(1)), "direct: mark_read");
    expect(SUCCEEDED(bridge.wait_for_idle()), "direct: idle");
    std::vector<std::uint8_t> bytes;
    UINT pitch = 0;
    expect(read_back(devices, runtime[1].Get(), false, &bytes, &pitch), "direct: readback");
    expect(!bytes.empty() && bytes[0] == 200 && bytes[3] == 255,
        "direct: the runtime image holds what the application painted");
    // Image 0 was never released and stays untouched.
    expect(read_back(devices, runtime[0].Get(), false, &bytes, &pitch), "direct: readback 0");
    expect(!bytes.empty() && bytes[0] == 0, "direct: an unreleased image is untouched");
}

// Cyberpunk 2077 asks for four mip levels on its colour swapchains, and
// D3D11 refused to open the first build's shared texture for it.
void test_mipmapped(const Devices& devices) {
    ComPtr<ID3D12Resource> runtime = create_runtime_image(
        devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_TYPELESS, false, 2, 4);
    expect(runtime != nullptr, "mips: runtime image created");
    if (!runtime) return;
    std::vector<ID3D12Resource*> images{runtime.Get()};
    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    requested.requested_sample_count = 1;
    std::uint32_t stage = 0;
    const HRESULT init = bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), "mips: bridge initialised");
    if (FAILED(init)) {
        std::cerr << "  stage " << stage << " hr 0x" << std::hex << init << std::dec << '\n';
        return;
    }
    std::cout << "mip path: " << static_cast<unsigned>(bridge.path()) << '\n';
    ID3D11Texture2D* const texture = bridge.d3d11_images()[0];
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    expect(description.MipLevels == 4, "mips: the application's texture has four mips");
    std::vector<std::uint8_t> pixels(8 * 8 * 4, 0);
    for (std::size_t index = 0; index < pixels.size(); index += 4) {
        pixels[index] = 90;
        pixels[index + 3] = 255;
    }
    expect(SUCCEEDED(bridge.before_write(0)), "mips: before_write");
    devices.context->UpdateSubresource(texture, 0, nullptr, pixels.data(), 8 * 4, 0);
    expect(SUCCEEDED(bridge.release(0)), "mips: release");
    expect(SUCCEEDED(bridge.mark_read(0)), "mips: mark_read");
    expect(SUCCEEDED(bridge.wait_for_idle()), "mips: idle");
    std::vector<std::uint8_t> bytes;
    UINT pitch = 0;
    expect(read_back(devices, runtime.Get(), false, &bytes, &pitch), "mips: readback");
    expect(!bytes.empty() && bytes[0] == 90, "mips: the runtime image holds mip 0");
}

void test_depth(const Devices& devices) {
    ComPtr<ID3D12Resource> runtime =
        create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_D32_FLOAT, true, 1);
    expect(runtime != nullptr, "depth: runtime image created");
    if (!runtime) return;
    std::vector<ID3D12Resource*> images{runtime.Get()};

    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_D32_FLOAT;
    requested.requested_sample_count = 1;
    requested.depth_stencil = true;
    std::uint32_t stage = 0;
    const HRESULT init = bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), "depth: bridge initialised on one of its two paths");
    if (FAILED(init)) {
        std::cerr << "  stage " << stage << " hr 0x" << std::hex << init << std::dec << '\n';
        return;
    }
    std::cout << "depth path: "
              << (bridge.path() == xrfg::D3D11BridgePath::direct ? "shared" : "copied")
              << '\n';

    // The application clears its depth view to 0.25 and releases.
    ID3D11Texture2D* const texture = bridge.d3d11_images()[0];
    D3D11_DEPTH_STENCIL_VIEW_DESC view_description{};
    view_description.Format = DXGI_FORMAT_D32_FLOAT;
    view_description.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11DepthStencilView> view;
    expect(SUCCEEDED(devices.d3d11->CreateDepthStencilView(
        texture, &view_description, view.GetAddressOf())),
        "depth: the application can create its depth view on the texture");
    if (!view) return;
    expect(SUCCEEDED(bridge.before_write(0)), "depth: before_write");
    devices.context->ClearDepthStencilView(view.Get(), D3D11_CLEAR_DEPTH, 0.25F, 0);
    expect(SUCCEEDED(bridge.release(0)), "depth: release");
    expect(SUCCEEDED(bridge.mark_read(0)), "depth: mark_read");
    expect(SUCCEEDED(bridge.wait_for_idle()), "depth: idle");
    std::vector<std::uint8_t> bytes;
    UINT pitch = 0;
    expect(read_back(devices, runtime.Get(), true, &bytes, &pitch), "depth: readback");
    float value = 0.0F;
    if (bytes.size() >= sizeof(float)) {
        std::memcpy(&value, bytes.data(), sizeof(float));
    }
    expect(value > 0.24F && value < 0.26F,
        "depth: the runtime's depth image holds the cleared value");
}

// The packed depth-stencil family D3D11 will not open shared in any form:
// the bridge keeps the depth on the application's side and the runtime's
// image is left alone (depth_private). Should a driver ever share it, the
// copy path is just as acceptable; the test only requires that the creation
// succeeds and the application can render depth into what it is given.
void test_packed_depth(const Devices& devices) {
    ComPtr<ID3D12Resource> runtime = create_runtime_image(
        devices.d3d12.Get(), DXGI_FORMAT_D24_UNORM_S8_UINT, true, 2);
    expect(runtime != nullptr, "packed depth: runtime image created");
    if (!runtime) return;
    std::vector<ID3D12Resource*> images{runtime.Get()};

    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    requested.requested_sample_count = 1;
    requested.depth_stencil = true;
    std::uint32_t stage = 0;
    const HRESULT init = bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), "packed depth: the creation never fails");
    if (FAILED(init)) {
        std::cerr << "  stage " << stage << " hr 0x" << std::hex << init << std::dec << '\n';
        return;
    }
    std::cout << "packed depth path: " << static_cast<unsigned>(bridge.path()) << '\n';
    expect(bridge.d3d11_images().size() == 1, "packed depth: one application texture");
    if (bridge.d3d11_images().empty()) return;

    ID3D11Texture2D* const texture = bridge.d3d11_images()[0];
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    expect(description.ArraySize == 2, "packed depth: the application's texture keeps the array size");
    D3D11_DEPTH_STENCIL_VIEW_DESC view_description{};
    view_description.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    view_description.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    view_description.Texture2DArray.ArraySize = 2;
    ComPtr<ID3D11DepthStencilView> view;
    expect(SUCCEEDED(devices.d3d11->CreateDepthStencilView(
        texture, &view_description, view.GetAddressOf())),
        "packed depth: the application can create its depth-stencil view");
    if (!view) return;
    expect(SUCCEEDED(bridge.before_write(0)), "packed depth: before_write");
    devices.context->ClearDepthStencilView(
        view.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5F, 1);
    expect(SUCCEEDED(bridge.release(0)), "packed depth: release");
    expect(SUCCEEDED(bridge.mark_read(0)), "packed depth: mark_read");
    expect(SUCCEEDED(bridge.wait_for_idle()), "packed depth: idle");
}

void test_resolve(const Devices& devices) {
    ComPtr<ID3D12Resource> runtime =
        create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 2);
    expect(runtime != nullptr, "resolve: runtime image created");
    if (!runtime) return;
    std::vector<ID3D12Resource*> images{runtime.Get()};

    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    requested.requested_sample_count = 4;
    std::uint32_t stage = 0;
    const HRESULT init = bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), "resolve: bridge initialised");
    if (FAILED(init)) {
        std::cerr << "  stage " << stage << " hr 0x" << std::hex << init << std::dec << '\n';
        return;
    }
    expect(bridge.path() == xrfg::D3D11BridgePath::resolve, "resolve: path is resolve");
    ID3D11Texture2D* const texture = bridge.d3d11_images()[0];
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    expect(description.SampleDesc.Count == 4, "resolve: the application's texture is multisampled");

    // The application clears its render target to (0, 160, 0) and releases.
    D3D11_RENDER_TARGET_VIEW_DESC view_description{};
    view_description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    view_description.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
    view_description.Texture2DMSArray.FirstArraySlice = 0;
    view_description.Texture2DMSArray.ArraySize = 1;
    ComPtr<ID3D11RenderTargetView> view;
    expect(SUCCEEDED(devices.d3d11->CreateRenderTargetView(
        texture, &view_description, view.GetAddressOf())),
        "resolve: the application can create its render target view");
    if (!view) return;
    const float colour[4] = {0.0F, 160.0F / 255.0F, 0.0F, 1.0F};
    expect(SUCCEEDED(bridge.before_write(0)), "resolve: before_write");
    devices.context->ClearRenderTargetView(view.Get(), colour);
    expect(SUCCEEDED(bridge.release(0)), "resolve: release");
    expect(SUCCEEDED(bridge.mark_read(0)), "resolve: mark_read");
    expect(SUCCEEDED(bridge.wait_for_idle()), "resolve: idle");
    std::vector<std::uint8_t> bytes;
    UINT pitch = 0;
    expect(read_back(devices, runtime.Get(), false, &bytes, &pitch), "resolve: readback");
    expect(bytes.size() >= 4 && bytes[0] == 0 && bytes[1] >= 158 && bytes[1] <= 162 && bytes[3] == 255,
        "resolve: the runtime's single-sample image holds the resolved colour");
}

// Copies into the runtime's images for a swapchain no frame names: DCS
// through Quad Views releases four quad-view swapchains every frame that
// only the layer above reads. The bridge stops copying them after
// kUnsubmittedFramesBeforeSkip frames, and a frame that names one again gets
// the image released last copied before it goes down, after which the
// swapchain copies for good.
struct UnsubmittedFixture {
    std::array<ComPtr<ID3D12Resource>, 3> runtime;
    xrfg::D3D11BridgeSwapchain bridge;
};

[[nodiscard]] bool create_unsubmitted_fixture(
    const Devices& devices, UnsubmittedFixture* fixture, const char* name) {
    std::vector<ID3D12Resource*> images;
    for (auto& image : fixture->runtime) {
        image = create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 1);
        if (!image) {
            expect(false, name);
            return false;
        }
        images.push_back(image.Get());
    }
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    requested.requested_sample_count = 1;
    std::uint32_t stage = 0;
    const HRESULT init = fixture->bridge.initialize(
        devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
        devices.queue.Get(), images, requested, &stage);
    expect(SUCCEEDED(init), name);
    return SUCCEEDED(init);
}

// Paints image `index` with `red` and releases it, as an application frame.
// `release_result` receives what the release returned (S_FALSE: skipped).
[[nodiscard]] bool render_and_release(
    const Devices& devices, xrfg::D3D11BridgeSwapchain& bridge,
    std::uint32_t index, std::uint8_t red, HRESULT* release_result = nullptr) {
    std::vector<std::uint8_t> pixels(8 * 8 * 4, 0);
    for (std::size_t offset = 0; offset < pixels.size(); offset += 4) {
        pixels[offset] = red;
        pixels[offset + 3] = 255;
    }
    if (FAILED(bridge.before_write(index))) return false;
    devices.context->UpdateSubresource(
        bridge.d3d11_images()[index], 0, nullptr, pixels.data(), 8 * 4, 0);
    const HRESULT released = bridge.release(index);
    if (release_result != nullptr) *release_result = released;
    return SUCCEEDED(released) && SUCCEEDED(bridge.mark_read(index));
}

[[nodiscard]] int runtime_red(const Devices& devices, ID3D12Resource* image) {
    std::vector<std::uint8_t> bytes;
    UINT pitch = 0;
    if (!read_back(devices, image, false, &bytes, &pitch) || bytes.empty()) {
        return -1;
    }
    return bytes[0];
}

void test_unsubmitted_skip(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "unsubmitted: bridge initialised")) {
        return;
    }
    xrfg::D3D11BridgeSwapchain& bridge = fixture.bridge;
    constexpr std::uint32_t threshold = xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip;
    // Frames that release nothing never count towards skipping.
    for (std::uint32_t frame = 0; frame < threshold * 2; ++frame) {
        expect(SUCCEEDED(bridge.frame_ended(false)), "unsubmitted: idle frame_ended");
    }
    expect(bridge.copies_on_release(), "unsubmitted: frames without releases do not count");

    std::uint32_t frame = 0;
    std::uint32_t index = 0;
    std::uint8_t red = 0;
    // Up to the threshold every release still copies.
    bool copied_every_frame = true;
    for (; frame < threshold; ++frame) {
        index = frame % 3;
        red = static_cast<std::uint8_t>(10 + frame);
        expect(bridge.copies_on_release(), "unsubmitted: copies before the threshold");
        HRESULT released = E_FAIL;
        expect(render_and_release(devices, bridge, index, red, &released), "unsubmitted: release");
        expect(released == S_OK, "unsubmitted: a copying release returns S_OK");
        expect(SUCCEEDED(bridge.wait_for_idle()), "unsubmitted: idle");
        copied_every_frame = copied_every_frame &&
            runtime_red(devices, fixture.runtime[index].Get()) == red;
        expect(SUCCEEDED(bridge.frame_ended(false)), "unsubmitted: frame_ended");
    }
    expect(copied_every_frame, "unsubmitted: every release before the threshold reached the runtime");
    expect(!bridge.copies_on_release(), "unsubmitted: copies stop at the threshold");

    // Skipping: the runtime's image keeps its old content.
    for (std::uint32_t skipped = 0; skipped < 4; ++skipped, ++frame) {
        index = frame % 3;
        red = static_cast<std::uint8_t>(10 + frame);
        // S_FALSE tells the layer to queue no read of the shared texture
        // (no history capture) after it.
        HRESULT released = E_FAIL;
        expect(render_and_release(devices, bridge, index, red, &released),
            "unsubmitted: skipped release");
        expect(released == S_FALSE, "unsubmitted: a skipped release returns S_FALSE");
        expect(SUCCEEDED(bridge.frame_ended(false)), "unsubmitted: skipped frame_ended");
    }
    expect(SUCCEEDED(bridge.wait_for_idle()), "unsubmitted: idle after skipping");
    expect(runtime_red(devices, fixture.runtime[index].Get()) != red,
        "unsubmitted: a skipped release leaves the runtime's image alone");

    // Named again: the last released image is caught up before the frame
    // goes down, and from then on every release copies.
    expect(bridge.frame_ended(true) == S_FALSE, "unsubmitted: catch-up copy queued");
    expect(SUCCEEDED(bridge.wait_for_idle()), "unsubmitted: idle after catch-up");
    expect(runtime_red(devices, fixture.runtime[index].Get()) == red,
        "unsubmitted: the catch-up copy holds the last released image");
    expect(bridge.copies_on_release(), "unsubmitted: copies resume once named");
    copied_every_frame = true;
    for (std::uint32_t pinned = 0; pinned < threshold * 2; ++pinned, ++frame) {
        index = frame % 3;
        red = static_cast<std::uint8_t>(10 + frame);
        HRESULT released = E_FAIL;
        expect(render_and_release(devices, bridge, index, red, &released), "unsubmitted: pinned release");
        expect(released == S_OK, "unsubmitted: a pinned release copies");
        expect(SUCCEEDED(bridge.wait_for_idle()), "unsubmitted: pinned idle");
        copied_every_frame = copied_every_frame &&
            runtime_red(devices, fixture.runtime[index].Get()) == red;
        expect(bridge.frame_ended(false) == S_OK, "unsubmitted: pinned frame_ended");
    }
    expect(copied_every_frame && bridge.copies_on_release(),
        "unsubmitted: a swapchain named after skipping copies for good");
}

void test_submitted_never_skips(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "submitted: bridge initialised")) {
        return;
    }
    xrfg::D3D11BridgeSwapchain& bridge = fixture.bridge;
    bool copied_every_frame = true;
    for (std::uint32_t frame = 0;
         frame < xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip * 3; ++frame) {
        const std::uint32_t index = frame % 3;
        const auto red = static_cast<std::uint8_t>(20 + frame);
        HRESULT released = E_FAIL;
        expect(render_and_release(devices, bridge, index, red, &released), "submitted: release");
        expect(released == S_OK, "submitted: every release copies");
        expect(SUCCEEDED(bridge.wait_for_idle()), "submitted: idle");
        copied_every_frame = copied_every_frame &&
            runtime_red(devices, fixture.runtime[index].Get()) == red;
        // Named every other frame, as a swapchain a slower layer submits:
        // the run of unnamed frames never reaches the threshold.
        expect(bridge.frame_ended(frame % 2 == 0) == S_OK, "submitted: frame_ended");
    }
    expect(copied_every_frame && bridge.copies_on_release(),
        "submitted: a swapchain frames keep naming copies every release");
}

// DCS VR Control (0006): while generation rewrites the frames that name a
// swapchain onto the layer's private swapchains, releases hand the shared
// texture over (the history capture reads it) but do not copy into the
// runtime's image; a submission that names the swapchain directly catches the
// last release up first.
void test_deferred_copies(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "deferred: bridge initialised")) {
        return;
    }
    xrfg::D3D11BridgeSwapchain& bridge = fixture.bridge;
    expect(!bridge.defers_copies(), "deferred: off by default");
    HRESULT released = E_FAIL;
    expect(render_and_release(devices, bridge, 0, 50, &released) && released == S_OK,
        "deferred: an ordinary release copies");
    expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle");
    expect(runtime_red(devices, fixture.runtime[0].Get()) == 50, "deferred: copied at release");
    expect(bridge.catch_up() == S_OK, "deferred: nothing to catch up after a copy");

    bridge.set_defer_copies(true);
    expect(bridge.defers_copies(), "deferred: on");
    std::uint32_t index = 0;
    std::uint8_t red = 0;
    bool untouched = true;
    for (std::uint32_t frame = 1; frame <= 4; ++frame) {
        index = frame % 3;
        red = static_cast<std::uint8_t>(50 + frame);
        expect(render_and_release(devices, bridge, index, red, &released),
            "deferred: release");
        // S_OK, not S_FALSE: the shared texture was handed over, so the layer
        // may read it (the history capture) after the release.
        expect(released == S_OK, "deferred: a deferred release returns S_OK");
        expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle");
        untouched = untouched && runtime_red(devices, fixture.runtime[index].Get()) != red;
    }
    expect(untouched, "deferred: the runtime's image is left alone");
    expect(bridge.copies_on_release(), "deferred: not the unsubmitted skip");

    // Named directly: the last release, and only it, is copied now.
    const std::uint32_t older = 3 % 3;
    expect(bridge.catch_up() == S_FALSE, "deferred: catch-up copy queued");
    expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle after catch-up");
    expect(runtime_red(devices, fixture.runtime[index].Get()) == red,
        "deferred: the catch-up holds the last released image");
    expect(runtime_red(devices, fixture.runtime[older].Get()) != 53,
        "deferred: older releases are not copied");
    expect(bridge.catch_up() == S_OK, "deferred: caught up once");

    // The next frame is the application's own again: a release with deferral
    // off copies, and whatever a deferred release left behind is dropped.
    index = 2;
    expect(render_and_release(devices, bridge, index, 77, &released) && released == S_OK,
        "deferred: deferred release before the switch");
    bridge.set_defer_copies(false);
    index = 0;
    expect(render_and_release(devices, bridge, index, 78, &released) && released == S_OK,
        "deferred: copying release after the switch");
    expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle after the switch");
    expect(runtime_red(devices, fixture.runtime[0].Get()) == 78, "deferred: copies again");
    expect(bridge.catch_up() == S_OK, "deferred: a newer copy supersedes what was left");

    // Deferral and the unsubmitted skip: the skip takes precedence, and its
    // catch-up (frame_ended) still delivers the last release.
    bridge.set_defer_copies(true);
    std::uint32_t frame = 10;
    for (std::uint32_t step = 0;
         step < xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip + 2;
         ++step, ++frame) {
        index = frame % 3;
        red = static_cast<std::uint8_t>(100 + step);
        expect(render_and_release(devices, bridge, index, red, &released),
            "deferred: unsubmitted release");
        expect(SUCCEEDED(bridge.frame_ended(false)), "deferred: unsubmitted frame_ended");
    }
    expect(!bridge.copies_on_release() && released == S_FALSE,
        "deferred: the unsubmitted skip takes over");
    // What the skip left behind is frame_ended's to copy, when a frame names
    // the swapchain again - not a deferral catch-up's on every pass-through.
    expect(bridge.catch_up() == S_OK, "deferred: catch_up leaves the skip's image alone");
    expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle while skipping");
    expect(runtime_red(devices, fixture.runtime[index].Get()) != red,
        "deferred: still skipped");
    expect(bridge.frame_ended(true) == S_FALSE, "deferred: named again, caught up");
    expect(SUCCEEDED(bridge.wait_for_idle()), "deferred: idle after the skip");
    expect(runtime_red(devices, fixture.runtime[index].Get()) == red,
        "deferred: the skip's catch-up holds the last release");
    expect(bridge.catch_up() == S_OK, "deferred: nothing left after the skip's catch-up");
}

// DCS Control (0042): a copy into the runtime's image that fails after its
// hand-over is kept for the next catch-up (or frame_ended), not dropped.
void test_failed_copy_retried(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "retry: bridge initialised")) {
        return;
    }
    xrfg::D3D11BridgeSwapchain& bridge = fixture.bridge;
    const auto paint = [&](std::uint32_t index, std::uint8_t red) {
        std::vector<std::uint8_t> pixels(8 * 8 * 4, 0);
        for (std::size_t offset = 0; offset < pixels.size(); offset += 4) {
            pixels[offset] = red;
            pixels[offset + 3] = 255;
        }
        expect(SUCCEEDED(bridge.before_write(index)), "retry: before_write");
        devices.context->UpdateSubresource(
            bridge.d3d11_images()[index], 0, nullptr, pixels.data(), 8 * 4, 0);
    };
    // A copying release whose copy fails: kept, and the catch-up copies it.
    paint(1, 61);
    bridge.test_fail_next_copies(1);
    expect(FAILED(bridge.release(1)), "retry: the release reports the failed copy");
    expect(SUCCEEDED(bridge.wait_for_idle()), "retry: idle");
    expect(runtime_red(devices, fixture.runtime[1].Get()) != 61, "retry: nothing copied yet");
    // The catch-up fails too: still kept.
    bridge.test_fail_next_copies(1);
    expect(FAILED(bridge.catch_up()), "retry: a failed catch-up reports it");
    expect(bridge.catch_up() == S_FALSE, "retry: the failed copy is retried");
    expect(SUCCEEDED(bridge.wait_for_idle()), "retry: idle after the retry");
    expect(runtime_red(devices, fixture.runtime[1].Get()) == 61, "retry: the retry holds the release");
    expect(bridge.catch_up() == S_OK, "retry: caught up once");
    // The unsubmitted skip's catch-up (frame_ended) failing: kept as well.
    std::uint32_t index = 0;
    std::uint8_t red = 0;
    HRESULT released = E_FAIL;
    for (std::uint32_t step = 0;
         step < xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip + 2; ++step) {
        index = step % 3;
        red = static_cast<std::uint8_t>(120 + step);
        expect(render_and_release(devices, bridge, index, red, &released), "retry: unsubmitted release");
        expect(SUCCEEDED(bridge.frame_ended(false)), "retry: unsubmitted frame_ended");
    }
    expect(!bridge.copies_on_release() && released == S_FALSE, "retry: skipping");
    bridge.test_fail_next_copies(1);
    expect(FAILED(bridge.frame_ended(true)), "retry: the skip's catch-up fails");
    expect(bridge.catch_up() == S_FALSE, "retry: the skip's image is retried");
    expect(SUCCEEDED(bridge.wait_for_idle()), "retry: idle after the skip's retry");
    expect(runtime_red(devices, fixture.runtime[index].Get()) == red,
        "retry: the retry holds the skip's last release");
}

// DCS VR Control (0008): virtual mode, the layer's lazy runtime swapchains.
// The runtime's images go; one extra shared texture is made; a release hands
// the shared texture over and copies nothing (nothing at all before a frame
// names the swapchain); copy_pending_to puts the last release, and only it,
// into whatever runtime image the layer hands over.
void test_virtual(const Devices& devices) {
    UnsubmittedFixture fixture;
    if (!create_unsubmitted_fixture(devices, &fixture, "virtual: bridge initialised")) {
        return;
    }
    xrfg::D3D11BridgeSwapchain& bridge = fixture.bridge;
    expect(!bridge.is_virtual() && bridge.image_count() == 3, "virtual: three images before");
    expect(SUCCEEDED(bridge.make_virtual(1)), "virtual: made virtual");
    expect(bridge.is_virtual() && bridge.image_count() == 4 &&
               bridge.d3d11_images().size() == 4 && bridge.shared_images().size() == 4,
        "virtual: one extra image");
    expect(FAILED(bridge.make_virtual(1)), "virtual: once only");
    expect(bridge.d3d11_images()[3] != nullptr && bridge.shared_images()[3] != nullptr,
        "virtual: the extra image is real");

    // Not named yet: the release is skipped (no hand-over, no capture).
    HRESULT released = E_FAIL;
    expect(!bridge.copies_on_release(), "virtual: starts out skipping");
    expect(render_and_release(devices, bridge, 3, 31, &released) && released == S_FALSE,
        "virtual: a release before any frame names it is skipped");
    expect(bridge.has_pending_copy(), "virtual: but remembered");
    // Named: nothing is copied by frame_ended, the release stays pending,
    // and the swapchain is not pinned - it may skip again.
    expect(bridge.frame_ended(true) == S_OK, "virtual: frame_ended copies nothing");
    expect(bridge.copies_on_release() && bridge.has_pending_copy(),
        "virtual: hands over from now on, the release still pending");
    // The layer hands a runtime image over: the skipped release is handed
    // over and copied.
    expect(bridge.copy_pending_to(fixture.runtime[1].Get()) == S_FALSE,
        "virtual: the pending release copied");
    expect(SUCCEEDED(bridge.wait_for_idle()), "virtual: idle");
    expect(runtime_red(devices, fixture.runtime[1].Get()) == 31,
        "virtual: the runtime image holds the extra image's content");
    expect(!bridge.has_pending_copy() &&
               bridge.copy_pending_to(fixture.runtime[2].Get()) == S_OK,
        "virtual: nothing pending after the copy");
    expect(bridge.copies_complete(), "virtual: the copy completed");
    // DCS Control (0045): the image copied last goes into another runtime
    // image again (one the layer could not release after that copy), until
    // the application writes it again.
    expect(bridge.has_last_copy() &&
               bridge.copy_last_to(fixture.runtime[2].Get()) == S_FALSE,
        "virtual: the last copy made again");
    expect(SUCCEEDED(bridge.wait_for_idle()), "virtual: idle after the copy again");
    expect(runtime_red(devices, fixture.runtime[2].Get()) == 31,
        "virtual: the copy again holds the last release's content");
    expect(!bridge.has_pending_copy(), "virtual: a copy again leaves nothing pending");

    // Releases hand over (S_OK: the layer may capture) and copy nothing,
    // whatever the deferral is set to.
    bridge.set_defer_copies(false);
    expect(bridge.defers_copies(), "virtual: always defers");
    for (std::uint32_t frame = 0; frame < 4; ++frame) {
        expect(render_and_release(devices, bridge, frame, static_cast<std::uint8_t>(40 + frame),
                   &released) && released == S_OK,
            "virtual: a release hands over");
        expect(SUCCEEDED(bridge.frame_ended(true)), "virtual: named frame");
    }
    expect(bridge.catch_up() == S_OK, "virtual: catch_up is not the layer's way here");
    // DCS Control (0045): image 3, copied last, has been written since.
    expect(!bridge.has_last_copy() &&
               bridge.copy_last_to(fixture.runtime[2].Get()) == S_OK,
        "virtual: no copy again of an image written since");
    expect(SUCCEEDED(bridge.wait_for_idle()), "virtual: idle after releases");
    expect(runtime_red(devices, fixture.runtime[2].Get()) != 43,
        "virtual: no release reached a runtime image by itself");
    expect(bridge.copy_pending_to(fixture.runtime[2].Get()) == S_FALSE,
        "virtual: the last release copied on demand");
    expect(SUCCEEDED(bridge.wait_for_idle()), "virtual: idle after the copy");
    expect(runtime_red(devices, fixture.runtime[2].Get()) == 43,
        "virtual: only the last release, image 3");

    // Unnamed for the threshold: it skips again (it was never pinned).
    for (std::uint32_t step = 0;
         step < xrfg::D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip + 1; ++step) {
        expect(render_and_release(devices, bridge, step % 4,
                   static_cast<std::uint8_t>(60 + step), &released),
            "virtual: unnamed release");
        expect(SUCCEEDED(bridge.frame_ended(false)), "virtual: unnamed frame");
    }
    expect(!bridge.copies_on_release() && released == S_FALSE,
        "virtual: a virtual swapchain no frame names skips");
    expect(SUCCEEDED(bridge.wait_for_idle()), "virtual: idle at the end");
}

} // namespace

// DCS VR Control (0004): adaptive 2X/3X's GPU evidence. The bridge's copies
// are timed, and a frame bracketed on either API comes back from collect()
// without anyone waiting on the GPU, once and in order.
void test_gpu_timing(const Devices& devices) {
    {
        std::array<ComPtr<ID3D12Resource>, 2> runtime;
        for (auto& image : runtime) {
            image = create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 2);
        }
        std::vector<ID3D12Resource*> images{runtime[0].Get(), runtime[1].Get()};
        xrfg::D3D11BridgeSwapchain bridge;
        xrfg::D3D11BridgeSwapchainDescription requested{};
        requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        requested.requested_sample_count = 1;
        std::uint32_t stage = 0;
        expect(SUCCEEDED(bridge.initialize(
                   devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
                   devices.queue.Get(), images, requested, &stage)),
            "timing: bridge initialised");
        expect(bridge.consume_copy_gpu_nanoseconds() == 0, "timing: nothing copied, nothing timed");
        for (std::uint32_t index = 0; index < 6; ++index) {
            expect(SUCCEEDED(bridge.before_write(index % 2)), "timing: before_write");
            expect(SUCCEEDED(bridge.release(index % 2)), "timing: release");
            expect(SUCCEEDED(bridge.mark_read(index % 2)), "timing: mark_read");
        }
        expect(SUCCEEDED(bridge.wait_for_idle()), "timing: idle");
        const std::int64_t copies = bridge.consume_copy_gpu_nanoseconds();
        expect(copies >= 0 && copies < 1'000'000'000, "timing: copy time is a plausible total");
        expect(bridge.consume_copy_gpu_nanoseconds() == 0, "timing: consumed once");
    }
    const auto drain = [](xrfg::FrameGpuTimer& timer, std::size_t expected) {
        std::array<std::int64_t, 16> values{};
        std::size_t total = 0;
        bool sane = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (total < expected && std::chrono::steady_clock::now() < deadline) {
            const std::size_t got = timer.collect(values);
            for (std::size_t index = 0; index < got; ++index) {
                sane = sane && values[index] >= 0 && values[index] < 1'000'000'000;
            }
            total += got;
            if (total < expected) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        return sane && total == expected && timer.collect(values) == 0;
    };
    {
        xrfg::D3D11FrameGpuTimer timer;
        expect(SUCCEEDED(timer.initialize(devices.d3d11.Get(), devices.context.Get())),
            "timing: D3D11 timer initialised");
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC description{};
        description.Width = 256;
        description.Height = 256;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BindFlags = D3D11_BIND_RENDER_TARGET;
        expect(SUCCEEDED(devices.d3d11->CreateTexture2D(&description, nullptr, texture.GetAddressOf())),
            "timing: D3D11 work texture");
        ComPtr<ID3D11RenderTargetView> view;
        expect(SUCCEEDED(devices.d3d11->CreateRenderTargetView(texture.Get(), nullptr, view.GetAddressOf())),
            "timing: D3D11 work view");
        timer.close(); // nothing open: nothing recorded
        for (int frame = 0; frame < 3; ++frame) {
            timer.open();
            const float colour[4] = {0.1F * static_cast<float>(frame), 0, 0, 1};
            devices.context->ClearRenderTargetView(view.Get(), colour);
            timer.close();
        }
        expect(drain(timer, 3), "timing: three D3D11 brackets collected, once each");
        // DCS Control (0148): the bracket as the layer runs it now, the frame's
        // work, then its xrEndFrame (closes the open bracket, then opens the
        // next only while xrfg::latency::frame_gpu_bracket_wanted). With a
        // fresh sampler reading nothing is opened (no Flush); once the reading
        // is older than the lead, every frame is bracketed and timed again.
        using xrfg::latency::kMillisecond;
        using xrfg::latency::kSecond;
        xrfg::latency::GpuBusyReading reading{};
        reading.valid = true;
        reading.at = 10 * kSecond;
        reading.per_frame = 5 * kMillisecond;
        const auto frame = [&](xrfg::latency::Nanoseconds now) {
            const float colour[4] = {0.5F, 0, 0, 1};
            devices.context->ClearRenderTargetView(view.Get(), colour);
            timer.close();
            if (xrfg::latency::frame_gpu_bracket_wanted(true, reading, now)) {
                timer.open();
            }
        };
        for (int index = 0; index < 4; ++index) {
            frame(10 * kSecond + index * 33 * kMillisecond);
        }
        timer.close();
        expect(drain(timer, 0), "timing (0148): a fresh sampler reading, no bracket");
        for (int index = 0; index < 4; ++index) {
            frame(11 * kSecond + index * 33 * kMillisecond); // the reading is a second old
        }
        timer.close();
        expect(drain(timer, 4), "timing (0148): the sampler stale, the fallback brackets every frame again");
        reading.valid = false; // no reading at all: the bracket as before
        for (int index = 0; index < 2; ++index) {
            frame(12 * kSecond + index * 33 * kMillisecond);
        }
        timer.close();
        expect(drain(timer, 2), "timing (0148): no sampler reading, every frame bracketed");
    }
    {
        xrfg::D3D12QueueFrameGpuTimer timer;
        expect(SUCCEEDED(timer.initialize(devices.d3d12.Get(), devices.queue.Get())),
            "timing: D3D12 timer initialised");
        // More brackets than the ring holds: the overflow goes unmeasured
        // rather than overwriting what the GPU has not reported.
        for (int frame = 0; frame < 12; ++frame) {
            timer.open();
            timer.close();
        }
        expect(drain(timer, 8), "timing: a full ring of D3D12 brackets, the rest dropped");
        timer.open();
        timer.close();
        expect(drain(timer, 1), "timing: the ring is reusable once collected");
    }
}

// DCS Control (0278): one texture read on two other queues at once (the
// synthesis and a hand-over): the application's next write waits for both,
// whichever was noted last.
void test_two_external_reads(const Devices& devices) {
    ComPtr<ID3D12Resource> runtime =
        create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 2);
    std::vector<ID3D12Resource*> images{runtime.Get()};
    xrfg::D3D11BridgeSwapchain bridge;
    xrfg::D3D11BridgeSwapchainDescription requested{};
    requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    requested.requested_sample_count = 1;
    std::uint32_t stage = 0;
    std::array<ComPtr<ID3D12Fence>, 3> fences;
    bool made = runtime && SUCCEEDED(bridge.initialize(devices.d3d11.Get(), devices.context.Get(),
        devices.d3d12.Get(), devices.queue.Get(), images, requested, &stage));
    for (auto& fence : fences) {
        made = made && SUCCEEDED(devices.d3d12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())));
    }
    expect(made, "two reads: set up");
    if (!made) {
        return;
    }
    bridge.note_external_read(0, fences[0].Get(), 1);
    bridge.note_external_read(0, fences[1].Get(), 1);
    expect(SUCCEEDED(bridge.before_write(0)), "two reads: before_write");
    expect(SUCCEEDED(devices.queue->Signal(fences[2].Get(), 1)), "two reads: marker");
    expect(SUCCEEDED(fences[1]->Signal(1)), "two reads: the later read ends");
    Sleep(50);
    expect(fences[2]->GetCompletedValue() == 0, "two reads: the write still waits for the earlier one");
    expect(SUCCEEDED(fences[0]->Signal(1)), "two reads: the earlier read ends");
    expect(SUCCEEDED(fences[2]->SetEventOnCompletion(1, nullptr)) && fences[2]->GetCompletedValue() == 1,
        "two reads: the write goes on after both");
    expect(SUCCEEDED(bridge.release(0)) && SUCCEEDED(bridge.wait_for_idle()), "two reads: idle");
}

// DCS Control (0234): a bridge destroyed while its copy is still on the
// layer's queue (the queue held by a wait on a fence nobody has signalled
// yet, as a GPU stall holds it) keeps its objects: the runtime images it
// references stay referenced after it is gone. Its idle wait gives up after
// 2 s, and the destructor does not wait another 2 s on top. Once the queue
// is released, a bridge whose copies have completed frees them as before.
// Last: it leaves the queue's earlier work finished but one bridge leaked.
void test_destroyed_busy_keeps_objects(const Devices& devices) {
    const auto references = [](ID3D12Resource* image) {
        image->AddRef();
        return image->Release();
    };
    ComPtr<ID3D12Fence> blocker;
    expect(SUCCEEDED(devices.d3d12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(blocker.GetAddressOf()))),
        "busy destroy: blocking fence");
    if (!blocker) {
        return;
    }
    const auto make_bridge = [&](std::array<ComPtr<ID3D12Resource>, 2>& runtime) {
        for (auto& image : runtime) {
            image = create_runtime_image(devices.d3d12.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, false, 2);
        }
        std::vector<ID3D12Resource*> images{runtime[0].Get(), runtime[1].Get()};
        auto bridge = std::make_unique<xrfg::D3D11BridgeSwapchain>();
        xrfg::D3D11BridgeSwapchainDescription requested{};
        requested.requested_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        requested.requested_sample_count = 1;
        std::uint32_t stage = 0;
        if (!runtime[0] || !runtime[1] ||
            FAILED(bridge->initialize(
                devices.d3d11.Get(), devices.context.Get(), devices.d3d12.Get(),
                devices.queue.Get(), images, requested, &stage))) {
            bridge.reset();
        }
        return bridge;
    };
    {
        std::array<ComPtr<ID3D12Resource>, 2> runtime;
        auto bridge = make_bridge(runtime);
        expect(bridge != nullptr, "busy destroy: bridge initialised");
        if (!bridge) {
            return;
        }
        expect(SUCCEEDED(devices.queue->Wait(blocker.Get(), 1)), "busy destroy: queue held");
        expect(SUCCEEDED(bridge->before_write(1)), "busy destroy: before_write");
        expect(SUCCEEDED(bridge->release(1)), "busy destroy: release");
        expect(SUCCEEDED(bridge->mark_read(1)), "busy destroy: mark_read");
        expect(!bridge->copies_complete(), "busy destroy: the copy waits behind the held queue");
        expect(FAILED(bridge->wait_for_idle()), "busy destroy: the idle wait gives up");
        const ULONG alive = references(runtime[1].Get());
        const auto destroy_started = std::chrono::steady_clock::now();
        bridge.reset();
        const auto destroy_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - destroy_started).count();
        expect(destroy_ms < 1000, "busy destroy: no second 2 s wait in the destructor");
        expect(references(runtime[1].Get()) == alive,
            "busy destroy: the runtime image stays referenced by the kept bridge");
        expect(SUCCEEDED(blocker->Signal(1)), "busy destroy: queue released");
    }
    {
        // The queue free again: a bridge whose copies completed releases everything.
        std::array<ComPtr<ID3D12Resource>, 2> runtime;
        auto bridge = make_bridge(runtime);
        expect(bridge != nullptr, "busy destroy: second bridge initialised");
        if (!bridge) {
            return;
        }
        expect(SUCCEEDED(bridge->before_write(1)), "busy destroy: second before_write");
        expect(SUCCEEDED(bridge->release(1)), "busy destroy: second release");
        expect(SUCCEEDED(bridge->mark_read(1)), "busy destroy: second mark_read");
        const ULONG alive = references(runtime[1].Get());
        bridge.reset(); // the destructor's own wait sees the copy finish
        expect(references(runtime[1].Get()) < alive,
            "busy destroy: a finished bridge releases the runtime image");
    }
}

#include "bridge_skipped_reads.inc" // DCS Control (0236)

int main() {
    Devices devices;
    if (!create_devices(&devices)) {
        std::cerr << "no hardware D3D11 and D3D12 device on one adapter; skipping\n";
        return 0;
    }
    if (GetEnvironmentVariableA("XRFG_TEST_BRIDGE_SKIPPED_BENCH", nullptr, 0) != 0) { // DCS Control (0236)
        bench_skipped_sources(devices);
        return g_failures != 0 ? 1 : 0;
    }
    test_direct(devices);
    test_mipmapped(devices);
    test_depth(devices);
    test_packed_depth(devices);
    test_resolve(devices);
    test_unsubmitted_skip(devices);
    test_submitted_never_skips(devices);
    test_deferred_copies(devices);
    test_failed_copy_retried(devices); // DCS Control (0042)
    test_virtual(devices); // DCS VR Control (0008)
    test_skipped_release_is_no_read(devices); // DCS Control (0236)
    test_outstanding_read_survives_skip(devices); // DCS Control (0236)
    test_two_external_reads(devices); // DCS Control (0278)
    test_ended_read_queues_no_wait(devices);
    test_gpu_timing(devices);
    test_destroyed_busy_keeps_objects(devices); // DCS Control (0234)
    if (g_failures != 0) {
        std::cerr << g_failures << " D3D11 bridge check(s) failed\n";
        return 1;
    }
    std::cout << "D3D11 bridge tests passed\n";
    return 0;
}
