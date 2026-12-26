#include "xrfg/d3d11_bridge.hpp"
#include "xrfg/bridge_flight_logger.hpp" // DCS Control (0048)
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)
#include "xrfg/stall_note.hpp" // DCS Control (0284)

#include <array>
#include <limits>
#include <mutex>
#include <vector>

#include <wrl/client.h>

namespace xrfg {

using Microsoft::WRL::ComPtr;

namespace {

struct UniqueHandle {
    HANDLE value{};
    ~UniqueHandle() {
        if (value != nullptr) {
            CloseHandle(value);
        }
    }
};

[[nodiscard]] bool is_depth_format(DXGI_FORMAT format) noexcept {
    switch (format) {
        case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return true;
        default:
            return false;
    }
}

// The typeless family of a depth format: what a shared texture takes when
// the depth format itself cannot be shared, and what the application's own
// depth texture is made of so it can create its depth view on it.
[[nodiscard]] DXGI_FORMAT depth_typeless_format(DXGI_FORMAT format) noexcept {
    switch (format) {
        case DXGI_FORMAT_D16_UNORM:
            return DXGI_FORMAT_R16_TYPELESS;
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            return DXGI_FORMAT_R24G8_TYPELESS;
        case DXGI_FORMAT_D32_FLOAT:
            return DXGI_FORMAT_R32_TYPELESS;
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return DXGI_FORMAT_R32G8X24_TYPELESS;
        default:
            return format;
    }
}

constexpr std::size_t kCopyListCount = 4;

} // namespace

struct D3D11BridgeSwapchain::Impl {
    struct CopyList {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        std::uint64_t fence_value{};
        // DCS VR Control (0004): the list carries two timestamps not yet
        // read back.
        bool timed{};
        // DCS Control (0156): the bytes the timed copy moved, for the
        // copy_gpu record (copy_timers).
        std::uint64_t bytes{};
    };

    std::mutex mutex;
    ComPtr<ID3D11Device> d3d11_device;
    ComPtr<ID3D11DeviceContext4> d3d11_context4;
    ComPtr<ID3D12Device> d3d12_device;
    ComPtr<ID3D12CommandQueue> d3d12_queue;
    // Signalled by the layer's queue only (copies, reads), waited by the
    // application's context and the CPU.
    ComPtr<ID3D12Fence> d3d12_fence;
    ComPtr<ID3D11Fence> d3d11_fence;
    // DCS VR Control (0006): signalled by the application's context only (its
    // rendering is finished: the hand-over), waited by the layer's queue.
    // One fence used to carry both directions, with values from one counter:
    // a context signal could reach the GPU before an earlier-numbered signal
    // of the queue's, and the queue's then moved the fence back below it.
    // The queue's wait for the hand-over was never satisfied after that, the
    // queue hung, and with it the device - reproduced by the bridge's own
    // tests under load (a device removal a few runs in twenty). A fence with
    // one signaller only ever moves forward.
    ComPtr<ID3D12Fence> d3d12_render_fence;
    ComPtr<ID3D11Fence> d3d11_render_fence;
    HANDLE fence_event{};
    std::uint64_t next_fence_value{1};
    std::uint64_t next_render_value{1};
    std::uint64_t last_signalled{};
    D3D11BridgePath path{D3D11BridgePath::direct};
    DXGI_FORMAT shared_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT resolve_format{DXGI_FORMAT_UNKNOWN};
    bool runtime_depth{};
    std::vector<ComPtr<ID3D12Resource>> runtime_images;
    std::vector<ComPtr<ID3D12Resource>> shared_images;
    std::vector<ComPtr<ID3D11Texture2D>> d3d11_shared;
    // The application's own textures on the copy and resolve paths; empty
    // on the direct path.
    std::vector<ComPtr<ID3D11Texture2D>> d3d11_own;
    std::vector<ID3D12Resource*> shared_views;
    std::vector<ID3D11Texture2D*> application_views;
    // The fence value the layer's queue signalled after its last read of
    // each shared texture; the application's context waits on it before
    // writing that texture again.
    std::vector<std::uint64_t> last_read;
    std::array<CopyList, kCopyListCount> copy_lists{};
    std::size_t next_copy_list{};
    // DCS VR Control (0004): copy timing; see consume_copy_gpu_nanoseconds.
    // Null when the queue cannot time, and the copies then go untimed.
    ComPtr<ID3D12QueryHeap> copy_timestamps;
    ComPtr<ID3D12Resource> copy_readback;
    std::uint64_t timestamp_frequency{};
    std::int64_t copy_gpu_nanoseconds{};
    bool enabled{};
    // Release copies into the runtime's images are skipped while the
    // swapchain goes unsubmitted (see D3D11BridgeSwapchain::release).
    // `skipping`: releases leave the runtime's image alone. `pinned`: the
    // swapchain was named again after skipping and copies for good, so a
    // swapchain submitted only now and then costs one late copy, not one per
    // transition. `stale_index`: the last image released without a copy,
    // which a frame naming the swapchain would otherwise show stale.
    bool skipping{};
    bool pinned{};
    bool released_since_frame{};
    std::uint32_t unsubmitted_frames{};
    std::uint32_t stale_index{kNoStaleIndex};
    std::uint64_t context_waits{}; // tests
    static constexpr std::uint32_t kNoStaleIndex = std::numeric_limits<std::uint32_t>::max();
    // DCS VR Control (0006): releases hand the shared texture to the layer's
    // queue but leave the runtime's image alone, because the frame goes to
    // the runtime on the layer's private swapchains; see defer_copies.
    // `stale_handed_over`: stale_index came from such a release, so its
    // hand-over is already on the queue and a catch-up only copies.
    bool deferring{};
    bool stale_handed_over{};
    // DCS VR Control (0008): virtual mode (make_virtual). The runtime images
    // are gone; what initialize made them from is kept for the extra images.
    bool virtual_mode{};
    D3D12_RESOURCE_DESC first_runtime_description{};
    D3D11BridgeSwapchainDescription requested_description{};
    // The fence value of the last copy into a runtime image.
    std::uint64_t last_copy_signalled{};
    std::uint32_t test_copy_failures{}; // DCS Control (0042): tests only
    // DCS Control (0234): the last wait_for_idle gave up (its 2 s ran out, or
    // the fence could not be armed) with copies still on the layer's queue.
    // The destructor then looks at the fence once instead of waiting another
    // 2 s: xrDestroySwapchain's drain has already waited that long.
    bool idle_wait_failed{};
    // DCS Control (0045): virtual mode, the shared texture copy_pending_to
    // copied last, while the application has not written it again (cleared
    // at its before_write and its release); copy_last_to copies it again.
    std::uint32_t last_copied_index{kNoStaleIndex};
    // `skipping` is the one make_virtual starts in.
    bool initial_skip{};
    // note_external_read: per shared texture, the last read on each other
    // queue (DCS Control 0278: a hand-over reads one beside the synthesis).
    struct ExternalRead {
        ComPtr<ID3D12Fence> fence;
        std::uint64_t value{};
    };
    std::vector<std::vector<ExternalRead>> external_reads;

    ~Impl() {
        if (fence_event != nullptr) {
            CloseHandle(fence_event);
        }
    }

    [[nodiscard]] std::uint64_t allocate() noexcept {
        if (next_fence_value == std::numeric_limits<std::uint64_t>::max()) {
            enabled = false;
        }
        return next_fence_value++;
    }

    // DCS VR Control (0006): a value on the hand-over fence.
    [[nodiscard]] std::uint64_t allocate_render() noexcept {
        if (next_render_value == std::numeric_limits<std::uint64_t>::max()) {
            enabled = false;
        }
        return next_render_value++;
    }

    [[nodiscard]] HRESULT create_shared_texture(
        const D3D12_RESOURCE_DESC& description,
        ComPtr<ID3D12Resource>* shared,
        ComPtr<ID3D11Texture2D>* opened,
        std::uint32_t* failure_stage) noexcept {
        D3D12_HEAP_PROPERTIES heap_properties{};
        heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap_properties.CreationNodeMask = 1;
        heap_properties.VisibleNodeMask = 1;
        HRESULT result = d3d12_device->CreateCommittedResource(
            &heap_properties,
            D3D12_HEAP_FLAG_SHARED,
            &description,
            D3D12_RESOURCE_STATE_COMMON,
            nullptr,
            IID_PPV_ARGS(shared->GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 10;
            return result;
        }
        UniqueHandle handle;
        result = d3d12_device->CreateSharedHandle(
            shared->Get(), nullptr, GENERIC_ALL, nullptr, &handle.value);
        if (FAILED(result)) {
            *failure_stage = 11;
            return result;
        }
        ComPtr<ID3D11Device1> device1;
        result = d3d11_device.As(&device1);
        if (FAILED(result)) {
            *failure_stage = 12;
            return result;
        }
        result = device1->OpenSharedResource1(
            handle.value, IID_PPV_ARGS(opened->GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 13;
        }
        return result;
    }

    // The shared texture's description for one runtime image on a path.
    // Both devices write and read it with no state transitions between
    // them; simultaneous access is what makes a D3D12 resource legal to use
    // that way. On the depth-copy path the shared texture is the typeless
    // family of the depth format and carries no render or depth flag: it is
    // only ever a copy source and destination.
    [[nodiscard]] static D3D12_RESOURCE_DESC shared_description(
        const D3D12_RESOURCE_DESC& runtime_description,
        D3D11BridgePath path,
        const D3D11BridgeSwapchainDescription& requested) noexcept {
        D3D12_RESOURCE_DESC description = runtime_description;
        description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        description.SampleDesc.Count = 1;
        description.SampleDesc.Quality = 0;
        description.Flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        if (path == D3D11BridgePath::mip_copy) {
            description.MipLevels = 1;
        }
        if (path == D3D11BridgePath::depth_copy) {
            // D3D11 opens a shared texture only when it can bind it to
            // something; a typeless texture with no flags at all is refused
            // (E_INVALIDARG from OpenSharedResource1, measured). The R32 and
            // R16 families have a render-target member, so they carry the
            // flag; the packed depth-stencil families have none and are left
            // to the driver.
            description.Format = depth_typeless_format(runtime_description.Format);
            if (description.Format == DXGI_FORMAT_R32_TYPELESS ||
                description.Format == DXGI_FORMAT_R16_TYPELESS) {
                description.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            }
            return description;
        }
        if (requested.depth_stencil) {
            description.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        } else {
            description.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        }
        if (requested.unordered_access) {
            description.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }
        return description;
    }

    // The application's own D3D11 texture on the copy and resolve paths:
    // the shape the application asked for, in the typeless family so it can
    // create any view of its own on it, as a runtime's D3D11 session would
    // have given it.
    [[nodiscard]] HRESULT create_own_texture(
        const D3D12_RESOURCE_DESC& runtime_description,
        const D3D11BridgeSwapchainDescription& requested,
        ComPtr<ID3D11Texture2D>* output,
        std::uint32_t* failure_stage) noexcept {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(runtime_description.Width);
        description.Height = runtime_description.Height;
        description.MipLevels = runtime_description.MipLevels;
        description.ArraySize = runtime_description.DepthOrArraySize;
        description.Format = requested.depth_stencil
            ? depth_typeless_format(runtime_description.Format)
            : runtime_description.Format;
        description.SampleDesc.Count = requested.requested_sample_count;
        description.SampleDesc.Quality = 0;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = requested.depth_stencil
            ? D3D11_BIND_DEPTH_STENCIL
            : (D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        // A game that asks for mips may fill them with GenerateMips, which
        // needs this flag; a runtime's own mipmapped D3D11 images carry it.
        if (description.MipLevels > 1 && !requested.depth_stencil) {
            description.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
        }
        if (requested.unordered_access && requested.requested_sample_count == 1) {
            description.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
        }
        if (requested.depth_stencil && requested.requested_sample_count == 1) {
            description.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        }
        const HRESULT result = d3d11_device->CreateTexture2D(
            &description, nullptr, output->GetAddressOf());
        if (FAILED(result)) {
            *failure_stage = 14;
        }
        return result;
    }

    // One shared texture (and the application's own texture, off the direct
    // path) for a runtime image of this description.
    [[nodiscard]] HRESULT add_image(
        const D3D12_RESOURCE_DESC& runtime_description,
        const D3D11BridgeSwapchainDescription& requested,
        std::uint32_t* failure_stage) noexcept {
        ComPtr<ID3D12Resource> shared;
        ComPtr<ID3D11Texture2D> opened;
        HRESULT result = create_shared_texture(
            shared_description(runtime_description, path, requested),
            &shared, &opened, failure_stage);
        if (FAILED(result)) {
            return result;
        }
        if (path != D3D11BridgePath::direct) {
            ComPtr<ID3D11Texture2D> own;
            result = create_own_texture(
                runtime_description, requested, &own, failure_stage);
            if (FAILED(result)) {
                return result;
            }
            d3d11_own.push_back(std::move(own));
        }
        shared_format = shared->GetDesc().Format;
        shared_images.push_back(std::move(shared));
        d3d11_shared.push_back(std::move(opened));
        return S_OK;
    }

    [[nodiscard]] HRESULT create_images(
        std::span<ID3D12Resource* const> input_runtime_images,
        const D3D11BridgeSwapchainDescription& requested,
        std::uint32_t* failure_stage) noexcept {
        shared_images.clear();
        d3d11_shared.clear();
        d3d11_own.clear();
        for (ID3D12Resource* image : input_runtime_images) {
            const HRESULT result =
                add_image(image->GetDesc(), requested, failure_stage);
            if (FAILED(result)) {
                return result;
            }
        }
        return S_OK;
    }

    // DCS VR Control (0008): see D3D11BridgeSwapchain::make_virtual.
    [[nodiscard]] HRESULT make_virtual(std::uint32_t extra_images) noexcept {
        if (!enabled || virtual_mode || path == D3D11BridgePath::depth_private ||
            runtime_depth || shared_images.empty()) {
            return E_INVALIDARG;
        }
        std::uint32_t stage = 0;
        for (std::uint32_t extra = 0; extra < extra_images; ++extra) {
            const HRESULT result =
                add_image(first_runtime_description, requested_description, &stage);
            if (FAILED(result)) {
                return result;
            }
            shared_views.push_back(shared_images.back().Get());
            application_views.push_back(
                path == D3D11BridgePath::direct ? d3d11_shared.back().Get()
                                                : d3d11_own.back().Get());
            last_read.push_back(0);
        }
        runtime_images.clear();
        virtual_mode = true;
        deferring = true;
        // Nothing names it yet: releases are neither handed over nor
        // captured until a frame does (frame_ended).
        skipping = true;
        initial_skip = true;
        stale_index = kNoStaleIndex;
        stale_handed_over = false;
        last_copied_index = kNoStaleIndex; // DCS Control (0045)
        return S_OK;
    }

    [[nodiscard]] std::uint32_t image_total() const noexcept {
        return static_cast<std::uint32_t>(last_read.size());
    }

    // depth_private: the application's textures only; the runtime's images
    // are never written and never submitted.
    [[nodiscard]] HRESULT create_private_depth_images(
        std::span<ID3D12Resource* const> input_runtime_images,
        const D3D11BridgeSwapchainDescription& requested,
        std::uint32_t* failure_stage) noexcept {
        shared_images.clear();
        d3d11_shared.clear();
        d3d11_own.clear();
        for (ID3D12Resource* image : input_runtime_images) {
            ComPtr<ID3D11Texture2D> own;
            const HRESULT result = create_own_texture(
                image->GetDesc(), requested, &own, failure_stage);
            if (FAILED(result)) {
                return result;
            }
            d3d11_own.push_back(std::move(own));
        }
        shared_format = DXGI_FORMAT_UNKNOWN;
        return S_OK;
    }

    [[nodiscard]] HRESULT initialize(
        ID3D11Device* input_d3d11_device,
        ID3D11DeviceContext* input_d3d11_context,
        ID3D12Device* input_d3d12_device,
        ID3D12CommandQueue* input_d3d12_queue,
        std::span<ID3D12Resource* const> input_runtime_images,
        const D3D11BridgeSwapchainDescription& requested,
        std::uint32_t* failure_stage) noexcept {
        *failure_stage = 0;
        if (input_d3d11_device == nullptr || input_d3d11_context == nullptr ||
            input_d3d12_device == nullptr || input_d3d12_queue == nullptr ||
            input_runtime_images.empty() ||
            requested.requested_sample_count == 0) {
            *failure_stage = 1;
            return E_INVALIDARG;
        }
        d3d11_device = input_d3d11_device;
        d3d12_device = input_d3d12_device;
        d3d12_queue = input_d3d12_queue;
        HRESULT result = input_d3d11_context->QueryInterface(
            IID_PPV_ARGS(d3d11_context4.GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 2;
            return result;
        }
        ComPtr<ID3D11Device5> device5;
        result = d3d11_device.As(&device5);
        if (FAILED(result)) {
            *failure_stage = 3;
            return result;
        }
        for (ID3D12Resource* image : input_runtime_images) {
            if (image == nullptr) {
                *failure_stage = 4;
                return E_INVALIDARG;
            }
            runtime_images.emplace_back(image);
        }
        runtime_depth = is_depth_format(runtime_images.front()->GetDesc().Format);
        resolve_format = requested.requested_format;
        first_runtime_description = runtime_images.front()->GetDesc(); // 0008
        requested_description = requested;

        // The path. Multisampling can never be shared, so it resolves.
        // Depth is tried shared first; the driver decides, and the copy
        // path takes over if it refuses.
        const bool mipmapped = runtime_images.front()->GetDesc().MipLevels > 1;
        if (requested.requested_sample_count > 1) {
            path = D3D11BridgePath::resolve;
            result = create_images(input_runtime_images, requested, failure_stage);
        } else if (mipmapped && !requested.depth_stencil) {
            path = D3D11BridgePath::mip_copy;
            result = create_images(input_runtime_images, requested, failure_stage);
        } else if (requested.depth_stencil) {
            path = D3D11BridgePath::direct;
            result = create_images(input_runtime_images, requested, failure_stage);
            if (FAILED(result)) {
                path = D3D11BridgePath::depth_copy;
                result = create_images(input_runtime_images, requested, failure_stage);
            }
            if (FAILED(result)) {
                path = D3D11BridgePath::depth_private;
                result = create_private_depth_images(
                    input_runtime_images, requested, failure_stage);
            }
        } else {
            path = D3D11BridgePath::direct;
            result = create_images(input_runtime_images, requested, failure_stage);
        }
        if (FAILED(result)) {
            return result;
        }
        for (const auto& image : shared_images) shared_views.push_back(image.Get());
        if (path == D3D11BridgePath::direct) {
            for (const auto& image : d3d11_shared) application_views.push_back(image.Get());
        } else {
            for (const auto& image : d3d11_own) application_views.push_back(image.Get());
        }
        last_read.assign(runtime_images.size(), 0);

        result = d3d12_device->CreateFence(
            0, D3D12_FENCE_FLAG_SHARED,
            IID_PPV_ARGS(d3d12_fence.GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 20;
            return result;
        }
        UniqueHandle fence_handle;
        result = d3d12_device->CreateSharedHandle(
            d3d12_fence.Get(), nullptr, GENERIC_ALL, nullptr,
            &fence_handle.value);
        if (FAILED(result)) {
            *failure_stage = 21;
            return result;
        }
        result = device5->OpenSharedFence(
            fence_handle.value, IID_PPV_ARGS(d3d11_fence.GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 22;
            return result;
        }
        // DCS VR Control (0006): the hand-over's own fence; see
        // d3d12_render_fence.
        result = d3d12_device->CreateFence(
            0, D3D12_FENCE_FLAG_SHARED,
            IID_PPV_ARGS(d3d12_render_fence.GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 24;
            return result;
        }
        UniqueHandle render_fence_handle;
        result = d3d12_device->CreateSharedHandle(
            d3d12_render_fence.Get(), nullptr, GENERIC_ALL, nullptr,
            &render_fence_handle.value);
        if (FAILED(result)) {
            *failure_stage = 25;
            return result;
        }
        result = device5->OpenSharedFence(
            render_fence_handle.value,
            IID_PPV_ARGS(d3d11_render_fence.GetAddressOf()));
        if (FAILED(result)) {
            *failure_stage = 26;
            return result;
        }
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (fence_event == nullptr) {
            *failure_stage = 23;
            return HRESULT_FROM_WIN32(GetLastError());
        }
        for (CopyList& copy : copy_lists) {
            result = d3d12_device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(copy.allocator.GetAddressOf()));
            if (FAILED(result)) {
                *failure_stage = 30;
                return result;
            }
            result = d3d12_device->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, copy.allocator.Get(),
                nullptr, IID_PPV_ARGS(copy.list.GetAddressOf()));
            if (FAILED(result)) {
                *failure_stage = 31;
                return result;
            }
            result = copy.list->Close();
            if (FAILED(result)) {
                *failure_stage = 32;
                return result;
            }
        }
        create_copy_timing();
        enabled = true;
        return S_OK;
    }

    // Optional: the bridge works the same without it.
    void create_copy_timing() noexcept {
        UINT64 frequency = 0;
        if (FAILED(d3d12_queue->GetTimestampFrequency(&frequency)) || frequency == 0) {
            return;
        }
        D3D12_QUERY_HEAP_DESC heap_description{};
        heap_description.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        heap_description.Count = static_cast<UINT>(2 * kCopyListCount);
        heap_description.NodeMask = d3d12_queue->GetDesc().NodeMask;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = 2 * kCopyListCount * sizeof(std::uint64_t);
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(d3d12_device->CreateQueryHeap(
                &heap_description, IID_PPV_ARGS(copy_timestamps.GetAddressOf()))) ||
            FAILED(d3d12_device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr, IID_PPV_ARGS(copy_readback.GetAddressOf())))) {
            copy_timestamps.Reset();
            copy_readback.Reset();
            return;
        }
        timestamp_frequency = frequency;
    }

    // Reads back every timed list the queue has finished with.
    void harvest_copy_timing() noexcept {
        if (!copy_timestamps || !d3d12_fence) {
            return;
        }
        const std::uint64_t completed = d3d12_fence->GetCompletedValue();
        if (completed == std::numeric_limits<std::uint64_t>::max()) {
            return;
        }
        for (std::size_t index = 0; index < copy_lists.size(); ++index) {
            CopyList& copy = copy_lists[index];
            if (!copy.timed || completed < copy.fence_value) {
                continue;
            }
            copy.timed = false;
            const SIZE_T first = 2 * index * sizeof(std::uint64_t);
            const D3D12_RANGE range{first, first + 2 * sizeof(std::uint64_t)};
            void* mapped = nullptr;
            if (FAILED(copy_readback->Map(0, &range, &mapped)) || mapped == nullptr) {
                continue;
            }
            const auto* ticks = reinterpret_cast<const std::uint64_t*>(
                static_cast<const std::uint8_t*>(mapped) + first);
            const std::uint64_t begin = ticks[0];
            const std::uint64_t end = ticks[1];
            const D3D12_RANGE none{0, 0};
            copy_readback->Unmap(0, &none);
            if (end >= begin) {
                const auto nanoseconds = static_cast<std::int64_t>(
                    static_cast<long double>(end - begin) * 1'000'000'000.0L /
                    static_cast<long double>(timestamp_frequency));
                copy_gpu_nanoseconds += nanoseconds;
                // DCS Control (0156): the same pair, into the copy ledger.
                if (copy_gpu_timing()) {
                    g_copy_gpu_ledger.add(CopyGpuKind::bridge, nanoseconds, copy.bytes);
                }
            }
        }
    }

    // A copy list whose previous use the queue has finished with. Bounded
    // by the ring: if every list is still in flight this waits on the
    // oldest, which cannot happen while the application's own frame loop
    // paces the releases four per swapchain apart.
    [[nodiscard]] HRESULT take_copy_list(CopyList** output) noexcept {
        const std::size_t taken = next_copy_list;
        CopyList& copy = copy_lists[taken];
        next_copy_list = (next_copy_list + 1) % kCopyListCount;
        if (copy.fence_value != 0 &&
            d3d12_fence->GetCompletedValue() < copy.fence_value) {
            xrfg::FrameHoldFenceWait frame_hold_fence; // DCS Control (0048)
            const HRESULT result = d3d12_fence->SetEventOnCompletion(
                copy.fence_value, fence_event);
            if (FAILED(result)) {
                next_copy_list = taken;
                return result;
            }
            WaitForSingleObject(fence_event, 2000);
            // DCS Control (0016): the event is auto-reset and shared, so a
            // stale signal or the 2 s timeout can end the wait early. Resetting
            // a list the queue still executes is undefined; report no copy
            // instead and retry the same list next time.
            const std::uint64_t completed = d3d12_fence->GetCompletedValue();
            if (completed == std::numeric_limits<std::uint64_t>::max() ||
                completed < copy.fence_value) {
                next_copy_list = taken;
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
        }
        // Its timestamps are about to be overwritten.
        harvest_copy_timing();
        copy.timed = false;
        HRESULT result = copy.allocator->Reset();
        if (FAILED(result)) {
            return result;
        }
        result = copy.list->Reset(copy.allocator.Get(), nullptr);
        if (FAILED(result)) {
            return result;
        }
        *output = &copy;
        return S_OK;
    }

    // The application's own texture into the shared one, on its context,
    // before the signal that hands the shared texture to the layer's queue.
    void move_own_to_shared(std::uint32_t index) noexcept {
        if (path == D3D11BridgePath::direct) {
            return;
        }
        ID3D11Texture2D* const own = d3d11_own[index].Get();
        ID3D11Texture2D* const shared = d3d11_shared[index].Get();
        if (path == D3D11BridgePath::depth_copy) {
            d3d11_context4->CopyResource(shared, own);
            return;
        }
        if (path == D3D11BridgePath::mip_copy) {
            D3D11_TEXTURE2D_DESC own_description{};
            own->GetDesc(&own_description);
            for (UINT slice = 0; slice < own_description.ArraySize; ++slice) {
                d3d11_context4->CopySubresourceRegion(
                    shared, D3D11CalcSubresource(0, slice, 1), 0, 0, 0,
                    own, D3D11CalcSubresource(0, slice, own_description.MipLevels),
                    nullptr);
            }
            return;
        }
        D3D11_TEXTURE2D_DESC description{};
        own->GetDesc(&description);
        for (UINT slice = 0; slice < description.ArraySize; ++slice) {
            const UINT subresource = D3D11CalcSubresource(0, slice, description.MipLevels);
            d3d11_context4->ResolveSubresource(
                shared, subresource, own, subresource, resolve_format);
        }
    }

    // The application's texture into the shared one (copy and resolve
    // paths), then the hand-over: its context signals and the layer's queue
    // waits, so whatever the queue does next reads the finished rendering.
    [[nodiscard]] HRESULT hand_over(std::uint32_t index) noexcept {
        move_own_to_shared(index);
        // The application's rendering into the shared texture, complete on
        // its context, before the layer's queue reads it.
        const std::uint64_t rendered = allocate_render();
        HRESULT result = d3d11_context4->Signal(d3d11_render_fence.Get(), rendered);
        if (FAILED(result)) {
            enabled = false;
            return result;
        }
        d3d11_context4->Flush1(D3D11_CONTEXT_TYPE_ALL, nullptr);
        result = d3d12_queue->Wait(d3d12_render_fence.Get(), rendered);
        if (FAILED(result)) {
            enabled = false;
        }
        return result;
    }

    [[nodiscard]] HRESULT release(std::uint32_t index) noexcept {
        if (!enabled || index >= image_total()) {
            return E_INVALIDARG;
        }
        if (path == D3D11BridgePath::depth_private) {
            return S_OK;
        }
        released_since_frame = true;
        if (index == last_copied_index) { // DCS Control (0045)
            last_copied_index = kNoStaleIndex;
        }
        if (skipping) {
            // Nothing downstream reads the runtime's image of a swapchain no
            // frame names; it is brought up to date if a frame ever does.
            stale_index = index;
            stale_handed_over = false;
            return S_FALSE;
        }
        // DCS VR Control (0008): virtual mode defers every copy.
        if (deferring || virtual_mode) {
            // DCS VR Control (0006): the layer's queue still reads the shared
            // texture (the history capture), so the hand-over is made; the
            // copy into the runtime's image waits for a frame that names it.
            const HRESULT handed = hand_over(index);
            if (FAILED(handed)) {
                return handed;
            }
            stale_index = index;
            stale_handed_over = true;
            return S_OK;
        }
        // A newer copy makes any older image left behind irrelevant.
        stale_index = kNoStaleIndex;
        stale_handed_over = false;
        // DCS Control (0042): a copy that fails after its hand-over is left
        // behind as a deferred one, for catch_up to retry, rather than lost.
        const HRESULT handed = hand_over(index);
        if (FAILED(handed)) {
            return handed;
        }
        const HRESULT copied = copy_shared_to_runtime(index);
        if (FAILED(copied)) {
            stale_index = index;
            stale_handed_over = true;
        }
        return copied;
    }

    // DCS VR Control (0006): the last image a deferred release left without
    // its copy, copied now. S_FALSE when a copy was queued. An image the
    // unsubmitted skip left behind is not this: frame_ended copies it when a
    // frame names the swapchain again, and nothing else may.
    [[nodiscard]] HRESULT catch_up() noexcept {
        // DCS VR Control (0008): virtual mode copies in copy_pending_to only.
        if (!enabled || path == D3D11BridgePath::depth_private || virtual_mode ||
            stale_index == kNoStaleIndex || !stale_handed_over) {
            return S_OK;
        }
        // DCS Control (0042): cleared only once the copy is queued; a failed
        // one stays behind (handed over) for the next catch-up.
        const HRESULT result = copy_shared_to_runtime(stale_index);
        if (FAILED(result)) {
            return result;
        }
        stale_index = kNoStaleIndex;
        stale_handed_over = false;
        return S_FALSE;
    }

    [[nodiscard]] HRESULT frame_ended(bool submitted) noexcept {
        if (!enabled || path == D3D11BridgePath::depth_private) {
            return S_OK;
        }
        const bool released = released_since_frame;
        released_since_frame = false;
        if (submitted) {
            unsubmitted_frames = 0;
            if (!skipping) {
                return S_OK;
            }
            skipping = false;
            // DCS VR Control (0008): the skip a virtual swapchain starts in
            // is not one it came back from; it may skip again later.
            pinned = !initial_skip;
            initial_skip = false;
            // DCS VR Control (0008): virtual mode copies nothing here; the
            // release left behind stays pending, not handed over, for
            // copy_pending_to.
            if (stale_index == kNoStaleIndex || virtual_mode) {
                return S_OK;
            }
            // DCS Control (0042): cleared only once the copy is queued. A
            // failed one stays behind as a deferred copy (handed over: the
            // hand-over either happened or disabled the bridge), which
            // catch_up retries before the next frame naming it goes down.
            const std::uint32_t index = stale_index;
            const bool handed_over = stale_handed_over;
            const HRESULT result = handed_over ? copy_shared_to_runtime(index)
                                               : copy_to_runtime(index);
            if (FAILED(result)) {
                stale_handed_over = true;
                return result;
            }
            stale_index = kNoStaleIndex;
            stale_handed_over = false;
            return S_FALSE;
        }
        // Only frames the application released this swapchain into count: a
        // swapchain it has stopped rendering costs nothing either way.
        if (released && !skipping && !pinned &&
            ++unsubmitted_frames >=
                D3D11BridgeSwapchain::kUnsubmittedFramesBeforeSkip) {
            skipping = true;
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT copy_to_runtime(std::uint32_t index) noexcept {
        const HRESULT result = hand_over(index);
        if (FAILED(result)) {
            return result;
        }
        return copy_shared_to_runtime(index);
    }

    // The shared texture into the runtime's image, on the layer's queue,
    // behind a hand-over of that texture already made.
    [[nodiscard]] HRESULT copy_shared_to_runtime(std::uint32_t index) noexcept {
        if (index >= runtime_images.size()) {
            return E_INVALIDARG;
        }
        return copy_shared_to(index, runtime_images[index].Get());
    }

    // DCS VR Control (0008): see D3D11BridgeSwapchain::copy_pending_to.
    [[nodiscard]] HRESULT copy_pending_to(ID3D12Resource* runtime_image) noexcept {
        if (!enabled || !virtual_mode || runtime_image == nullptr) {
            return E_INVALIDARG;
        }
        if (stale_index == kNoStaleIndex) {
            return S_OK;
        }
        const std::uint32_t index = stale_index;
        if (!stale_handed_over) {
            const HRESULT handed = hand_over(index);
            if (FAILED(handed)) {
                return handed;
            }
            stale_handed_over = true;
        }
        const HRESULT result = copy_shared_to(index, runtime_image);
        if (FAILED(result)) {
            return result;
        }
        stale_index = kNoStaleIndex;
        stale_handed_over = false;
        last_copied_index = index; // DCS Control (0045)
        return S_FALSE;
    }

    // DCS Control (0045): see D3D11BridgeSwapchain::copy_last_to. Handed
    // over already (copy_pending_to's copy was behind its hand-over), and
    // unwritten since, so only the copy is queued.
    [[nodiscard]] HRESULT copy_last_to(ID3D12Resource* runtime_image) noexcept {
        if (!enabled || !virtual_mode || runtime_image == nullptr) {
            return E_INVALIDARG;
        }
        if (last_copied_index == kNoStaleIndex) {
            return S_OK;
        }
        const HRESULT result = copy_shared_to(last_copied_index, runtime_image);
        return FAILED(result) ? result : S_FALSE;
    }

    [[nodiscard]] HRESULT copy_shared_to(
        std::uint32_t index, ID3D12Resource* runtime_image) noexcept {
        if (test_copy_failures != 0) { // DCS Control (0042)
            --test_copy_failures;
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        CopyList* copy = nullptr;
        HRESULT result = take_copy_list(&copy);
        if (FAILED(result)) {
            return result;
        }
        // XR_KHR_D3D12_enable: the runtime hands images out in and expects
        // them back in RENDER_TARGET (DEPTH_WRITE for depth). The shared
        // texture is a simultaneous-access resource and needs no barrier.
        const D3D12_RESOURCE_STATES resting = runtime_depth
            ? D3D12_RESOURCE_STATE_DEPTH_WRITE
            : D3D12_RESOURCE_STATE_RENDER_TARGET;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = runtime_image;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = resting;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        const UINT timestamp_index = static_cast<UINT>(
            2 * static_cast<std::size_t>(copy - copy_lists.data()));
        if (copy_timestamps) {
            copy->list->EndQuery(
                copy_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timestamp_index);
        }
        copy->list->ResourceBarrier(1, &barrier);
        const D3D12_RESOURCE_DESC runtime_description = runtime_image->GetDesc();
        if (path == D3D11BridgePath::mip_copy) {
            // The single-mip shared texture into mip 0 of each slice.
            for (UINT slice = 0; slice < runtime_description.DepthOrArraySize; ++slice) {
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = runtime_image;
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                // Mip 0 of the slice: mip + slice * mip count, plane 0.
                destination.SubresourceIndex =
                    slice * static_cast<UINT>(runtime_description.MipLevels);
                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = shared_images[index].Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = slice;
                copy->list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }
        } else {
            copy->list->CopyResource(runtime_image, shared_images[index].Get());
        }
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter = resting;
        copy->list->ResourceBarrier(1, &barrier);
        if (copy_timestamps) {
            copy->list->EndQuery(
                copy_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timestamp_index + 1);
            copy->list->ResolveQueryData(
                copy_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timestamp_index, 2,
                copy_readback.Get(),
                static_cast<UINT64>(timestamp_index) * sizeof(std::uint64_t));
        }
        result = copy->list->Close();
        if (FAILED(result)) {
            return result;
        }
        ID3D12CommandList* const lists[] = {copy->list.Get()};
        d3d12_queue->ExecuteCommandLists(1, lists);
        const std::uint64_t copied = allocate();
        result = d3d12_queue->Signal(d3d12_fence.Get(), copied);
        if (FAILED(result)) {
            enabled = false;
            return result;
        }
        copy->fence_value = copied;
        copy->timed = static_cast<bool>(copy_timestamps);
        // DCS Control (0156): what it moved, for the copy_gpu record.
        copy->bytes = copy->timed && copy_gpu_timing()
            ? (path == D3D11BridgePath::mip_copy
                   ? copy_gpu_bytes(d3d12_device.Get(), shared_images[index].Get())
                   : copy_gpu_bytes(d3d12_device.Get(), runtime_image))
            : 0;
        last_signalled = copied;
        last_read[index] = copied;
        last_copy_signalled = copied; // 0008
        return S_OK;
    }

    [[nodiscard]] HRESULT mark_read(std::uint32_t index) noexcept {
        if (!enabled || index >= image_total()) {
            return E_INVALIDARG;
        }
        if (path == D3D11BridgePath::depth_private) {
            return S_OK;
        }
        // DCS Control (0236): the release of this image was skipped, so it was
        // never handed over and nothing on the layer's queue reads it. An
        // earlier read keeps its value in last_read, and whatever copies the
        // image later (frame_ended, copy_pending_to) marks its own.
        if (index == stale_index && !stale_handed_over) {
            return S_FALSE;
        }
        const std::uint64_t value = allocate();
        const HRESULT result = d3d12_queue->Signal(d3d12_fence.Get(), value);
        if (FAILED(result)) {
            enabled = false;
            return result;
        }
        last_signalled = value;
        last_read[index] = value;
        return S_OK;
    }

    [[nodiscard]] HRESULT before_write(std::uint32_t index) noexcept {
        if (!enabled || index >= image_total()) {
            return E_INVALIDARG;
        }
        if (index == last_copied_index) { // DCS Control (0045)
            last_copied_index = kNoStaleIndex;
        }
        // DCS VR Control (0008): a read on another queue still running.
        std::vector<ExternalRead> reads;
        if (index < external_reads.size()) {
            reads.swap(external_reads[index]);
        }
        for (const ExternalRead& read : reads) { // DCS Control (0278)
            const std::uint64_t completed = read.fence->GetCompletedValue();
            // DCS Control (0016): UINT64_MAX is the removed-device answer, not
            // a pending read; queuing a Wait on it would never resolve.
            if (completed == std::numeric_limits<std::uint64_t>::max()) {
                enabled = false;
                return DXGI_ERROR_DEVICE_REMOVED;
            }
            if (completed < read.value) {
                HRESULT result = d3d12_queue->Wait(read.fence.Get(), read.value);
                if (SUCCEEDED(result)) {
                    const std::uint64_t value = allocate();
                    result = d3d12_queue->Signal(d3d12_fence.Get(), value);
                    if (SUCCEEDED(result)) {
                        last_signalled = value;
                        last_read[index] = value;
                    }
                }
                if (FAILED(result)) {
                    enabled = false;
                    return result;
                }
            }
        }
        if (path == D3D11BridgePath::depth_private || last_read[index] == 0) {
            return S_OK;
        }
        const std::uint64_t completed = d3d12_fence->GetCompletedValue();
        // DCS Control (0284): whether this makes the application's context
        // wait on the GPU, for the stall note (GitHub #86).
        if (stall_note::g_enabled.load(std::memory_order_relaxed)) {
            stall_note::context_wait(completed < last_read[index]);
        }
        // Read to its end already: nothing to wait for (UINT64_MAX, the
        // removed device, is left to the Wait's own answer).
        if (completed >= last_read[index] && completed != std::numeric_limits<std::uint64_t>::max()) {
            return S_OK;
        }
        ++context_waits;
        const HRESULT result =
            d3d11_context4->Wait(d3d11_fence.Get(), last_read[index]);
        if (FAILED(result)) {
            enabled = false;
        }
        return result;
    }

    // DCS Control (0234): the layer's queue has finished everything this
    // swapchain gave it, by the fence alone and without waiting (a removed
    // device counts as finished, as in wait_for_idle's own first check).
    [[nodiscard]] bool idle_now() const noexcept {
        return !d3d12_fence || last_signalled == 0 ||
            d3d12_fence->GetCompletedValue() >= last_signalled;
    }

    // DCS Control (0234): remembers whether it gave up (idle_wait_failed).
    [[nodiscard]] HRESULT wait_for_idle() noexcept {
        const HRESULT result = wait_for_idle_bounded();
        idle_wait_failed = FAILED(result);
        return result;
    }

    [[nodiscard]] HRESULT wait_for_idle_bounded() noexcept {
        if (idle_now()) {
            return S_OK;
        }
        // DCS Control (0042): fence_event is auto-reset and shared with
        // take_copy_list, so a stale signal can end a wait early. Idle only
        // once the fence says so (UINT64_MAX is a removed device), waiting
        // again within the same 2 s otherwise.
        xrfg::FrameHoldFenceWait frame_hold_fence; // DCS Control (0048)
        const auto deadline = GetTickCount64() + 2000;
        for (;;) {
            const HRESULT result =
                d3d12_fence->SetEventOnCompletion(last_signalled, fence_event);
            if (FAILED(result)) {
                return result;
            }
            const auto now = GetTickCount64();
            const DWORD remaining = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
            const DWORD waited = WaitForSingleObject(fence_event, remaining);
            const std::uint64_t completed = d3d12_fence->GetCompletedValue();
            if (completed == std::numeric_limits<std::uint64_t>::max()) {
                return DXGI_ERROR_DEVICE_REMOVED;
            }
            if (completed >= last_signalled) {
                return S_OK;
            }
            if (waited != WAIT_OBJECT_0 || GetTickCount64() >= deadline) {
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
        }
    }
};

D3D11BridgeSwapchain::D3D11BridgeSwapchain() : impl_(std::make_unique<Impl>()) {}
// DCS Control (0234): as the synthesizer, history and interop do, the bridge
// keeps every object it owns (copy lists and allocators, fences, shared
// textures, the runtime's images) alive when it cannot show that the layer's
// queue has finished with them. xrDestroySwapchain drains the swapchain's GPU
// work first, but that drain is bounded (2 s) and the swapchain is destroyed
// whatever it answers, so a bridge whose copies were still queued went with
// them: allocators, fences and textures released under work the GPU had not
// run. Leaking one swapchain's objects after a stall that long is the lesser
// harm.
D3D11BridgeSwapchain::~D3D11BridgeSwapchain() {
    try {
        if (impl_ == nullptr) {
            return;
        }
        std::scoped_lock lock(impl_->mutex);
        const bool idle = impl_->idle_wait_failed
            ? impl_->idle_now()
            : SUCCEEDED(impl_->wait_for_idle());
        if (!idle) {
            // The mutex is kept with the rest, so the lock can still release it.
            static_cast<void>(impl_.release());
        }
    } catch (...) {
        // Destruction must not let synchronization failures escape.
    }
}

HRESULT D3D11BridgeSwapchain::initialize(
    ID3D11Device* d3d11_device,
    ID3D11DeviceContext* d3d11_context,
    ID3D12Device* d3d12_device,
    ID3D12CommandQueue* d3d12_queue,
    std::span<ID3D12Resource* const> runtime_images,
    const D3D11BridgeSwapchainDescription& description,
    std::uint32_t* failure_stage) noexcept {
    std::uint32_t stage = 0;
    HRESULT result = E_FAIL;
    try {
        std::scoped_lock lock(impl_->mutex);
        result = impl_->initialize(
            d3d11_device, d3d11_context, d3d12_device, d3d12_queue,
            runtime_images, description, &stage);
    } catch (...) {
        stage = 99;
        result = E_FAIL;
    }
    if (failure_stage != nullptr) {
        *failure_stage = stage;
    }
    return result;
}

D3D11BridgePath D3D11BridgeSwapchain::path() const noexcept {
    return impl_->path;
}

DXGI_FORMAT D3D11BridgeSwapchain::shared_format() const noexcept {
    return impl_->shared_format;
}

std::span<ID3D11Texture2D* const> D3D11BridgeSwapchain::d3d11_images() const noexcept {
    return impl_->application_views;
}

std::span<ID3D12Resource* const> D3D11BridgeSwapchain::shared_images() const noexcept {
    return impl_->shared_views;
}

HRESULT D3D11BridgeSwapchain::before_write(std::uint32_t index) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->before_write(index);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D11BridgeSwapchain::release(std::uint32_t index) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->release(index);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D11BridgeSwapchain::frame_ended(bool submitted) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->frame_ended(submitted);
    } catch (...) {
        return E_FAIL;
    }
}

void D3D11BridgeSwapchain::set_defer_copies(bool defer) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        // DCS VR Control (0008): virtual mode always defers.
        impl_->deferring = defer || impl_->virtual_mode;
    } catch (...) {
    }
}

bool D3D11BridgeSwapchain::defers_copies() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->deferring;
    } catch (...) {
        return false;
    }
}

HRESULT D3D11BridgeSwapchain::catch_up() noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->catch_up();
    } catch (...) {
        return E_FAIL;
    }
}

bool D3D11BridgeSwapchain::copies_on_release() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->path != D3D11BridgePath::depth_private && !impl_->skipping;
    } catch (...) {
        return true;
    }
}

HRESULT D3D11BridgeSwapchain::mark_read(std::uint32_t index) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->mark_read(index);
    } catch (...) {
        return E_FAIL;
    }
}

std::int64_t D3D11BridgeSwapchain::consume_copy_gpu_nanoseconds() noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        impl_->harvest_copy_timing();
        const std::int64_t total = impl_->copy_gpu_nanoseconds;
        impl_->copy_gpu_nanoseconds = 0;
        return total;
    } catch (...) {
        return 0;
    }
}

HRESULT D3D11BridgeSwapchain::make_virtual(std::uint32_t extra_images) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->make_virtual(extra_images);
    } catch (...) {
        return E_FAIL;
    }
}

bool D3D11BridgeSwapchain::is_virtual() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->virtual_mode;
    } catch (...) {
        return false;
    }
}

std::uint32_t D3D11BridgeSwapchain::image_count() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->image_total();
    } catch (...) {
        return 0;
    }
}

bool D3D11BridgeSwapchain::has_pending_copy() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->virtual_mode &&
            impl_->stale_index != Impl::kNoStaleIndex;
    } catch (...) {
        return false;
    }
}

void D3D11BridgeSwapchain::note_external_read(
    std::uint32_t index, ID3D12Fence* fence, std::uint64_t value) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        if (fence == nullptr || index >= impl_->image_total()) {
            return;
        }
        if (impl_->external_reads.size() < impl_->image_total()) {
            impl_->external_reads.resize(impl_->image_total());
        }
        auto& reads = impl_->external_reads[index];
        // Fences only move forward: a later read on the same fence supersedes.
        for (auto& read : reads) {
            if (read.fence.Get() == fence) {
                read.value = std::max(read.value, value);
                return;
            }
        }
        // Another fence's read stands beside it (DCS Control 0278). One already
        // complete says nothing any more.
        std::erase_if(reads, [](const auto& read) { return read.fence->GetCompletedValue() >= read.value; });
        reads.push_back({fence, value});
    } catch (...) {
    }
}

void D3D11BridgeSwapchain::test_fail_next_copies(std::uint32_t count) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        impl_->test_copy_failures = count;
    } catch (...) {
    }
}

std::uint64_t D3D11BridgeSwapchain::context_waits() const noexcept {
    std::scoped_lock lock(impl_->mutex);
    return impl_->context_waits;
}

bool D3D11BridgeSwapchain::copies_complete() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->last_copy_signalled == 0) {
            return true;
        }
        if (!impl_->d3d12_fence) {
            return false;
        }
        const std::uint64_t completed = impl_->d3d12_fence->GetCompletedValue();
        return completed != std::numeric_limits<std::uint64_t>::max() &&
            completed >= impl_->last_copy_signalled;
    } catch (...) {
        return false;
    }
}

HRESULT D3D11BridgeSwapchain::copy_pending_to(ID3D12Resource* runtime_image) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->copy_pending_to(runtime_image);
    } catch (...) {
        return E_FAIL;
    }
}

// DCS Control (0045).
HRESULT D3D11BridgeSwapchain::copy_last_to(ID3D12Resource* runtime_image) noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->copy_last_to(runtime_image);
    } catch (...) {
        return E_FAIL;
    }
}

bool D3D11BridgeSwapchain::has_last_copy() const noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->virtual_mode &&
            impl_->last_copied_index != Impl::kNoStaleIndex;
    } catch (...) {
        return false;
    }
}

HRESULT D3D11BridgeSwapchain::wait_for_idle() noexcept {
    try {
        std::scoped_lock lock(impl_->mutex);
        return impl_->wait_for_idle();
    } catch (...) {
        return E_FAIL;
    }
}

} // namespace xrfg
