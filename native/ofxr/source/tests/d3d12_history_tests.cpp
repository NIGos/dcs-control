#include "xrfg/d3d12_history.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/dlss_motion_vectors.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include "xrfg/d3d12_frame_synthesizer.hpp"
#include "xrfg/smooth_cursor_templates.hpp"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kWidth = 7;
constexpr UINT kHeight = 3;
constexpr UINT kEyeCount = 2;
constexpr UINT kBytesPerPixel = 4;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;

using StereoPattern = std::array<std::vector<std::uint8_t>, kEyeCount>;
using RgbaBytes = std::array<std::uint8_t, kBytesPerPixel>;
using ReprojectionViews =
    std::array<xrfg::D3D12ReprojectionView, kEyeCount>;

[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error(message);
}

void require(bool condition, const std::string& message) {
    if (!condition) {
        fail(message);
    }
}

void require_hresult(HRESULT result, const char* operation) {
    if (FAILED(result)) {
        fail(std::string(operation) + " failed with HRESULT " +
             std::to_string(static_cast<std::int32_t>(result)));
    }
}

[[nodiscard]] bool operation_succeeded(HRESULT result) noexcept {
    return SUCCEEDED(result);
}

// DCS Control (0233): the bound the test gives a submission to finish on WARP
// where it only needs it finished (the layer's own gate bounds are the
// caller's choice and are not tested here). WARP runs on CPU threads shared
// with the rest of a full build: under that load a pair that takes well under
// 500 ms alone took longer, and the gate reported ERROR_BUSY (2026-12-13,
// "cursor reacquire: frame-start gate", HRESULT -2147024726).
constexpr std::uint32_t kTestGateMs = 10'000;

void require_frame_start_gate(
    xrfg::D3D12FrameSynthesizer& synthesizer,
    const std::string& label) {
    const HRESULT result = synthesizer.wait_for_previous_submission(kTestGateMs);
    require(
        operation_succeeded(result),
        label + " failed with HRESULT " +
            std::to_string(static_cast<std::int32_t>(result)));
}

[[nodiscard]] D3D12_HEAP_PROPERTIES heap_properties(D3D12_HEAP_TYPE type) noexcept {
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = type;
    properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    properties.CreationNodeMask = 1;
    properties.VisibleNodeMask = 1;
    return properties;
}

[[nodiscard]] D3D12_RESOURCE_BARRIER transition_barrier(
    ID3D12Resource* resource,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

[[nodiscard]] bool same_description(
    const D3D12_RESOURCE_DESC& left,
    const D3D12_RESOURCE_DESC& right) noexcept {
    return left.Dimension == right.Dimension &&
           left.Alignment == right.Alignment &&
           left.Width == right.Width &&
           left.Height == right.Height &&
           left.DepthOrArraySize == right.DepthOrArraySize &&
           left.MipLevels == right.MipLevels &&
           left.Format == right.Format &&
           left.SampleDesc.Count == right.SampleDesc.Count &&
           left.SampleDesc.Quality == right.SampleDesc.Quality &&
           left.Layout == right.Layout &&
           left.Flags == right.Flags;
}

class D3D12WarpFixture final {
public:
    explicit D3D12WarpFixture(bool use_nvidia_hardware = false) {
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debug_.GetAddressOf())))) {
            debug_->EnableDebugLayer();
            debug_enabled_ = true;
        }

        UINT factory_flags = debug_enabled_ ? DXGI_CREATE_FACTORY_DEBUG : 0;
        HRESULT factory_result =
            CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(factory_.GetAddressOf()));
        if (FAILED(factory_result) && factory_flags != 0) {
            factory_.Reset();
            factory_flags = 0;
            factory_result =
                CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(factory_.GetAddressOf()));
        }
        require_hresult(factory_result, "CreateDXGIFactory2");

        if (use_nvidia_hardware) {
            for (UINT index = 0;; ++index) {
                ComPtr<IDXGIAdapter1> candidate;
                const HRESULT enumeration = factory_->EnumAdapterByGpuPreference(
                    index,
                    DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                    IID_PPV_ARGS(candidate.GetAddressOf()));
                if (enumeration == DXGI_ERROR_NOT_FOUND) {
                    break;
                }
                require_hresult(
                    enumeration,
                    "IDXGIFactory6::EnumAdapterByGpuPreference");
                DXGI_ADAPTER_DESC1 description{};
                require_hresult(candidate->GetDesc1(&description), "IDXGIAdapter1::GetDesc1");
                if (description.VendorId == 0x10deU &&
                    (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
                    adapter_ = candidate;
                    break;
                }
            }
            require(adapter_ != nullptr, "no NVIDIA hardware adapter found");
        } else {
            require_hresult(
                factory_->EnumWarpAdapter(IID_PPV_ARGS(adapter_.GetAddressOf())),
                "IDXGIFactory::EnumWarpAdapter");
        }
        require_hresult(
            D3D12CreateDevice(
                adapter_.Get(),
                use_nvidia_hardware
                    ? D3D_FEATURE_LEVEL_12_0
                    : D3D_FEATURE_LEVEL_11_0,
                IID_PPV_ARGS(device_.GetAddressOf())),
            use_nvidia_hardware
                ? "D3D12CreateDevice(NVIDIA)"
                : "D3D12CreateDevice(WARP)");

        D3D12_COMMAND_QUEUE_DESC queue_description{};
        queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queue_description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        queue_description.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        queue_description.NodeMask = 0;
        require_hresult(
            device_->CreateCommandQueue(
                &queue_description,
                IID_PPV_ARGS(queue_.GetAddressOf())),
            "ID3D12Device::CreateCommandQueue");
        require_hresult(
            device_->CreateFence(
                0,
                D3D12_FENCE_FLAG_NONE,
                IID_PPV_ARGS(fence_.GetAddressOf())),
            "ID3D12Device::CreateFence");

        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(fence_event_ != nullptr, "CreateEventW failed");

        if (debug_enabled_) {
            (void)device_.As(&info_queue_);
            if (info_queue_ != nullptr) {
                info_queue_->ClearStoredMessages();
            }
        }
    }

    ~D3D12WarpFixture() {
        if (fence_event_ != nullptr) {
            CloseHandle(fence_event_);
        }
    }

    D3D12WarpFixture(const D3D12WarpFixture&) = delete;
    D3D12WarpFixture& operator=(const D3D12WarpFixture&) = delete;

    [[nodiscard]] ID3D12Device* device() const noexcept {
        return device_.Get();
    }

    [[nodiscard]] ID3D12CommandQueue* queue() const noexcept {
        return queue_.Get();
    }

    template <typename Recorder>
    void execute_and_wait(Recorder&& recorder) {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command_list;
        require_hresult(
            device_->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(allocator.GetAddressOf())),
            "ID3D12Device::CreateCommandAllocator");
        require_hresult(
            device_->CreateCommandList(
                0,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                allocator.Get(),
                nullptr,
                IID_PPV_ARGS(command_list.GetAddressOf())),
            "ID3D12Device::CreateCommandList");

        recorder(command_list.Get());
        require_hresult(command_list->Close(), "ID3D12GraphicsCommandList::Close");
        ID3D12CommandList* command_lists[] = {command_list.Get()};
        queue_->ExecuteCommandLists(1, command_lists);

        const std::uint64_t fence_value = next_fence_value_++;
        require_hresult(queue_->Signal(fence_.Get(), fence_value), "ID3D12CommandQueue::Signal");
        wait_for_fence(fence_.Get(), fence_value);
    }

    // DCS Control (0233): every list queued so far run, on the test's bound.
    void drain_queue(DWORD timeout_milliseconds) {
        const std::uint64_t fence_value = next_fence_value_++;
        require_hresult(queue_->Signal(fence_.Get(), fence_value), "ID3D12CommandQueue::Signal(drain)");
        wait_for_fence(fence_.Get(), fence_value, timeout_milliseconds);
    }

    void wait_for_fence(ID3D12Fence* fence, std::uint64_t value, DWORD timeout_milliseconds = 10'000) {
        require(fence != nullptr, "cannot wait on a null fence");
        const std::uint64_t completed = fence->GetCompletedValue();
        require(
            completed != std::numeric_limits<std::uint64_t>::max(),
            "D3D12 fence reports device removal");
        if (completed >= value) {
            return;
        }

        require_hresult(
            fence->SetEventOnCompletion(value, fence_event_),
            "ID3D12Fence::SetEventOnCompletion");
        require(
            WaitForSingleObject(fence_event_, timeout_milliseconds) == WAIT_OBJECT_0,
            "timed out waiting for WARP command completion");
        require(
            fence->GetCompletedValue() >= value,
            "D3D12 fence event fired before the requested value completed");
    }

    void require_no_debug_errors() const {
        if (!debug_enabled_ || info_queue_ == nullptr) {
            return;
        }

        const std::uint64_t message_count =
            info_queue_->GetNumStoredMessagesAllowedByRetrievalFilter();
        // DCS Control (0068): the resources the documented draw reported (their
        // "of resource (0x...:" text); see below.
        std::vector<std::string> documented_resources;
        const auto resource_of = [](std::string_view text) {
            const std::size_t at = text.find("of resource (");
            const std::size_t end = at == std::string_view::npos ? at : text.find(':', at);
            return end == std::string_view::npos ? std::string() : std::string(text.substr(at, end - at));
        };
        for (std::uint64_t index = 0; index < message_count; ++index) {
            SIZE_T message_size = 0;
            require_hresult(
                info_queue_->GetMessage(index, nullptr, &message_size),
                "ID3D12InfoQueue::GetMessage(size)");
            std::vector<std::byte> storage(message_size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            require_hresult(
                info_queue_->GetMessage(index, message, &message_size),
                "ID3D12InfoQueue::GetMessage");
            // DCS Control (0068): under XRFG_TEST_PARALLEL_EYES the private
            // queue draws into the synthetic destinations while they rest in
            // COMMON, the undefined behaviour d3d12_frame_synthesizer.cpp
            // documents (an explicit COMMON -> RENDER_TARGET pair cost a third
            // of the frame rate; NVIDIA tolerates it; the path is NVIDIA-only
            // and off unless [ofxr] parallel_eye_synthesis). The debug layer
            // reports exactly that as INVALID_SUBRESOURCE_STATE for a render
            // target; it only shows on a PC with Windows' Graphics Tools
            // installed. That message is expected there, and with it the one
            // its consequence raises: the layer then tracks that resource as
            // RENDER_TARGET, so the next barrier from COMMON (the state the
            // destination really rests in) reads as BEFORE_AFTER_MISMATCH -
            // for those same resources only. Every other error still fails.
            const std::string_view description =
                message->pDescription == nullptr ? std::string_view() : std::string_view(message->pDescription);
            const bool documented_parallel_rt =
                parallel_eyes_expected_ &&
                message->ID == D3D12_MESSAGE_ID_INVALID_SUBRESOURCE_STATE &&
                description.find("render target") != std::string_view::npos;
            if (documented_parallel_rt && !resource_of(description).empty()) {
                documented_resources.push_back(resource_of(description));
            }
            const bool documented_consequence =
                parallel_eyes_expected_ &&
                message->ID == D3D12_MESSAGE_ID_RESOURCE_BARRIER_BEFORE_AFTER_MISMATCH &&
                description.find("Before state (0x0: D3D12_RESOURCE_STATE_[COMMON|PRESENT])") != std::string_view::npos &&
                description.find("(0x4: D3D12_RESOURCE_STATE_RENDER_TARGET)") != std::string_view::npos &&
                std::find(documented_resources.begin(), documented_resources.end(), resource_of(description)) !=
                    documented_resources.end();
            if ((message->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                 message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) &&
                !documented_parallel_rt && !documented_consequence) {
                fail(std::string("D3D12 debug-layer error (id ") + std::to_string(static_cast<int>(message->ID)) + "): " +
                     (message->pDescription == nullptr ? "<no description>"
                                                       : message->pDescription));
            }
        }
    }

private:
    ComPtr<ID3D12Debug> debug_;
    ComPtr<IDXGIFactory6> factory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    ComPtr<ID3D12InfoQueue> info_queue_;
    HANDLE fence_event_{};
    std::uint64_t next_fence_value_{1};
    bool debug_enabled_{};
    // DCS Control (0068): see require_no_debug_errors.
    // Foveated layers: the benches that draw the same way (run_eye_swapchains
    // and run_layer_swapchains: destinations resting in COMMON on a synthesis
    // queue) expect the same message. XRFG_TEST_PARALLEL_EYES_BENCH was left
    // out, so on a PC with the debug layer installed that bench failed on it
    // ("Resource state ... invalid for use as a render target", list 'OFXR
    // NVIDIA Synthesis') at every size.
    bool parallel_eyes_expected_{GetEnvironmentVariableA("XRFG_TEST_PARALLEL_EYES", nullptr, 0) != 0 ||
        GetEnvironmentVariableA("XRFG_TEST_PARALLEL_EYES_BENCH", nullptr, 0) != 0 ||
        GetEnvironmentVariableA("XRFG_TEST_FOVEATED_BENCH", nullptr, 0) != 0 ||
        GetEnvironmentVariableA("XRFG_TEST_STEREO_LAYERS_BENCH", nullptr, 0) != 0}; // 0235
};

// DCS Control (0104): the format test textures are made in (kFormat; a test
// that views them sRGB, as a periphery swapchain is, makes them typeless).
DXGI_FORMAT g_test_texture_format = kFormat;

[[nodiscard]] D3D12_RESOURCE_DESC stereo_texture_description(
    UINT width = kWidth,
    UINT height = kHeight) noexcept {
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Alignment = 0;
    description.Width = width;
    description.Height = height;
    description.DepthOrArraySize = static_cast<UINT16>(kEyeCount);
    description.MipLevels = 1;
    description.Format = g_test_texture_format; // DCS Control (0104)
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;
    description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    description.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    return description;
}

[[nodiscard]] ComPtr<ID3D12Resource> create_source_texture(
    D3D12WarpFixture& fixture,
    UINT width = kWidth,
    UINT height = kHeight,
    // The layer's private swapchains rest in COMMON when the synthesis runs
    // on a queue of its own, because that is the state D3D12 wants at a queue
    // ownership transfer. A destination created in any other state would not
    // match the first barrier those command lists record.
    D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_RENDER_TARGET) {
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC description = stereo_texture_description(width, height);
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(
            &properties,
            D3D12_HEAP_FLAG_NONE,
            &description,
            initial_state,
            nullptr,
            IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(source texture)");
    return texture;
}

[[nodiscard]] ComPtr<ID3D12Resource> create_buffer(
    D3D12WarpFixture& fixture,
    D3D12_HEAP_TYPE heap_type,
    std::uint64_t size,
    D3D12_RESOURCE_STATES initial_state);

[[nodiscard]] ComPtr<ID3D12Resource> create_single_slice_texture(
    D3D12WarpFixture& fixture,
    UINT width,
    UINT height) {
    D3D12_RESOURCE_DESC description = stereo_texture_description(width, height);
    description.DepthOrArraySize = 1;
    const D3D12_HEAP_PROPERTIES properties =
        heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(
            &properties,
            D3D12_HEAP_FLAG_NONE,
            &description,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            nullptr,
            IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(single-slice texture)");
    return texture;
}

void clear_double_wide_pattern(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    UINT half_width,
    UINT height) {
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_description.NumDescriptors = 1;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    require_hresult(
        fixture.device()->CreateDescriptorHeap(
            &heap_description,
            IID_PPV_ARGS(rtv_heap.GetAddressOf())),
        "ID3D12Device::CreateDescriptorHeap(double-wide RTV)");

    D3D12_RENDER_TARGET_VIEW_DESC rtv_description{};
    rtv_description.Format = kFormat;
    rtv_description.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    rtv_description.Texture2DArray.MipSlice = 0;
    rtv_description.Texture2DArray.FirstArraySlice = 0;
    rtv_description.Texture2DArray.ArraySize = 1;
    fixture.device()->CreateRenderTargetView(
        texture,
        &rtv_description,
        rtv_heap->GetCPUDescriptorHandleForHeapStart());

    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        constexpr FLOAT kLeftColor[4] = {1.0F, 0.0F, 0.0F, 1.0F};
        constexpr FLOAT kRightColor[4] = {0.0F, 0.0F, 1.0F, 1.0F};
        const D3D12_RECT left_rect{
            0, 0, static_cast<LONG>(half_width), static_cast<LONG>(height)};
        const D3D12_RECT right_rect{
            static_cast<LONG>(half_width),
            0,
            static_cast<LONG>(half_width * 2U),
            static_cast<LONG>(height)};
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv =
            rtv_heap->GetCPUDescriptorHandleForHeapStart();
        command_list->ClearRenderTargetView(rtv, kLeftColor, 1, &left_rect);
        command_list->ClearRenderTargetView(rtv, kRightColor, 1, &right_rect);
    });
}

[[nodiscard]] std::vector<std::uint8_t> readback_single_slice(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    D3D12_RESOURCE_STATES initial_state) {
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    require(
        description.DepthOrArraySize == 1 &&
            description.Width <= std::numeric_limits<UINT>::max(),
        "single-slice readback texture shape is unsupported");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT row_count = 0;
    UINT64 row_size = 0;
    UINT64 total_size = 0;
    fixture.device()->GetCopyableFootprints(
        &description,
        0,
        1,
        0,
        &layout,
        &row_count,
        &row_size,
        &total_size);
    require(total_size != 0, "single-slice readback layout is empty");
    ComPtr<ID3D12Resource> readback = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_READBACK,
        total_size,
        D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        const D3D12_RESOURCE_BARRIER to_copy = transition_barrier(
            texture, initial_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        command_list->ResourceBarrier(1, &to_copy);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = layout;
        command_list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        const D3D12_RESOURCE_BARRIER restore = transition_barrier(
            texture, D3D12_RESOURCE_STATE_COPY_SOURCE, initial_state);
        command_list->ResourceBarrier(1, &restore);
    });

    const UINT width = static_cast<UINT>(description.Width);
    const UINT height = description.Height;
    require(
        row_count == height && row_size == width * kBytesPerPixel,
        "single-slice readback layout is unexpected");
    std::vector<std::uint8_t> output(
        static_cast<std::size_t>(width) * height * kBytesPerPixel);
    void* mapped = nullptr;
    const D3D12_RANGE read_range{0, static_cast<SIZE_T>(total_size)};
    require_hresult(
        readback->Map(0, &read_range, &mapped),
        "ID3D12Resource::Map(single-slice readback)");
    const auto* bytes = static_cast<const std::byte*>(mapped);
    for (UINT y = 0; y < height; ++y) {
        std::memcpy(
            output.data() + static_cast<std::size_t>(y) * width * kBytesPerPixel,
            bytes + layout.Offset +
                static_cast<std::size_t>(y) * layout.Footprint.RowPitch,
            static_cast<std::size_t>(row_size));
    }
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
    return output;
}

[[nodiscard]] ComPtr<ID3D12Resource> create_depth_source_texture(
    D3D12WarpFixture& fixture,
    D3D12_RESOURCE_FLAGS additional_flags = D3D12_RESOURCE_FLAG_NONE) {
    D3D12_RESOURCE_DESC description = stereo_texture_description();
    description.Format = kDepthFormat;
    description.Flags = static_cast<D3D12_RESOURCE_FLAGS>(
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | additional_flags);

    D3D12_CLEAR_VALUE clear_value{};
    clear_value.Format = kDepthFormat;
    clear_value.DepthStencil.Depth = 1.0F;
    clear_value.DepthStencil.Stencil = 0;

    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(
            &properties,
            D3D12_HEAP_FLAG_NONE,
            &description,
            D3D12_RESOURCE_STATE_DEPTH_WRITE,
            &clear_value,
            IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(depth source texture)");
    return texture;
}

[[nodiscard]] ComPtr<ID3D12Resource> create_buffer(
    D3D12WarpFixture& fixture,
    D3D12_HEAP_TYPE heap_type,
    std::uint64_t size,
    D3D12_RESOURCE_STATES initial_state) {
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    description.Alignment = 0;
    description.Width = size;
    description.Height = 1;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.Format = DXGI_FORMAT_UNKNOWN;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;
    description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    description.Flags = D3D12_RESOURCE_FLAG_NONE;

    const D3D12_HEAP_PROPERTIES properties = heap_properties(heap_type);
    ComPtr<ID3D12Resource> buffer;
    require_hresult(
        fixture.device()->CreateCommittedResource(
            &properties,
            D3D12_HEAP_FLAG_NONE,
            &description,
            initial_state,
            nullptr,
            IID_PPV_ARGS(buffer.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(buffer)");
    return buffer;
}

[[nodiscard]] StereoPattern make_pattern(std::uint8_t seed) {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = pattern[eye];
        bytes.resize(static_cast<std::size_t>(kWidth) * kHeight * kBytesPerPixel);
        for (UINT y = 0; y < kHeight; ++y) {
            for (UINT x = 0; x < kWidth; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * kWidth + x) * kBytesPerPixel;
                bytes[offset + 0] = static_cast<std::uint8_t>(seed + eye * 37U + x * 11U + y * 3U);
                bytes[offset + 1] = static_cast<std::uint8_t>(seed + eye * 19U + x * 5U + y * 17U);
                bytes[offset + 2] = static_cast<std::uint8_t>(seed + eye * 53U + x * 7U + y * 13U);
                bytes[offset + 3] = static_cast<std::uint8_t>(255U - eye * 7U - x - y);
            }
        }
    }
    return pattern;
}

[[nodiscard]] ReprojectionViews make_reprojection_views(float yaw_radians = 0.0F) {
    ReprojectionViews views{};
    const float half_yaw = yaw_radians * 0.5F;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        views[eye].pose.orientation.y = std::sin(half_yaw);
        views[eye].pose.orientation.w = std::cos(half_yaw);
        views[eye].pose.position.x = eye == 0 ? -0.032F : 0.032F;
        views[eye].fov.angle_left = eye == 0 ? -0.7853981633974483F
                                             : -0.7504915783575616F;
        views[eye].fov.angle_right = eye == 0 ? 0.7504915783575616F
                                              : 0.7853981633974483F;
        views[eye].fov.angle_up = eye == 0 ? 0.6108652381980153F
                                           : 0.5934119456780721F;
        views[eye].fov.angle_down = eye == 0 ? -0.5934119456780721F
                                             : -0.6108652381980153F;
    }
    return views;
}

[[nodiscard]] StereoPattern make_solid_pattern(
    const std::array<RgbaBytes, kEyeCount>& colors) {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = pattern[eye];
        bytes.resize(static_cast<std::size_t>(kWidth) * kHeight * kBytesPerPixel);
        for (std::size_t offset = 0; offset < bytes.size(); offset += kBytesPerPixel) {
            std::copy(colors[eye].begin(), colors[eye].end(), bytes.begin() + offset);
        }
    }
    return pattern;
}

[[nodiscard]] StereoPattern midpoint_pattern(
    const StereoPattern& previous,
    const StereoPattern& current) {
    StereoPattern midpoint;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(
            previous[eye].size() == current[eye].size(),
            "cannot compute a midpoint for differently sized stereo patterns");
        midpoint[eye].resize(previous[eye].size());
        for (std::size_t index = 0; index < previous[eye].size(); ++index) {
            midpoint[eye][index] = static_cast<std::uint8_t>(
                (static_cast<std::uint16_t>(previous[eye][index]) +
                 static_cast<std::uint16_t>(current[eye][index])) /
                2U);
        }
    }
    return midpoint;
}

[[nodiscard]] RgbaBytes motion_texel(UINT x, UINT y, UINT eye) noexcept {
    const float xf = static_cast<float>(x);
    const float yf = static_cast<float>(y);
    const float eye_phase = static_cast<float>(eye) * 0.7F;
    const auto channel = [](float value) noexcept {
        return static_cast<std::uint8_t>(std::lround(
            std::clamp(value, 0.0F, 255.0F)));
    };
    return {
        channel(128.0F + 82.0F * std::sin(xf * 0.061F + eye_phase) +
                31.0F * std::cos(yf * 0.093F)),
        channel(126.0F + 76.0F * std::sin((xf + yf) * 0.047F + eye_phase) +
                34.0F * std::cos((xf - yf) * 0.037F)),
        channel(124.0F + 69.0F * std::cos(xf * 0.041F - eye_phase) +
                41.0F * std::sin(yf * 0.071F)),
        255,
    };
}

[[nodiscard]] StereoPattern translated_motion_pattern(
    UINT width,
    UINT height,
    const std::array<int, kEyeCount>& translations) {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = pattern[eye];
        bytes.resize(
            static_cast<std::size_t>(width) * height * kBytesPerPixel,
            0);
        for (std::size_t offset = 3; offset < bytes.size(); offset += kBytesPerPixel) {
            bytes[offset] = 255;
        }
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const int target_x = static_cast<int>(x) + translations[eye];
                if (target_x < 0 || target_x >= static_cast<int>(width)) {
                    continue;
                }
                const RgbaBytes texel = motion_texel(x, y, eye);
                const std::size_t destination =
                    (static_cast<std::size_t>(y) * width +
                     static_cast<std::size_t>(target_x)) *
                    kBytesPerPixel;
                std::copy(texel.begin(), texel.end(), bytes.begin() + destination);
            }
        }
    }
    return pattern;
}

[[nodiscard]] xrfg::Vec3 cross_product(
    const xrfg::Vec3& left,
    const xrfg::Vec3& right) noexcept {
    return {
        left.y * right.z - left.z * right.y,
        left.z * right.x - left.x * right.z,
        left.x * right.y - left.y * right.x,
    };
}

[[nodiscard]] xrfg::Vec3 rotate_vector(
    const xrfg::Quaternion& quaternion,
    const xrfg::Vec3& input) noexcept {
    const xrfg::Vec3 axis{quaternion.x, quaternion.y, quaternion.z};
    const xrfg::Vec3 inner = cross_product(axis, input);
    const xrfg::Vec3 adjusted{
        inner.x + quaternion.w * input.x,
        inner.y + quaternion.w * input.y,
        inner.z + quaternion.w * input.z,
    };
    const xrfg::Vec3 outer = cross_product(axis, adjusted);
    return {
        input.x + 2.0F * outer.x,
        input.y + 2.0F * outer.y,
        input.z + 2.0F * outer.z,
    };
}

[[nodiscard]] std::uint8_t direction_channel(float value) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 255.0F)));
}

[[nodiscard]] StereoPattern ray_direction_pattern(
    UINT width,
    UINT height,
    const ReprojectionViews& views) {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = pattern[eye];
        bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        const auto& view = views[eye];
        const float left = std::tan(view.fov.angle_left);
        const float right = std::tan(view.fov.angle_right);
        const float top = std::tan(view.fov.angle_up);
        const float bottom = std::tan(view.fov.angle_down);
        const xrfg::D3D12ImageRect rect =
            view.image_rect.width == 0 && view.image_rect.height == 0
                ? xrfg::D3D12ImageRect{0, 0, width, height}
                : view.image_rect;
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                if (x < rect.offset_x || y < rect.offset_y ||
                    x >= rect.offset_x + rect.width ||
                    y >= rect.offset_y + rect.height) {
                    bytes[offset + 0] = 0;
                    bytes[offset + 1] = 0;
                    bytes[offset + 2] = 0;
                    bytes[offset + 3] = 255;
                    continue;
                }
                const float u =
                    (static_cast<float>(x - rect.offset_x) + 0.5F) /
                    static_cast<float>(rect.width);
                const float v =
                    (static_cast<float>(y - rect.offset_y) + 0.5F) /
                    static_cast<float>(rect.height);
                const float tangent_x = left + (right - left) * u;
                const float tangent_y = top + (bottom - top) * v;
                const xrfg::Vec3 world_ray = rotate_vector(
                    view.pose.orientation,
                    {tangent_x, tangent_y, -1.0F});
                const float azimuth = std::atan2(world_ray.x, -world_ray.z);
                const float elevation = std::atan2(
                    world_ray.y,
                    std::sqrt(world_ray.x * world_ray.x +
                              world_ray.z * world_ray.z));
                const float red =
                    127.5F + 74.0F * std::sin(azimuth * 7.0F + elevation * 2.0F) +
                    31.0F * std::cos(azimuth * 3.0F - elevation * 5.0F);
                const float green =
                    127.5F + 69.0F * std::cos(azimuth * 5.0F + elevation * 4.0F) +
                    27.0F * std::sin(azimuth * 11.0F - elevation * 2.0F);
                const float blue =
                    127.5F + 71.0F * std::sin(azimuth * 9.0F - elevation * 3.0F) +
                    29.0F * std::cos(azimuth * 4.0F + elevation * 6.0F);
                bytes[offset + 0] = direction_channel(red);
                bytes[offset + 1] = direction_channel(green);
                bytes[offset + 2] = direction_channel(blue);
                bytes[offset + 3] = 255;
            }
        }
    }
    return pattern;
}

[[nodiscard]] bool target_pixel_maps_to_source(
    const xrfg::D3D12ReprojectionView& source,
    const xrfg::D3D12ReprojectionView& target,
    UINT width,
    UINT height,
    UINT x,
    UINT y,
    float* mapped_x = nullptr,
    float* mapped_y = nullptr) noexcept {
    const xrfg::D3D12ImageRect source_rect =
        source.image_rect.width == 0 && source.image_rect.height == 0
            ? xrfg::D3D12ImageRect{0, 0, width, height}
            : source.image_rect;
    const xrfg::D3D12ImageRect target_rect =
        target.image_rect.width == 0 && target.image_rect.height == 0
            ? xrfg::D3D12ImageRect{0, 0, width, height}
            : target.image_rect;
    if (x < target_rect.offset_x || y < target_rect.offset_y ||
        x >= target_rect.offset_x + target_rect.width ||
        y >= target_rect.offset_y + target_rect.height) {
        return false;
    }
    const float u =
        (static_cast<float>(x - target_rect.offset_x) + 0.5F) /
        static_cast<float>(target_rect.width);
    const float v =
        (static_cast<float>(y - target_rect.offset_y) + 0.5F) /
        static_cast<float>(target_rect.height);
    const float target_x = std::tan(target.fov.angle_left) +
                           (std::tan(target.fov.angle_right) -
                            std::tan(target.fov.angle_left)) *
                               u;
    const float target_y = std::tan(target.fov.angle_up) +
                           (std::tan(target.fov.angle_down) -
                            std::tan(target.fov.angle_up)) *
                               v;
    const xrfg::Vec3 world_ray = rotate_vector(
        target.pose.orientation,
        {target_x, target_y, -1.0F});
    const xrfg::Quaternion inverse_source{
        -source.pose.orientation.x,
        -source.pose.orientation.y,
        -source.pose.orientation.z,
        source.pose.orientation.w,
    };
    const xrfg::Vec3 source_ray = rotate_vector(inverse_source, world_ray);
    if (source_ray.z >= -1.0e-5F) {
        return false;
    }
    const float tangent_x = source_ray.x / -source_ray.z;
    const float tangent_y = source_ray.y / -source_ray.z;
    const float left = std::tan(source.fov.angle_left);
    const float right = std::tan(source.fov.angle_right);
    const float top = std::tan(source.fov.angle_up);
    const float bottom = std::tan(source.fov.angle_down);
    const float source_u = (tangent_x - left) / (right - left);
    const float source_v = (tangent_y - top) / (bottom - top);
    const float source_x = static_cast<float>(source_rect.offset_x) +
                           source_u * static_cast<float>(source_rect.width) -
                           0.5F;
    const float source_y = static_cast<float>(source_rect.offset_y) +
                           source_v * static_cast<float>(source_rect.height) -
                           0.5F;
    if (mapped_x != nullptr) {
        *mapped_x = source_x;
    }
    if (mapped_y != nullptr) {
        *mapped_y = source_y;
    }
    return source_x >= static_cast<float>(source_rect.offset_x) - 0.5F &&
           source_y >= static_cast<float>(source_rect.offset_y) - 0.5F &&
           source_x <= static_cast<float>(source_rect.offset_x + source_rect.width) - 0.5F &&
           source_y <= static_cast<float>(source_rect.offset_y + source_rect.height) - 0.5F;
}

[[nodiscard]] double mean_absolute_rgb_error_rect(
    const StereoPattern& actual,
    const StereoPattern& expected,
    UINT texture_width,
    UINT eye,
    const xrfg::D3D12ImageRect& rect,
    UINT margin) {
    require(
        eye < kEyeCount && margin * 2U < rect.width &&
            margin * 2U < rect.height &&
            actual[eye].size() == expected[eye].size(),
        "invalid viewport MAE input");
    double total = 0.0;
    std::size_t sample_count = 0;
    for (UINT y = rect.offset_y + margin;
         y + margin < rect.offset_y + rect.height;
         ++y) {
        for (UINT x = rect.offset_x + margin;
             x + margin < rect.offset_x + rect.width;
             ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * texture_width + x) *
                kBytesPerPixel;
            for (UINT channel = 0; channel < 3; ++channel) {
                total += std::abs(
                    static_cast<int>(actual[eye][offset + channel]) -
                    static_cast<int>(expected[eye][offset + channel]));
                ++sample_count;
            }
        }
    }
    require(sample_count != 0, "viewport MAE has no samples");
    return total / static_cast<double>(sample_count);
}

[[nodiscard]] double mean_absolute_rgb_error(
    const StereoPattern& actual,
    const StereoPattern& expected,
    UINT width,
    UINT height,
    UINT eye,
    UINT margin) {
    require(
        eye < kEyeCount && margin * 2U < width && margin * 2U < height &&
            actual[eye].size() == expected[eye].size(),
        "invalid stereo MAE input");
    double total = 0.0;
    std::size_t sample_count = 0;
    for (UINT y = margin; y + margin < height; ++y) {
        for (UINT x = margin; x + margin < width; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
            for (UINT channel = 0; channel < 3; ++channel) {
                total += std::abs(
                    static_cast<int>(actual[eye][offset + channel]) -
                    static_cast<int>(expected[eye][offset + channel]));
                ++sample_count;
            }
        }
    }
    require(sample_count != 0, "stereo MAE has no samples");
    return total / static_cast<double>(sample_count);
}

void get_copy_layouts(
    ID3D12Device* device,
    const D3D12_RESOURCE_DESC& description,
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount>* layouts,
    std::array<UINT, kEyeCount>* row_counts,
    std::array<UINT64, kEyeCount>* row_sizes,
    UINT64* total_size) {
    device->GetCopyableFootprints(
        &description,
        0,
        kEyeCount,
        0,
        layouts->data(),
        row_counts->data(),
        row_sizes->data(),
        total_size);
    require(*total_size > 0, "GetCopyableFootprints returned an empty layout");
}

void upload_pattern(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    const StereoPattern& pattern,
    // DCS VR Control (0008): a simultaneous-access texture rests in COMMON
    // and needs no barrier around the copy.
    bool simultaneous_access = false) {
    require(texture != nullptr, "upload target is null");
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount> layouts{};
    std::array<UINT, kEyeCount> row_counts{};
    std::array<UINT64, kEyeCount> row_sizes{};
    UINT64 total_size = 0;
    get_copy_layouts(
        fixture.device(),
        description,
        &layouts,
        &row_counts,
        &row_sizes,
        &total_size);

    ComPtr<ID3D12Resource> upload = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_UPLOAD,
        total_size,
        D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped_memory = nullptr;
    const D3D12_RANGE no_read{0, 0};
    require_hresult(upload->Map(0, &no_read, &mapped_memory), "ID3D12Resource::Map(upload)");
    auto* mapped_bytes = static_cast<std::byte*>(mapped_memory);
    const UINT width = static_cast<UINT>(description.Width);
    const UINT height = description.Height;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(row_counts[eye] == height, "unexpected upload row count");
        require(
            row_sizes[eye] == static_cast<UINT64>(width) * kBytesPerPixel,
            "unexpected upload row size");
        require(
            pattern[eye].size() ==
                static_cast<std::size_t>(width) * height * kBytesPerPixel,
            "upload pattern dimensions do not match the texture");
        for (UINT y = 0; y < height; ++y) {
            std::byte* destination =
                mapped_bytes + layouts[eye].Offset +
                static_cast<std::size_t>(y) * layouts[eye].Footprint.RowPitch;
            const std::uint8_t* source =
                pattern[eye].data() +
                static_cast<std::size_t>(y) * width * kBytesPerPixel;
            std::memcpy(destination, source, static_cast<std::size_t>(row_sizes[eye]));
        }
    }
    upload->Unmap(0, nullptr);

    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        const D3D12_RESOURCE_BARRIER to_copy_destination = transition_barrier(
            texture,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_DEST);
        if (!simultaneous_access) {
            command_list->ResourceBarrier(1, &to_copy_destination);
        }
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = layouts[eye];

            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = texture;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = eye;
            command_list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
        const D3D12_RESOURCE_BARRIER to_render_target = transition_barrier(
            texture,
            D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (!simultaneous_access) {
            command_list->ResourceBarrier(1, &to_render_target);
        }
    });
}

template <typename MotionForPixel>
[[nodiscard]] ComPtr<ID3D12Resource> create_and_upload_game_motion_field(
    D3D12WarpFixture& fixture,
    UINT width,
    UINT height,
    MotionForPixel&& motion_for_pixel) {
    D3D12_RESOURCE_DESC description = stereo_texture_description(width, height);
    description.Format = DXGI_FORMAT_R32G32_FLOAT;
    description.Flags = D3D12_RESOURCE_FLAG_NONE;
    const D3D12_HEAP_PROPERTIES properties =
        heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(
            &properties,
            D3D12_HEAP_FLAG_NONE,
            &description,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(game motion)");

    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount> layouts{};
    std::array<UINT, kEyeCount> row_counts{};
    std::array<UINT64, kEyeCount> row_sizes{};
    UINT64 total_size = 0;
    get_copy_layouts(
        fixture.device(),
        description,
        &layouts,
        &row_counts,
        &row_sizes,
        &total_size);
    ComPtr<ID3D12Resource> upload = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_UPLOAD,
        total_size,
        D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped_memory = nullptr;
    const D3D12_RANGE no_read{0, 0};
    require_hresult(
        upload->Map(0, &no_read, &mapped_memory),
        "ID3D12Resource::Map(game motion upload)");
    auto* mapped_bytes = static_cast<std::byte*>(mapped_memory);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(row_counts[eye] == height, "unexpected game-motion row count");
        require(
            row_sizes[eye] == static_cast<UINT64>(width) * sizeof(float) * 2U,
            "unexpected game-motion row size");
        for (UINT y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<float*>(
                mapped_bytes + layouts[eye].Offset +
                static_cast<std::size_t>(y) * layouts[eye].Footprint.RowPitch);
            for (UINT x = 0; x < width; ++x) {
                const auto motion = motion_for_pixel(eye, x, y);
                row[x * 2U] = motion[0];
                row[x * 2U + 1U] = motion[1];
            }
        }
    }
    upload->Unmap(0, nullptr);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = layouts[eye];
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = texture.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = eye;
            command_list->CopyTextureRegion(
                &destination, 0, 0, 0, &source, nullptr);
        }
        const D3D12_RESOURCE_BARRIER ready = transition_barrier(
            texture.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        command_list->ResourceBarrier(1, &ready);
    });
    return texture;
}

[[nodiscard]] ComPtr<ID3D12Resource> create_and_upload_game_motion(
    D3D12WarpFixture& fixture,
    UINT width,
    UINT height,
    const std::array<float, kEyeCount>& horizontal_motion) {
    return create_and_upload_game_motion_field(
        fixture,
        width,
        height,
        [&](UINT eye, UINT, UINT) {
            return std::array<float, 2>{horizontal_motion[eye], 0.0F};
        });
}

[[nodiscard]] StereoPattern readback_pattern(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    D3D12_RESOURCE_STATES initial_state) {
    require(texture != nullptr, "readback source is null");
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    require(
        description.Width <= std::numeric_limits<UINT>::max() &&
            description.DepthOrArraySize == kEyeCount,
        "readback texture shape is unsupported");
    const UINT width = static_cast<UINT>(description.Width);
    const UINT height = description.Height;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount> layouts{};
    std::array<UINT, kEyeCount> row_counts{};
    std::array<UINT64, kEyeCount> row_sizes{};
    UINT64 total_size = 0;
    get_copy_layouts(
        fixture.device(),
        description,
        &layouts,
        &row_counts,
        &row_sizes,
        &total_size);

    ComPtr<ID3D12Resource> readback = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_READBACK,
        total_size,
        D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        const D3D12_RESOURCE_BARRIER to_copy_source = transition_barrier(
            texture,
            initial_state,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        command_list->ResourceBarrier(1, &to_copy_source);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = eye;

            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = layouts[eye];
            command_list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
        const D3D12_RESOURCE_BARRIER restore_state = transition_barrier(
            texture,
            D3D12_RESOURCE_STATE_COPY_SOURCE,
            initial_state);
        command_list->ResourceBarrier(1, &restore_state);
    });

    StereoPattern result;
    void* mapped_memory = nullptr;
    const D3D12_RANGE read_range{0, static_cast<SIZE_T>(total_size)};
    require_hresult(
        readback->Map(0, &read_range, &mapped_memory),
        "ID3D12Resource::Map(pattern readback)");
    const auto* mapped_bytes = static_cast<const std::byte*>(mapped_memory);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(
            row_counts[eye] == height &&
                row_sizes[eye] == static_cast<UINT64>(width) * kBytesPerPixel,
            "unexpected pattern readback layout");
        result[eye].resize(
            static_cast<std::size_t>(width) * height * kBytesPerPixel);
        for (UINT y = 0; y < height; ++y) {
            const std::byte* source =
                mapped_bytes + layouts[eye].Offset +
                static_cast<std::size_t>(y) * layouts[eye].Footprint.RowPitch;
            std::uint8_t* destination =
                result[eye].data() +
                static_cast<std::size_t>(y) * width * kBytesPerPixel;
            std::memcpy(destination, source, static_cast<std::size_t>(row_sizes[eye]));
        }
    }
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
    return result;
}

void require_readback_matches(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    const StereoPattern& expected,
    const char* label,
    D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON) {
    require(texture != nullptr, std::string(label) + " resource is null");
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount> layouts{};
    std::array<UINT, kEyeCount> row_counts{};
    std::array<UINT64, kEyeCount> row_sizes{};
    UINT64 total_size = 0;
    get_copy_layouts(
        fixture.device(),
        description,
        &layouts,
        &row_counts,
        &row_sizes,
        &total_size);

    ComPtr<ID3D12Resource> readback = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_READBACK,
        total_size,
        D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        const D3D12_RESOURCE_BARRIER to_copy_source = transition_barrier(
            texture,
            initial_state,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        command_list->ResourceBarrier(1, &to_copy_source);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = eye;

            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = layouts[eye];
            command_list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
        const D3D12_RESOURCE_BARRIER restore_state = transition_barrier(
            texture,
            D3D12_RESOURCE_STATE_COPY_SOURCE,
            initial_state);
        command_list->ResourceBarrier(1, &restore_state);
    });

    void* mapped_memory = nullptr;
    const D3D12_RANGE read_range{0, static_cast<SIZE_T>(total_size)};
    require_hresult(
        readback->Map(0, &read_range, &mapped_memory),
        "ID3D12Resource::Map(readback)");
    const auto* mapped_bytes = static_cast<const std::byte*>(mapped_memory);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (UINT y = 0; y < kHeight; ++y) {
            const std::byte* actual =
                mapped_bytes + layouts[eye].Offset +
                static_cast<std::size_t>(y) * layouts[eye].Footprint.RowPitch;
            const std::uint8_t* wanted =
                expected[eye].data() +
                static_cast<std::size_t>(y) * kWidth * kBytesPerPixel;
            if (std::memcmp(actual, wanted, static_cast<std::size_t>(row_sizes[eye])) != 0) {
                std::size_t first_difference = 0;
                while (first_difference < row_sizes[eye] &&
                       actual[first_difference] ==
                           static_cast<std::byte>(wanted[first_difference])) {
                    ++first_difference;
                }
                const unsigned actual_value = first_difference < row_sizes[eye]
                    ? std::to_integer<unsigned>(actual[first_difference])
                    : 0U;
                const unsigned wanted_value = first_difference < row_sizes[eye]
                    ? wanted[first_difference]
                    : 0U;
                readback->Unmap(0, nullptr);
                fail(std::string(label) + " pixel mismatch at eye " +
                     std::to_string(eye) + ", row " + std::to_string(y) +
                     ", byte " + std::to_string(first_difference) +
                     ": actual=" + std::to_string(actual_value) +
                     " expected=" + std::to_string(wanted_value));
            }
        }
    }
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
}

void require_source_is_render_target(
    D3D12WarpFixture& fixture,
    ID3D12Resource* source) {
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_description.NumDescriptors = 1;
    heap_description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    require_hresult(
        fixture.device()->CreateDescriptorHeap(
            &heap_description,
            IID_PPV_ARGS(rtv_heap.GetAddressOf())),
        "ID3D12Device::CreateDescriptorHeap(RTV)");

    D3D12_RENDER_TARGET_VIEW_DESC rtv_description{};
    rtv_description.Format = kFormat;
    rtv_description.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    rtv_description.Texture2DArray.MipSlice = 0;
    rtv_description.Texture2DArray.FirstArraySlice = 0;
    rtv_description.Texture2DArray.ArraySize = kEyeCount;
    rtv_description.Texture2DArray.PlaneSlice = 0;
    fixture.device()->CreateRenderTargetView(
        source,
        &rtv_description,
        rtv_heap->GetCPUDescriptorHandleForHeapStart());

    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        constexpr FLOAT clear_color[4] = {0.125F, 0.25F, 0.5F, 1.0F};
        command_list->ClearRenderTargetView(
            rtv_heap->GetCPUDescriptorHandleForHeapStart(),
            clear_color,
            0,
            nullptr);
    });
}

void clear_depth_slices(
    D3D12WarpFixture& fixture,
    ID3D12Resource* source,
    const std::array<float, kEyeCount>& depths) {
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    heap_description.NumDescriptors = kEyeCount;
    heap_description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    require_hresult(
        fixture.device()->CreateDescriptorHeap(
            &heap_description,
            IID_PPV_ARGS(dsv_heap.GetAddressOf())),
        "ID3D12Device::CreateDescriptorHeap(DSV)");

    const UINT descriptor_size =
        fixture.device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    const D3D12_CPU_DESCRIPTOR_HANDLE first_handle =
        dsv_heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_description{};
        dsv_description.Format = kDepthFormat;
        dsv_description.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        dsv_description.Flags = D3D12_DSV_FLAG_NONE;
        dsv_description.Texture2DArray.MipSlice = 0;
        dsv_description.Texture2DArray.FirstArraySlice = eye;
        dsv_description.Texture2DArray.ArraySize = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE handle = first_handle;
        handle.ptr += static_cast<SIZE_T>(eye) * descriptor_size;
        fixture.device()->CreateDepthStencilView(source, &dsv_description, handle);
    }

    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = first_handle;
            handle.ptr += static_cast<SIZE_T>(eye) * descriptor_size;
            command_list->ClearDepthStencilView(
                handle,
                D3D12_CLEAR_FLAG_DEPTH,
                depths[eye],
                0,
                0,
                nullptr);
        }
    });
}

void require_depth_readback_matches(
    D3D12WarpFixture& fixture,
    ID3D12Resource* texture,
    const std::array<float, kEyeCount>& expected,
    D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON) {
    require(texture != nullptr, "depth history resource is null");
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, kEyeCount> layouts{};
    std::array<UINT, kEyeCount> row_counts{};
    std::array<UINT64, kEyeCount> row_sizes{};
    UINT64 total_size = 0;
    get_copy_layouts(
        fixture.device(),
        description,
        &layouts,
        &row_counts,
        &row_sizes,
        &total_size);

    ComPtr<ID3D12Resource> readback = create_buffer(
        fixture,
        D3D12_HEAP_TYPE_READBACK,
        total_size,
        D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        const D3D12_RESOURCE_BARRIER to_copy_source = transition_barrier(
            texture,
            initial_state,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        command_list->ResourceBarrier(1, &to_copy_source);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = eye;

            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = layouts[eye];
            command_list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
        const D3D12_RESOURCE_BARRIER restore_state = transition_barrier(
            texture,
            D3D12_RESOURCE_STATE_COPY_SOURCE,
            initial_state);
        command_list->ResourceBarrier(1, &restore_state);
    });

    void* mapped_memory = nullptr;
    const D3D12_RANGE read_range{0, static_cast<SIZE_T>(total_size)};
    require_hresult(
        readback->Map(0, &read_range, &mapped_memory),
        "ID3D12Resource::Map(depth readback)");
    const auto* mapped_bytes = static_cast<const std::byte*>(mapped_memory);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(row_counts[eye] == kHeight, "unexpected depth readback row count");
        require(
            row_sizes[eye] == static_cast<UINT64>(kWidth) * sizeof(float),
            "unexpected depth readback row size");
        for (UINT y = 0; y < kHeight; ++y) {
            const std::byte* row =
                mapped_bytes + layouts[eye].Offset +
                static_cast<std::size_t>(y) * layouts[eye].Footprint.RowPitch;
            for (UINT x = 0; x < kWidth; ++x) {
                float actual = 0.0F;
                std::memcpy(&actual, row + static_cast<std::size_t>(x) * sizeof(float), sizeof(actual));
                if (std::fabs(actual - expected[eye]) > 1.0e-6F) {
                    readback->Unmap(0, nullptr);
                    fail(
                        "depth pixel mismatch at eye " + std::to_string(eye) +
                        ", x " + std::to_string(x) + ", y " + std::to_string(y));
                }
            }
        }
    }
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
}

struct CaptureResources {
    ComPtr<ID3D12Resource> resource;
    ComPtr<ID3D12Fence> fence;
    xrfg::D3D12HistoryConsumerLease lease{};
};

[[nodiscard]] CaptureResources acquire_capture_for_inspection(
    xrfg::D3D12SwapchainHistory& history,
    const xrfg::D3D12HistoryCaptureTicket& ticket) {
    ID3D12Resource* raw_resource = nullptr;
    ID3D12Fence* raw_fence = nullptr;
    xrfg::D3D12HistoryConsumerLease lease{};
    require(
        operation_succeeded(history.acquire_consumer(
            ticket,
            &lease,
            &raw_resource,
            &raw_fence)),
        "acquire_consumer rejected a current ticket");
    require(raw_resource != nullptr, "acquire_consumer returned a null texture");
    require(raw_fence != nullptr, "acquire_consumer returned a null fence");

    CaptureResources resources;
    resources.resource.Attach(raw_resource);
    resources.fence.Attach(raw_fence);
    resources.lease = lease;
    return resources;
}

void retire_completed_inspection(
    D3D12WarpFixture& fixture,
    xrfg::D3D12SwapchainHistory& history,
    const CaptureResources& resources) {
    ComPtr<ID3D12Fence> completed_fence;
    require_hresult(
        fixture.device()->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(completed_fence.GetAddressOf())),
        "ID3D12Device::CreateFence(completed consumer)");
    require_hresult(
        completed_fence->Signal(1),
        "ID3D12Fence::Signal(completed consumer)");
    require(
        operation_succeeded(history.retire_consumer(resources.lease, completed_fence.Get(), 1)),
        "completed consumer lease retirement failed");
}

void require_private_resource_shape(
    ID3D12Resource* source,
    ID3D12Resource* history_resource) {
    require(source != nullptr && history_resource != nullptr, "cannot compare null resources");
    require(source != history_resource, "history aliases an application swapchain image");
    require(
        same_description(source->GetDesc(), history_resource->GetDesc()),
        "private history texture description does not match the source");

    D3D12_HEAP_PROPERTIES properties{};
    D3D12_HEAP_FLAGS flags{};
    require_hresult(
        history_resource->GetHeapProperties(&properties, &flags),
        "ID3D12Resource::GetHeapProperties(history)");
    require(properties.Type == D3D12_HEAP_TYPE_DEFAULT, "history texture is not on a DEFAULT heap");
    constexpr D3D12_HEAP_FLAGS kExternallyVisibleHeapFlags =
        D3D12_HEAP_FLAG_SHARED |
        D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER |
        D3D12_HEAP_FLAG_HARDWARE_PROTECTED;
    require(
        (flags & kExternallyVisibleHeapFlags) == D3D12_HEAP_FLAG_NONE,
        "history texture is shared, cross-adapter, or hardware-protected");
}

void test_stereo_capture_ring(D3D12WarpFixture& fixture) {
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(),
        sources[1].Get(),
        sources[2].Get(),
    };

    xrfg::D3D12SwapchainHistory history;
    require(
        operation_succeeded(history.initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "D3D12SwapchainHistory::initialize failed");
    require(history.initialized(), "history did not report initialized state");
    require(xrfg::D3D12SwapchainHistory::kSlotCount == 3, "history ring is not three slots");

    const StereoPattern pattern_a = make_pattern(11);
    const StereoPattern pattern_b = make_pattern(73);
    const StereoPattern pattern_c = make_pattern(149);

    upload_pattern(fixture, sources[2].Get(), pattern_a);
    xrfg::D3D12HistoryCaptureTicket ticket_a{};
    require(
        operation_succeeded(history.capture(2, &ticket_a)),
        "capture A failed");
    require(
        ticket_a.serial == 1 && ticket_a.slot == 0 && ticket_a.source_index == 2 &&
            ticket_a.fence_value != 0,
        "capture A ticket is incorrect");
    require(operation_succeeded(history.commit(ticket_a)), "commit A failed");
    CaptureResources capture_a = acquire_capture_for_inspection(history, ticket_a);
    fixture.wait_for_fence(capture_a.fence.Get(), ticket_a.fence_value);
    require_private_resource_shape(sources[2].Get(), capture_a.resource.Get());
    require_readback_matches(fixture, capture_a.resource.Get(), pattern_a, "capture A");
    retire_completed_inspection(fixture, history, capture_a);

    upload_pattern(fixture, sources[0].Get(), pattern_b);
    xrfg::D3D12HistoryCaptureTicket ticket_b{};
    require(
        operation_succeeded(history.capture(0, &ticket_b)),
        "capture B failed");
    require(
        ticket_b.serial == 2 && ticket_b.slot == 1 && ticket_b.source_index == 0 &&
            ticket_b.fence_value > ticket_a.fence_value,
        "capture B ticket is incorrect");
    require(operation_succeeded(history.commit(ticket_b)), "commit B failed");
    CaptureResources capture_b = acquire_capture_for_inspection(history, ticket_b);
    fixture.wait_for_fence(capture_b.fence.Get(), ticket_b.fence_value);
    require(capture_a.resource.Get() != capture_b.resource.Get(), "A and B use the same history slot");
    require_private_resource_shape(sources[0].Get(), capture_b.resource.Get());
    require_readback_matches(fixture, capture_b.resource.Get(), pattern_b, "capture B");
    retire_completed_inspection(fixture, history, capture_b);
    CaptureResources capture_a_after_b = acquire_capture_for_inspection(history, ticket_a);
    fixture.wait_for_fence(capture_a_after_b.fence.Get(), ticket_a.fence_value);
    require_readback_matches(
        fixture,
        capture_a_after_b.resource.Get(),
        pattern_a,
        "capture A after B");
    retire_completed_inspection(fixture, history, capture_a_after_b);

    const StereoPattern discarded_pattern = make_pattern(103);
    upload_pattern(fixture, sources[1].Get(), discarded_pattern);
    xrfg::D3D12HistoryCaptureTicket discarded_ticket{};
    require(
        operation_succeeded(history.capture(1, &discarded_ticket)),
        "discard candidate capture failed");
    require(
        discarded_ticket.serial == 3 && discarded_ticket.slot == 2 &&
            discarded_ticket.source_index == 1 &&
            discarded_ticket.fence_value > ticket_b.fence_value,
        "discard candidate ticket is incorrect");
    history.discard(discarded_ticket);

    xrfg::D3D12HistoryConsumerLease discarded_lease{};
    ID3D12Resource* discarded_resource = nullptr;
    ID3D12Fence* discarded_fence = nullptr;
    require(
        !operation_succeeded(history.acquire_consumer(
            discarded_ticket,
            &discarded_lease,
            &discarded_resource,
            &discarded_fence)),
        "discarded ticket remained valid");
    require(
        discarded_resource == nullptr && discarded_fence == nullptr,
        "discarded ticket returned COM objects");
    require(
        operation_succeeded(history.wait_for_idle()),
        "discarded capture did not drain");

    upload_pattern(fixture, sources[2].Get(), pattern_c);
    xrfg::D3D12HistoryCaptureTicket ticket_c{};
    require(
        operation_succeeded(history.capture(2, &ticket_c)),
        "capture C failed");
    require(
        ticket_c.serial == 3 && ticket_c.slot == 2 && ticket_c.source_index == 2 &&
            ticket_c.fence_value > discarded_ticket.fence_value,
        "capture C ticket is incorrect");
    require(
        ticket_c.serial == discarded_ticket.serial && ticket_c.slot == discarded_ticket.slot,
        "capture after discard did not reuse the same serial and slot");
    require(operation_succeeded(history.commit(ticket_c)), "commit C failed");
    CaptureResources capture_c = acquire_capture_for_inspection(history, ticket_c);
    fixture.wait_for_fence(capture_c.fence.Get(), ticket_c.fence_value);
    require(
        capture_c.resource.Get() != capture_a.resource.Get() &&
            capture_c.resource.Get() != capture_b.resource.Get(),
        "capture C did not use the independent third history slot");
    require_readback_matches(fixture, capture_c.resource.Get(), pattern_c, "capture C");
    retire_completed_inspection(fixture, history, capture_c);
    CaptureResources capture_b_after_c = acquire_capture_for_inspection(history, ticket_b);
    fixture.wait_for_fence(capture_b_after_c.fence.Get(), ticket_b.fence_value);
    require_readback_matches(
        fixture,
        capture_b_after_c.resource.Get(),
        pattern_b,
        "capture B after C");
    retire_completed_inspection(fixture, history, capture_b_after_c);
    CaptureResources capture_a_after_c = acquire_capture_for_inspection(history, ticket_a);
    fixture.wait_for_fence(capture_a_after_c.fence.Get(), ticket_a.fence_value);
    require_readback_matches(
        fixture,
        capture_a_after_c.resource.Get(),
        pattern_a,
        "capture A retained across the third slot");
    retire_completed_inspection(fixture, history, capture_a_after_c);

    const HRESULT reinitialize_result = history.initialize(
        fixture.device(),
        fixture.queue(),
        std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    require(FAILED(reinitialize_result), "second initialize unexpectedly succeeded");
    CaptureResources capture_b_after_reinitialize =
        acquire_capture_for_inspection(history, ticket_b);
    CaptureResources capture_c_after_reinitialize =
        acquire_capture_for_inspection(history, ticket_c);
    require(
        capture_b_after_reinitialize.resource.Get() == capture_b.resource.Get() &&
            capture_c_after_reinitialize.resource.Get() == capture_c.resource.Get(),
        "failed reinitialize invalidated or replaced committed captures");
    history.cancel_consumer(capture_b_after_reinitialize.lease);
    history.cancel_consumer(capture_c_after_reinitialize.lease);

    require(operation_succeeded(history.invalidate()), "history invalidate failed");
    for (const auto& invalidated_ticket : {ticket_b, ticket_c}) {
        xrfg::D3D12HistoryConsumerLease invalidated_lease{};
        ID3D12Resource* invalidated_resource = nullptr;
        ID3D12Fence* invalidated_fence = nullptr;
        require(
            !operation_succeeded(history.acquire_consumer(
                invalidated_ticket,
                &invalidated_lease,
                &invalidated_resource,
                &invalidated_fence)),
            "invalidate left an old committed ticket resolvable");
        require(
            invalidated_resource == nullptr && invalidated_fence == nullptr,
            "invalidated ticket returned COM objects");
    }

    const StereoPattern pattern_d = make_pattern(181);
    upload_pattern(fixture, sources[1].Get(), pattern_d);
    xrfg::D3D12HistoryCaptureTicket ticket_d{};
    require(
        operation_succeeded(history.capture(1, &ticket_d)),
        "capture after invalidate failed");
    require(
        ticket_d.serial > ticket_c.serial && ticket_d.serial == 4 &&
            ticket_d.slot == 0 && ticket_d.source_index == 1 &&
            ticket_d.fence_value > ticket_c.fence_value,
        "capture after invalidate reset serial/fence identity");
    require(
        operation_succeeded(history.commit(ticket_d)),
        "capture after invalidate commit failed");
    CaptureResources capture_d = acquire_capture_for_inspection(history, ticket_d);
    fixture.wait_for_fence(capture_d.fence.Get(), ticket_d.fence_value);
    require_readback_matches(fixture, capture_d.resource.Get(), pattern_d, "capture D after invalidate");
    retire_completed_inspection(fixture, history, capture_d);

    xrfg::D3D12HistoryConsumerLease stale_lease{};
    ID3D12Resource* stale_resource = nullptr;
    ID3D12Fence* stale_fence = nullptr;
    require(
        !operation_succeeded(history.acquire_consumer(
            ticket_a,
            &stale_lease,
            &stale_resource,
            &stale_fence)),
        "overwritten capture A ticket remained valid");
    require(
        stale_resource == nullptr && stale_fence == nullptr,
        "rejected stale ticket returned COM objects");

    require_source_is_render_target(fixture, sources[1].Get());
    require(operation_succeeded(history.wait_for_idle()), "history wait_for_idle failed");
}

void test_capture_is_async_and_consumer_fence_blocks_reuse(D3D12WarpFixture& fixture) {
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(),
        sources[1].Get(),
        sources[2].Get(),
    };
    const StereoPattern pattern = make_pattern(211);
    upload_pattern(fixture, sources[0].Get(), pattern);

    xrfg::D3D12SwapchainHistory history;
    require(
        operation_succeeded(history.initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "gate history initialization failed");

    ComPtr<ID3D12Fence> gate;
    require_hresult(
        fixture.device()->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(gate.GetAddressOf())),
        "ID3D12Device::CreateFence(gate)");
    require_hresult(fixture.queue()->Wait(gate.Get(), 1), "ID3D12CommandQueue::Wait(gate)");

    struct CaptureOutcome {
        HRESULT result{E_FAIL};
        xrfg::D3D12HistoryCaptureTicket ticket{};
    };
    std::promise<void> capture_entered;
    std::future<void> entered = capture_entered.get_future();
    std::future<CaptureOutcome> capture = std::async(
        std::launch::async,
        [&history, promise = std::move(capture_entered)]() mutable {
            promise.set_value();
            CaptureOutcome outcome{};
            outcome.result = history.capture(0, &outcome.ticket);
            return outcome;
        });
    require(
        entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
        "capture worker did not start");

    const bool returned_while_gpu_blocked =
        capture.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready;
    if (!returned_while_gpu_blocked) {
        require_hresult(gate->Signal(1), "ID3D12Fence::Signal(gate cleanup)");
        fail("capture blocked the CPU on its producer fence");
    }

    const CaptureOutcome outcome = capture.get();
    require(operation_succeeded(outcome.result), "asynchronous gated capture failed");
    require(operation_succeeded(history.commit(outcome.ticket)), "gated capture commit failed");

    xrfg::D3D12HistoryConsumerLease lease{};
    ID3D12Resource* raw_resource = nullptr;
    ID3D12Fence* raw_producer_fence = nullptr;
    require(
        operation_succeeded(history.acquire_consumer(
            outcome.ticket,
            &lease,
            &raw_resource,
            &raw_producer_fence)),
        "failed to acquire the asynchronous history consumer");
    ComPtr<ID3D12Resource> leased_resource;
    ComPtr<ID3D12Fence> producer_fence;
    leased_resource.Attach(raw_resource);
    producer_fence.Attach(raw_producer_fence);
    require(
        producer_fence->GetCompletedValue() < outcome.ticket.fence_value,
        "capture producer fence completed before the gated assertion");

    ComPtr<ID3D12Fence> consumer_completion;
    require_hresult(
        fixture.device()->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(consumer_completion.GetAddressOf())),
        "ID3D12Device::CreateFence(consumer completion)");
    require(
        operation_succeeded(history.retire_consumer(lease, consumer_completion.Get(), 1)),
        "consumer lease retirement failed");

    xrfg::D3D12HistoryCaptureTicket ticket_b{};
    require(
        operation_succeeded(history.capture(1, &ticket_b)) &&
            operation_succeeded(history.commit(ticket_b)),
        "the independent second ring slot did not accept an asynchronous capture");

    xrfg::D3D12HistoryCaptureTicket ticket_c{};
    require(
        operation_succeeded(history.capture(2, &ticket_c)) &&
            operation_succeeded(history.commit(ticket_c)),
        "the independent third ring slot did not accept an asynchronous capture");
    require(
        ticket_c.serial == 3 && ticket_c.slot == 2,
        "third asynchronous capture did not preserve rolling chronology");

    xrfg::D3D12HistoryCaptureTicket blocked_ticket{};
    require(
        history.capture(0, &blocked_ticket) == HRESULT_FROM_WIN32(ERROR_BUSY) &&
            blocked_ticket.serial == 0,
        "history overwrote a slot protected by an incomplete consumer fence");

    require_hresult(gate->Signal(1), "ID3D12Fence::Signal(gate)");
    fixture.wait_for_fence(producer_fence.Get(), ticket_c.fence_value);
    require(
        history.capture(0, &blocked_ticket) == HRESULT_FROM_WIN32(ERROR_BUSY),
        "producer completion bypassed the independent consumer fence");

    require_hresult(
        consumer_completion->Signal(1),
        "ID3D12Fence::Signal(consumer completion)");
    xrfg::D3D12HistoryCaptureTicket ticket_d{};
    require(
        operation_succeeded(history.capture(0, &ticket_d)) &&
            operation_succeeded(history.commit(ticket_d)),
        "history slot did not become reusable after consumer completion");
    require(
        ticket_d.slot == outcome.ticket.slot && ticket_d.serial == 4,
        "history did not preserve chronological ring identity after lease retirement");
    require(operation_succeeded(history.wait_for_idle()), "asynchronous history drain failed");
    require_source_is_render_target(fixture, sources[0].Get());
}

// DCS Control (0264): pending_consumer names the slot's unfinished read by its
// own fence, changes nothing, and answers S_OK whenever a wait would not help.
void test_pending_consumer(D3D12WarpFixture& fixture) {
    const ComPtr<ID3D12Resource> source = create_source_texture(fixture);
    ID3D12Resource* const source_pointer = source.Get();
    xrfg::D3D12SwapchainHistory history;
    require(operation_succeeded(history.initialize(fixture.device(), fixture.queue(),
            std::span<ID3D12Resource* const>(&source_pointer, 1), D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "pending read: history initialization failed");
    xrfg::D3D12HistoryCaptureTicket ticket{};
    require(operation_succeeded(history.capture(0, &ticket)) && operation_succeeded(history.commit(ticket)),
        "pending read: capture failed");
    const auto pending = [&history](const xrfg::D3D12HistoryCaptureTicket& asked, ID3D12Fence* expected,
                             std::uint64_t expected_value) {
        ComPtr<ID3D12Fence> fence;
        std::uint64_t value = 0;
        const HRESULT result = history.pending_consumer(asked, fence.GetAddressOf(), &value);
        return result == (expected != nullptr ? S_FALSE : S_OK) && fence.Get() == expected &&
            value == expected_value;
    };
    require(pending(ticket, nullptr, 0), "pending read: one before the first");
    const CaptureResources held = acquire_capture_for_inspection(history, ticket);
    require(pending(ticket, nullptr, 0), "pending read: a lease still out is not one");

    ComPtr<ID3D12Fence> read;
    require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE,
        IID_PPV_ARGS(read.GetAddressOf())), "ID3D12Device::CreateFence(read)");
    require(operation_succeeded(history.retire_consumer(held.lease, read.Get(), 7)),
        "pending read: retirement failed");
    require(pending(ticket, read.Get(), 7) && pending(ticket, read.Get(), 7),
        "pending read: its fence and value, each time asked");
    xrfg::D3D12HistoryCaptureTicket other = ticket;
    ++other.serial;
    require(pending(other, nullptr, 0), "pending read: said of another capture");
    xrfg::D3D12HistoryConsumerLease lease{};
    ComPtr<ID3D12Resource> resource;
    ComPtr<ID3D12Fence> producer;
    require(history.acquire_consumer(ticket, &lease, resource.GetAddressOf(), producer.GetAddressOf()) ==
            HRESULT_FROM_WIN32(ERROR_BUSY),
        "pending read: asking let the slot be acquired");

    require_hresult(read->Signal(7), "ID3D12Fence::Signal(read)");
    require(pending(ticket, nullptr, 0), "pending read: still said once finished");
    const CaptureResources again = acquire_capture_for_inspection(history, ticket);
    history.cancel_consumer(again.lease);
    require(operation_succeeded(history.wait_for_idle()), "pending read: drain failed");
}

void test_depth_capture_path(D3D12WarpFixture& fixture) {
    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_depth_source_texture(fixture),
        create_depth_source_texture(fixture),
    };
    std::array<ID3D12Resource*, 2> source_pointers{
        sources[0].Get(),
        sources[1].Get(),
    };
    constexpr std::array<float, kEyeCount> kCapturedDepths{0.25F, 0.75F};
    clear_depth_slices(fixture, sources[1].Get(), kCapturedDepths);

    xrfg::D3D12SwapchainHistory history;
    require(
        operation_succeeded(history.initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_DEPTH_WRITE)),
        "depth history initialization failed");

    xrfg::D3D12HistoryCaptureTicket ticket{};
    require(
        operation_succeeded(history.capture(1, &ticket)),
        "depth capture failed");
    require(
        ticket.serial == 1 && ticket.slot == 0 && ticket.source_index == 1 &&
            ticket.fence_value != 0,
        "depth capture ticket is incorrect");
    require(operation_succeeded(history.commit(ticket)), "depth capture commit failed");

    CaptureResources capture = acquire_capture_for_inspection(history, ticket);
    fixture.wait_for_fence(capture.fence.Get(), ticket.fence_value);
    require_private_resource_shape(sources[1].Get(), capture.resource.Get());
    require_depth_readback_matches(fixture, capture.resource.Get(), kCapturedDepths);
    retire_completed_inspection(fixture, history, capture);

    // No transition is recorded here: the debug layer validates that capture restored
    // the OpenXR-required DEPTH_WRITE state before returning.
    constexpr std::array<float, kEyeCount> kPostCaptureDepths{0.5F, 0.625F};
    clear_depth_slices(fixture, sources[1].Get(), kPostCaptureDepths);
    require(
        operation_succeeded(history.wait_for_idle()),
        "depth history wait_for_idle failed");
}

void test_depth_private_history_allows_shader_resource_views(D3D12WarpFixture& fixture) {
    ComPtr<ID3D12Resource> source = create_depth_source_texture(
        fixture,
        D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    std::array<ID3D12Resource*, 1> source_pointers{source.Get()};
    require(
        (source->GetDesc().Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0,
        "DENY_SHADER_RESOURCE source fixture is missing its flag");

    constexpr std::array<float, kEyeCount> kDepths{0.375F, 0.875F};
    clear_depth_slices(fixture, source.Get(), kDepths);
    xrfg::D3D12SwapchainHistory history;
    require(
        operation_succeeded(history.initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_DEPTH_WRITE)),
        "DENY_SHADER_RESOURCE history initialization failed");

    xrfg::D3D12HistoryCaptureTicket ticket{};
    require(
        operation_succeeded(history.capture(0, &ticket)),
        "DENY_SHADER_RESOURCE capture failed");
    require(
        operation_succeeded(history.commit(ticket)),
        "DENY_SHADER_RESOURCE capture commit failed");
    CaptureResources capture = acquire_capture_for_inspection(history, ticket);
    fixture.wait_for_fence(capture.fence.Get(), ticket.fence_value);
    require(
        (capture.resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) == 0,
        "private history retained DENY_SHADER_RESOURCE");
    require(
        (capture.resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0,
        "private history lost depth-stencil compatibility");
    require_depth_readback_matches(fixture, capture.resource.Get(), kDepths);
    retire_completed_inspection(fixture, history, capture);
    constexpr std::array<float, kEyeCount> kPostCaptureDepths{0.125F, 0.625F};
    clear_depth_slices(fixture, source.Get(), kPostCaptureDepths);
    require(
        operation_succeeded(history.wait_for_idle()),
        "shader-readable history wait_for_idle failed");
}

// Synthesis on a queue of the layer's own, which is what the layer does for a
// native D3D12 application. The debug layer is on here, so a cross-queue
// ownership violation is reported rather than silently producing the wrong
// pixels - the failure this configuration actually had, where every timing
// record said the frame was generated, paced and complete and the runtime
// still displayed something else.
// DCS VR Control (0008): a history read in place - its sources are the slots
// (the D3D11 bridge's simultaneous-access shared textures, resting in
// COMMON) - gives the synthesizer exactly what a copying history does. The
// same three frames go through a copying history and an in-place one, each
// with its own synthesizer; every output must be byte for byte the same. And
// the in-place history's bookkeeping: a source a consumer holds is leased
// until the pair after it, the read-retired hook names each source once its
// reads are all queued, and a capture over a leased source is refused.
void test_in_place_history_matches_copies(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    const std::array<StereoPattern, 3> frames{
        translated_motion_pattern(kWidth, kHeight, {0, 0}),
        translated_motion_pattern(kWidth, kHeight, {6, 4}),
        translated_motion_pattern(kWidth, kHeight, {12, 8}),
    };
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC shared_description = stereo_texture_description();
    shared_description.Flags =
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
        D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;

    struct Run {
        std::array<ComPtr<ID3D12Resource>, 3> sources;
        std::array<ComPtr<ID3D12Resource>, 3> current;
        std::array<ComPtr<ID3D12Resource>, 2> synthetic;
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint32_t> retired;
    };
    std::array<Run, 2> runs; // 0: copying, 1: in place
    for (std::size_t run_index = 0; run_index < runs.size(); ++run_index) {
        Run& run = runs[run_index];
        const bool in_place = run_index == 1;
        for (std::size_t index = 0; index < run.sources.size(); ++index) {
            if (in_place) {
                require_hresult(
                    fixture.device()->CreateCommittedResource(
                        &properties,
                        D3D12_HEAP_FLAG_NONE,
                        &shared_description,
                        D3D12_RESOURCE_STATE_COMMON,
                        nullptr,
                        IID_PPV_ARGS(run.sources[index].GetAddressOf())),
                    "ID3D12Device::CreateCommittedResource(in-place source)");
            } else {
                run.sources[index] = create_source_texture(fixture);
            }
            upload_pattern(fixture, run.sources[index].Get(), frames[index], in_place);
        }
        for (auto& image : run.current) {
            image = create_source_texture(fixture);
        }
        for (auto& image : run.synthetic) {
            image = create_source_texture(fixture);
        }
        std::array<ID3D12Resource*, 3> source_pointers{
            run.sources[0].Get(), run.sources[1].Get(), run.sources[2].Get()};
        std::array<ID3D12Resource*, 3> current_pointers{
            run.current[0].Get(), run.current[1].Get(), run.current[2].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{
            run.synthetic[0].Get(), run.synthetic[1].Get()};
        run.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        const HRESULT initialized = in_place
            ? run.history->initialize_in_place(
                  fixture.device(), fixture.queue(),
                  std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                  D3D12_RESOURCE_STATE_COMMON)
            : run.history->initialize(
                  fixture.device(), fixture.queue(),
                  std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                  D3D12_RESOURCE_STATE_RENDER_TARGET);
        require(operation_succeeded(initialized), "in-place test: history initialization failed");
        require(run.history->in_place() == in_place, "in-place test: history mode");
        if (in_place) {
            run.history->set_read_retired_hook(
                [&run](std::uint32_t source, ID3D12Fence* fence, std::uint64_t value) {
                    require(fence != nullptr && value != 0,
                        "in-place test: the hook carries the reads' completion");
                    run.retired.push_back(source);
                });
        }
        run.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(
            operation_succeeded(run.synthesizer->initialize(
                fixture.device(),
                fixture.queue(),
                run.history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                kFormat,
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                backend)),
            "in-place test: synthesizer initialization failed");
    }

    const ReprojectionViews views = make_reprojection_views();
    for (std::size_t run_index = 0; run_index < runs.size(); ++run_index) {
        Run& run = runs[run_index];
        const bool in_place = run_index == 1;
        xrfg::D3D12HistoryCaptureTicket capture{};
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require(
            operation_succeeded(run.history->capture(0, &capture)) &&
                operation_succeeded(run.history->commit(capture)),
            "in-place test: capture A");
        require(!in_place || (capture.slot == 0 && capture.source_index == 0),
            "in-place test: an in-place ticket's slot is its source");
        require(operation_succeeded(run.synthesizer->submit_prime(capture, views, 0, &ticket)),
            "in-place test: prime");
        if (in_place) {
            require(run.history->source_leased(0) && !run.history->source_leased(1),
                "in-place test: the primed source is held for the next pair");
            xrfg::D3D12HistoryCaptureTicket refused{};
            require(run.history->capture(0, &refused) == HRESULT_FROM_WIN32(ERROR_BUSY),
                "in-place test: a held source is not captured over");
        }
        for (std::uint32_t frame = 1; frame < 3; ++frame) {
            require(
                operation_succeeded(run.history->capture(frame, &capture)) &&
                    operation_succeeded(run.history->commit(capture)),
                "in-place test: capture");
            require(
                operation_succeeded(run.synthesizer->submit_pair(
                    capture, views, views, frame - 1, frame, &ticket)),
                "in-place test: pair");
            if (in_place) {
                require(!run.history->source_leased(frame - 1) &&
                            run.history->source_leased(frame),
                    "in-place test: a pair lets go of its previous source");
                require(!run.retired.empty() && run.retired.back() == frame - 1,
                    "in-place test: the hook names the source let go of");
            }
        }
        require(operation_succeeded(run.synthesizer->wait_for_idle()),
            "in-place test: synthesis idle");
    }
    require(runs[1].retired.size() >= 2, "in-place test: the hook ran for each retired source");
    for (std::size_t index = 0; index < 3; ++index) {
        require(
            readback_pattern(fixture, runs[0].current[index].Get(),
                D3D12_RESOURCE_STATE_RENDER_TARGET) ==
                readback_pattern(fixture, runs[1].current[index].Get(),
                    D3D12_RESOURCE_STATE_RENDER_TARGET),
            "in-place test: a current output differs from the copying history's");
    }
    for (std::size_t index = 0; index < 2; ++index) {
        require(
            readback_pattern(fixture, runs[0].synthetic[index].Get(),
                D3D12_RESOURCE_STATE_RENDER_TARGET) ==
                readback_pattern(fixture, runs[1].synthetic[index].Get(),
                    D3D12_RESOURCE_STATE_RENDER_TARGET),
            "in-place test: a synthetic output differs from the copying history's");
    }
    // The second synthetic really is a blend of moving frames, not a trivial
    // copy, or the comparison above would prove little.
    require(runs[1].synthetic[1] != nullptr &&
                readback_pattern(fixture, runs[1].synthetic[1].Get(),
                    D3D12_RESOURCE_STATE_RENDER_TARGET) != frames[2],
        "in-place test: the synthetic is not simply the current frame");
    for (Run& run : runs) {
        require(operation_succeeded(run.synthesizer->retire_previous()),
            "in-place test: retire the rolling source");
        require(operation_succeeded(run.history->wait_for_idle()), "in-place test: history idle");
        run.synthesizer.reset();
    }
    std::cout << "in-place history matches the copying history byte for byte ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << ")\n";
}

[[nodiscard]] ComPtr<ID3D12Resource> create_shared_source(D3D12WarpFixture& fixture) {
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC description = stereo_texture_description();
    description.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    ComPtr<ID3D12Resource> texture;
    require_hresult(
        fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())),
        "ID3D12Device::CreateCommittedResource(shared source)");
    return texture;
}

// A source read in place comes round again while its last read is still on the GPU: the application's write of it
// waited for that read on the GPU, so the new read is given at once. The old read stays known until the new one is
// retired: a cancelled lease changes nothing for wait_for_idle.
void test_in_place_read_behind_an_unfinished_one(D3D12WarpFixture& fixture) {
    const ComPtr<ID3D12Resource> source = create_shared_source(fixture);
    ID3D12Resource* const source_pointer = source.Get();
    xrfg::D3D12SwapchainHistory history;
    require(operation_succeeded(history.initialize_in_place(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(&source_pointer, 1), D3D12_RESOURCE_STATE_COMMON)),
        "in-place order: history");
    ComPtr<ID3D12Fence> read;
    require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(read.GetAddressOf())),
        "ID3D12Device::CreateFence(in-place order)");
    xrfg::D3D12HistoryCaptureTicket ticket{};
    const auto take = [&] {
        require(operation_succeeded(history.capture(0, &ticket)) && operation_succeeded(history.commit(ticket)),
            "in-place order: capture");
    };
    take();
    CaptureResources held = acquire_capture_for_inspection(history, ticket);
    require(operation_succeeded(history.retire_consumer(held.lease, read.Get(), 7)), "in-place order: first read");
    take();
    ComPtr<ID3D12Fence> pending;
    std::uint64_t pending_value = 0;
    require(history.pending_consumer(ticket, pending.GetAddressOf(), &pending_value) == S_OK && pending == nullptr,
        "in-place order: nothing to wait for on the CPU");
    held = acquire_capture_for_inspection(history, ticket);
    history.cancel_consumer(held.lease);
    require(read->GetCompletedValue() == 0, "in-place order: the first read is still open");
    std::thread finish([&read] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        static_cast<void>(read->Signal(7));
    });
    const HRESULT idle = history.wait_for_idle();
    const std::uint64_t completed = read->GetCompletedValue();
    finish.join();
    require(operation_succeeded(idle) && completed == 7, "in-place order: idle waits for the first read");
    held = acquire_capture_for_inspection(history, ticket);
    require(operation_succeeded(history.retire_consumer(held.lease, read.Get(), 9)) &&
                operation_succeeded(read->Signal(9)) && operation_succeeded(history.wait_for_idle()),
        "in-place order: the new read takes the old one's place");
}

// The same with a GPU that is behind: DCS's writes, the reads and the pairs are all queued while the synthesis queue
// is held, on the waits the D3D11 bridge queues (the next write of a source waits for its last read, the pair for
// that write). Every pair is made at once and every picture is the one made with the GPU idle between the frames.
void test_in_place_history_on_a_slow_queue(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr std::uint32_t kRing = 3;
    constexpr std::uint32_t kFrames = 7; // a prime, then two rounds of three pairs
    std::array<ComPtr<ID3D12Resource>, kFrames> rendered;
    std::array<StereoPattern, kFrames> frames;
    for (std::uint32_t frame = 0; frame < kFrames; ++frame) {
        frames[frame] = translated_motion_pattern(kWidth, kHeight,
            {static_cast<int>(frame % 4U), static_cast<int>((frame * 2U) % 5U)});
        rendered[frame] = create_shared_source(fixture);
        upload_pattern(fixture, rendered[frame].Get(), frames[frame], true);
    }
    std::array<std::vector<StereoPattern>, 2> pictures; // 0: idle between the frames, 1: held
    std::uint32_t behind = 0;
    for (std::size_t run = 0; run < pictures.size(); ++run) {
        const bool slow = run == 1;
        D3D12_COMMAND_QUEUE_DESC queue_description{};
        queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queue_description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; // as the layer's
        ComPtr<ID3D12CommandQueue> queue;
        require_hresult(fixture.device()->CreateCommandQueue(&queue_description,
                            IID_PPV_ARGS(queue.GetAddressOf())),
            "slow queue: synthesis queue");
        std::array<ComPtr<ID3D12Resource>, kRing> sources, current, synthetic;
        std::array<ID3D12Resource*, kRing> source_pointers{}, current_pointers{}, synthetic_pointers{};
        for (std::uint32_t index = 0; index < kRing; ++index) {
            sources[index] = create_shared_source(fixture);
            current[index] = create_source_texture(fixture);
            synthetic[index] = create_source_texture(fixture);
            source_pointers[index] = sources[index].Get();
            current_pointers[index] = current[index].Get();
            synthetic_pointers[index] = synthetic[index].Get();
        }
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(history->initialize_in_place(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers), D3D12_RESOURCE_STATE_COMMON)),
            "slow queue: history");
        struct Read {
            ComPtr<ID3D12Fence> fence;
            std::uint64_t value{};
        };
        std::array<Read, kRing> last_read;
        history->set_read_retired_hook([&](std::uint32_t source, ID3D12Fence* fence, std::uint64_t value) {
            last_read[source].fence = fence;
            last_read[source].value = value;
        });
        xrfg::D3D12FrameSynthesizer synthesizer;
        require(operation_succeeded(synthesizer.initialize(fixture.device(), queue.Get(), history,
                    std::span<ID3D12Resource* const>(current_pointers),
                    std::span<ID3D12Resource* const>(synthetic_pointers), kFormat,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, backend)),
            "slow queue: synthesizer");
        const ReprojectionViews views = make_reprojection_views();
        ComPtr<ID3D12Fence> gate;
        require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gate.GetAddressOf())),
            "ID3D12Device::CreateFence(slow queue)");
        std::array<ComPtr<ID3D12CommandAllocator>, kFrames> allocators;
        std::array<ComPtr<ID3D12GraphicsCommandList>, kFrames> lists;
        xrfg::D3D12FrameSynthesisTicket ticket{};
        const auto land = [&] { // wait_for_idle would drop the frame the next pair starts from
            require(operation_succeeded(synthesizer.wait_for_previous_submission(10'000)), "slow queue: idle");
        };
        const auto show = [&](std::uint32_t frame) {
            const std::uint32_t source = frame % kRing;
            // The application's write of the source, as D3D11BridgeSwapchain::before_write queues it.
            const Read& read = last_read[source];
            const bool unfinished = read.fence != nullptr && read.fence->GetCompletedValue() < read.value;
            if (read.fence != nullptr) {
                require_hresult(fixture.queue()->Wait(read.fence.Get(), read.value), "slow queue: the write waits");
            }
            require_hresult(fixture.device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                IID_PPV_ARGS(allocators[frame].ReleaseAndGetAddressOf())),
                "slow queue: allocator");
            require_hresult(fixture.device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                allocators[frame].Get(), nullptr,
                                IID_PPV_ARGS(lists[frame].ReleaseAndGetAddressOf())),
                "slow queue: list");
            lists[frame]->CopyResource(sources[source].Get(), rendered[frame].Get());
            require_hresult(lists[frame]->Close(), "slow queue: close");
            ID3D12CommandList* const list = lists[frame].Get();
            fixture.queue()->ExecuteCommandLists(1, &list);
            xrfg::D3D12HistoryCaptureTicket capture{};
            require(operation_succeeded(history->capture(source, &capture)) &&
                        operation_succeeded(history->commit(capture)),
                "slow queue: capture");
            const HRESULT result = frame == 0
                ? synthesizer.submit_prime(capture, views, 0, &ticket)
                : synthesizer.submit_pair(capture, views, views, source, source, &ticket);
            if (slow && frame != 0) {
                require(gate->GetCompletedValue() < (frame + kRing - 1U) / kRing, "slow queue: the GPU is held");
                behind += unfinished ? 1U : 0U;
            }
            require(operation_succeeded(result),
                "slow queue: frame " + std::to_string(frame) + (slow ? " held" : "") +
                    (unfinished ? ", its source's last read unfinished," : "") + " was refused");
            if (!slow) {
                land();
            }
        };
        show(0);
        land();
        for (std::uint32_t round = 1; round <= (kFrames - 1U) / kRing; ++round) {
            if (slow) {
                require_hresult(queue->Wait(gate.Get(), round), "slow queue: hold");
            }
            for (std::uint32_t index = 0; index < kRing; ++index) {
                show((round - 1U) * kRing + 1U + index);
            }
            require_hresult(gate->Signal(round), "slow queue: release");
            land();
            for (std::uint32_t index = 0; index < kRing; ++index) {
                const std::uint32_t frame = (round - 1U) * kRing + 1U + index;
                pictures[run].push_back(readback_pattern(
                    fixture, current[frame % kRing].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET));
                require(pictures[run].back() == frames[frame], "slow queue: a real frame is not its own picture");
                pictures[run].push_back(readback_pattern(
                    fixture, synthetic[frame % kRing].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET));
            }
        }
        require(operation_succeeded(synthesizer.wait_for_idle()), "slow queue: the end");
    }
    require(behind == 2, "slow queue: the case did not come up once a round");
    require(pictures[0] == pictures[1], "slow queue: a picture differs from the one made without load");
    std::cout << "in-place history on a slow queue: " << behind << " pairs read behind an unfinished read, "
              << "every picture the same ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX") << ")\n";
}

// DCS Control (0278): `[ofxr] current_in_place`. A prime, two pairs and a pair of
// a repeated capture, once with current outputs of their own and once with the
// in-place sources as the current outputs: the synthetics are byte for byte the
// same, every source still holds the application's frame, and a hold keeps a
// source after synthesis let go of it, until it ends or is revoked.
void test_current_in_place(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    const std::array<StereoPattern, 3> frames{
        translated_motion_pattern(kWidth, kHeight, {0, 0}),
        translated_motion_pattern(kWidth, kHeight, {6, 4}),
        translated_motion_pattern(kWidth, kHeight, {12, 8}),
    };
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC shared = stereo_texture_description();
    shared.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    std::array<std::array<StereoPattern, 3>, 2> synthetics;
    for (std::size_t run = 0; run < 2; ++run) {
        const bool borrows = run == 1;
        std::array<ComPtr<ID3D12Resource>, 3> sources, current, synthetic;
        std::array<ID3D12Resource*, 3> source_pointers{}, current_pointers{}, synthetic_pointers{};
        for (std::size_t index = 0; index < 3; ++index) {
            require_hresult(
                fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &shared,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(sources[index].GetAddressOf())),
                "ID3D12Device::CreateCommittedResource(current in place)");
            upload_pattern(fixture, sources[index].Get(), frames[index], true);
            current[index] = create_source_texture(fixture);
            synthetic[index] = create_source_texture(fixture);
            source_pointers[index] = sources[index].Get();
            current_pointers[index] = borrows ? sources[index].Get() : current[index].Get();
            synthetic_pointers[index] = synthetic[index].Get();
        }
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(history->initialize_in_place(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers), D3D12_RESOURCE_STATE_COMMON)),
            "current in place: history");
        const auto slots = history->slot_resources();
        require(slots.size() == 3 && slots[2] == source_pointers[2], "current in place: the slots are the sources");
        std::vector<std::uint32_t> retired;
        history->set_read_retired_hook([&](std::uint32_t source, ID3D12Fence* fence, std::uint64_t value) {
            require(fence != nullptr && value != 0, "current in place: the hook carries a completion");
            retired.push_back(source);
        });
        xrfg::D3D12FrameSynthesizer synthesizer;
        require(operation_succeeded(synthesizer.initialize(fixture.device(), fixture.queue(), history,
                    std::span<ID3D12Resource* const>(current_pointers),
                    std::span<ID3D12Resource* const>(synthetic_pointers), kFormat,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, backend)),
            "current in place: synthesizer");
        if (borrows) {
            synthesizer.set_current_in_place();
        }
        const ReprojectionViews views = make_reprojection_views();
        xrfg::D3D12HistoryCaptureTicket capture{};
        xrfg::D3D12HistoryCaptureTicket first{};
        xrfg::D3D12FrameSynthesisTicket ticket{};
        const auto take = [&](std::uint32_t frame) {
            require(operation_succeeded(history->capture(frame, &capture)) &&
                        operation_succeeded(history->commit(capture)),
                "current in place: capture");
        };
        take(0);
        first = capture;
        require(operation_succeeded(synthesizer.submit_prime(capture, views, 0, &ticket)), "current in place: prime");
        const std::uint64_t hold = history->hold(first);
        require(hold != 0, "current in place: a captured slot can be held");
        if (borrows) {
            require(FAILED(synthesizer.submit_pair(capture, views, views, 0, 1, &ticket)),
                "current in place: another slot than the ticket's is refused");
        }
        for (std::uint32_t frame = 1; frame < 3; ++frame) {
            take(frame);
            require(operation_succeeded(synthesizer.submit_pair(capture, views, views, frame - 1, frame, &ticket)),
                "current in place: pair");
        }
        // Its outputs are the last pair's: busy until that is through.
        require(operation_succeeded(synthesizer.wait_for_previous_submission(2000)), "current in place: the last pair");
        require(operation_succeeded(synthesizer.submit_pair(capture, views, views, 2, 2, &ticket)),
            "current in place: a repeated capture");
        // The synthesis let go of source 0; the frame showing it has not.
        require(history->source_leased(0) && history->source_only_held(0) && !history->source_leased(1) &&
                    !history->source_only_held(2),
            "current in place: a held source stays leased");
        xrfg::D3D12HistoryCaptureTicket refused{};
        require(history->capture(0, &refused) == HRESULT_FROM_WIN32(ERROR_BUSY),
            "current in place: a held source is not captured over");
        bool revoked = true;
        if (borrows) {
            require(history->begin_hold_read(0, hold), "current in place: a read begins");
            require(!history->wait_or_revoke_holds(0, 1, &revoked) && !revoked,
                "current in place: nothing is taken from a read being queued");
            ComPtr<ID3D12Fence> fence;
            require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                IID_PPV_ARGS(fence.GetAddressOf())), "CreateFence(current in place)");
            require_hresult(fixture.queue()->Signal(fence.Get(), 7), "Signal(current in place)");
            retired.clear();
            history->end_hold(0, hold, true, fence.Get(), 7);
            require(retired == std::vector<std::uint32_t>{0}, "current in place: the hook hears of the read");
            require(history->wait_or_revoke_holds(0, 0, &revoked) && !revoked, "current in place: nothing left to revoke");
        } else {
            require(history->wait_or_revoke_holds(0, 1, &revoked) && revoked, "current in place: an idle hold is revoked");
            require(!history->begin_hold_read(0, hold), "current in place: a revoked hold is not read");
            history->end_hold(0, hold, false, nullptr, 0);
        }
        require(!history->source_leased(0), "current in place: the source is free again");
        require(operation_succeeded(synthesizer.wait_for_idle()), "current in place: idle");
        for (std::size_t index = 0; index < 3; ++index) {
            require(readback_pattern(fixture, sources[index].Get(), D3D12_RESOURCE_STATE_COMMON) == frames[index],
                "current in place: a source is no longer the application's frame");
            if (!borrows) {
                require(readback_pattern(fixture, current[index].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET) ==
                            frames[index],
                    "current in place: a copied current output is not the application's frame");
            }
            synthetics[run][index] =
                readback_pattern(fixture, synthetic[index].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        require(operation_succeeded(synthesizer.retire_previous()), "current in place: retire");
        require(operation_succeeded(history->wait_for_idle()), "current in place: history idle");
    }
    require(synthetics[0] == synthetics[1], "current in place: a synthetic output differs");
    std::cout << "current in place: synthetics byte for byte the same, holds keep their source ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX") << ")\n";
}

// DCS VR Control (0008): the visibility mask. The same pair is synthesized
// with and without a mask covering the left half of each view's field of
// view (two triangles, given as tangents); with the mask every pixel whose
// centre is in the left half is byte for byte the unmasked synthetic, and
// every pixel of the right half keeps what the destination held before.
// DCS Control (0016): the right eye's mask covers the right half instead,
// so a draw that read the other view's vertices shows.
void test_visibility_mask_draws_only_the_visible_area(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    const std::array<StereoPattern, 2> frames{
        translated_motion_pattern(kWidth, kHeight, {0, 0}),
        translated_motion_pattern(kWidth, kHeight, {6, 4}),
    };
    const StereoPattern sentinel = make_solid_pattern({
        RgbaBytes{255, 0, 255, 255},
        RgbaBytes{0, 255, 255, 255},
    });
    ReprojectionViews views = make_reprojection_views();
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        views[eye].mask_view = eye;
    }
    struct Run {
        std::array<ComPtr<ID3D12Resource>, 2> sources;
        std::array<ComPtr<ID3D12Resource>, 2> current;
        ComPtr<ID3D12Resource> synthetic;
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    };
    std::array<Run, 2> runs; // 0: no mask, 1: masked
    for (std::size_t run_index = 0; run_index < runs.size(); ++run_index) {
        Run& run = runs[run_index];
        for (std::size_t index = 0; index < 2; ++index) {
            run.sources[index] = create_source_texture(fixture);
            upload_pattern(fixture, run.sources[index].Get(), frames[index]);
            run.current[index] = create_source_texture(fixture);
        }
        run.synthetic = create_source_texture(fixture);
        upload_pattern(fixture, run.synthetic.Get(), sentinel);
        std::array<ID3D12Resource*, 2> source_pointers{run.sources[0].Get(), run.sources[1].Get()};
        std::array<ID3D12Resource*, 2> current_pointers{run.current[0].Get(), run.current[1].Get()};
        std::array<ID3D12Resource*, 1> synthetic_pointers{run.synthetic.Get()};
        run.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(run.history->initialize(
                    fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)),
            "mask test: history initialization failed");
        run.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(run.synthesizer->initialize(
                    fixture.device(), fixture.queue(), run.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, backend)),
            "mask test: synthesizer initialization failed");
        if (run_index == 1) {
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                const float left = std::tan(views[eye].fov.angle_left);
                const float right = std::tan(views[eye].fov.angle_right);
                const float up = std::tan(views[eye].fov.angle_up);
                const float down = std::tan(views[eye].fov.angle_down);
                const float middle = 0.5F * (left + right);
                const float from = eye == 0 ? left : middle;
                const float to = eye == 0 ? middle : right;
                const std::array<float, 12> half{
                    from, down, to, down, to, up,
                    from, down, to, up, from, up};
                require(operation_succeeded(run.synthesizer->set_visibility_mask(eye, half)),
                    "mask test: set_visibility_mask");
            }
            const std::array<float, 4> not_triangles{0.0F, 0.0F, 1.0F, 1.0F};
            require(FAILED(run.synthesizer->set_visibility_mask(0, not_triangles)) &&
                        FAILED(run.synthesizer->set_visibility_mask(2, {})),
                "mask test: a malformed mask is refused");
        }
        xrfg::D3D12HistoryCaptureTicket capture{};
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require(operation_succeeded(run.history->capture(0, &capture)) &&
                    operation_succeeded(run.history->commit(capture)) &&
                    operation_succeeded(run.synthesizer->submit_prime(capture, views, 0, &ticket)),
            "mask test: prime");
        require(operation_succeeded(run.history->capture(1, &capture)) &&
                    operation_succeeded(run.history->commit(capture)) &&
                    operation_succeeded(run.synthesizer->submit_pair(
                        capture, views, views, 0, 1, &ticket)),
            "mask test: pair");
        require(operation_succeeded(run.synthesizer->wait_for_idle()), "mask test: idle");
    }
    const StereoPattern full = readback_pattern(
        fixture, runs[0].synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    const StereoPattern masked = readback_pattern(
        fixture, runs[1].synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::size_t inside_differ = 0;
    std::size_t outside_written = 0;
    std::size_t inside = 0;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (UINT y = 0; y < kHeight; ++y) {
            for (UINT x = 0; x < kWidth; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * kWidth + x) * kBytesPerPixel;
                // Centre left (right eye: right) of the middle. A centre on
                // the middle line is the left edge of the right eye's mask,
                // which the top-left rule may draw: not counted either way.
                if (eye != 0 && 2U * x + 1U == kWidth) {
                    continue;
                }
                const bool visible = eye == 0 ? 2U * x + 1U < kWidth : 2U * x + 1U > kWidth;
                const bool same_as_full =
                    std::equal(full[eye].begin() + offset,
                        full[eye].begin() + offset + kBytesPerPixel,
                        masked[eye].begin() + offset);
                const bool untouched =
                    std::equal(sentinel[eye].begin() + offset,
                        sentinel[eye].begin() + offset + kBytesPerPixel,
                        masked[eye].begin() + offset);
                if (visible) {
                    ++inside;
                    inside_differ += same_as_full ? 0U : 1U;
                } else {
                    outside_written += untouched ? 0U : 1U;
                }
            }
        }
    }
    require(inside > 0 && inside_differ == 0,
        "mask test: a visible pixel differs from the unmasked synthetic (" +
            std::to_string(inside_differ) + ")");
    require(outside_written == 0,
        "mask test: a pixel outside the mask was drawn (" + std::to_string(outside_written) + ")");
    require(full != sentinel, "mask test: the unmasked run drew the whole destination");
    for (Run& run : runs) {
        require(operation_succeeded(run.synthesizer->retire_previous()), "mask test: retire");
        run.synthesizer.reset();
    }
    std::cout << "visibility mask: " << inside << " visible pixels identical, the rest untouched ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << ")\n";
}

void test_synthesis_on_a_dedicated_queue(D3D12WarpFixture& fixture) {
    D3D12_COMMAND_QUEUE_DESC queue_description{};
    queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queue_description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    ComPtr<ID3D12CommandQueue> synthesis_queue;
    require_hresult(
        fixture.device()->CreateCommandQueue(
            &queue_description, IID_PPV_ARGS(synthesis_queue.GetAddressOf())),
        "dedicated synthesis queue creation");

    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ComPtr<ID3D12Resource>, 2> synthetic_destinations{
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(), sources[1].Get(), sources[2].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{
        current_destinations[0].Get(), current_destinations[1].Get()};
    std::array<ID3D12Resource*, 2> synthetic_pointers{
        synthetic_destinations[0].Get(), synthetic_destinations[1].Get()};

    upload_pattern(fixture, sources[0].Get(), make_solid_pattern({
        RgbaBytes{16, 40, 72, 255}, RgbaBytes{32, 56, 88, 255}}));
    upload_pattern(fixture, sources[1].Get(), make_solid_pattern({
        RgbaBytes{80, 104, 136, 255}, RgbaBytes{96, 120, 152, 255}}));

    // The history stays on the application's queue. Its capture has to be
    // ordered after the application's own rendering, which is exactly what
    // that queue gives it.
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(
                source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "dedicated-queue history initialization failed");

    // COMMON rather than RENDER_TARGET: these stand in for the layer's own
    // private swapchains, and COMMON is the state D3D12 requires at the point
    // queue ownership transfers.
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(),
            synthesis_queue.Get(),
            history,
            std::span<ID3D12Resource* const>(
                current_pointers.data(), current_pointers.size()),
            std::span<ID3D12Resource* const>(
                synthetic_pointers.data(), synthetic_pointers.size()),
            kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "dedicated-queue synthesizer initialization failed");

    const ReprojectionViews views = make_reprojection_views();

    // A join against the queue the synthesis already runs on is redundant
    // rather than wrong, and has to say so instead of queueing a wait.
    require(
        synthesizer.synchronize_producer_queue(synthesis_queue.Get()) == S_FALSE,
        "producer join did not report the same queue as already ordered");
    require(
        operation_succeeded(
            synthesizer.synchronize_producer_queue(fixture.queue())),
        "producer join across queues failed");

    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(
        operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "dedicated-queue capture A failed");
    xrfg::D3D12FrameSynthesisTicket prime_ticket{};
    require(
        operation_succeeded(synthesizer.submit_prime(
            capture_a, views, 0, &prime_ticket)),
        "prime on the dedicated queue failed");

    // The prime is still queued; the pair tests the same submission slot, so
    // let it land first the way the frame-start poll does in the layer.
    require(
        operation_succeeded(synthesizer.wait_for_previous_submission(500)),
        "waiting out the dedicated-queue prime failed");

    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(
        operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "dedicated-queue capture B failed");

    // Deferred, as the native D3D12 path always is. The pair then reserves two
    // fence values: the synthetic's, signalled now, and the pair's, which the
    // held-back copy signals only once flush_current_copy submits it.
    xrfg::D3D12FrameSynthesisTicket pair_ticket{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_b,
            views,
            views,
            0,
            1,
            &pair_ticket,
            std::nullopt,
            {},
            true)),
        "deferred pair on the dedicated queue failed");
    require(
        pair_ticket.synthetic_fence_value != 0,
        "deferred pair reported no value for the synthetic");
    require(
        pair_ticket.synthetic_fence_value < pair_ticket.fence_value,
        "deferred pair put the synthetic at or after the pair's own value; a "
        "consumer joined on that would park until the copy is flushed a "
        "display period later");

    // The consumer join carries the synthesis back to the queue the runtime
    // orders its own reads against.
    require(
        operation_succeeded(
            synthesizer.synchronize_consumer_queue(fixture.queue(), pair_ticket)),
        "consumer join across queues failed");
    require(
        synthesizer.synchronize_consumer_queue(
            synthesis_queue.Get(), pair_ticket) == S_FALSE,
        "consumer join did not report the same queue as already ordered");

    require(
        operation_succeeded(synthesizer.flush_current_copy(
            fixture.queue(), pair_ticket.fence_value)),
        "flushing the held-back copy across queues failed");
    require(
        operation_succeeded(synthesizer.wait_for_idle()),
        "dedicated-queue synthesizer did not go idle");

    // The synthesizer falls out of scope here. Its destructor has to drain the
    // synthesis queue itself, because nothing outside waits on it. Without
    // that the slot allocators are released with work still in flight, which
    // crashed six call-chain tests at process teardown.
}

// True when everything queued on `queue` so far completes within the timeout.
bool queue_drains_within(D3D12WarpFixture& fixture, ID3D12CommandQueue* queue, DWORD milliseconds) {
    ComPtr<ID3D12Fence> fence;
    require_hresult(fixture.device()->CreateFence(0, D3D12_FENCE_FLAG_NONE,
        IID_PPV_ARGS(fence.GetAddressOf())), "drain fence creation");
    require_hresult(queue->Signal(fence.Get(), 1), "drain fence signal");
    if (fence->GetCompletedValue() >= 1) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    require(event != nullptr, "drain event creation");
    require_hresult(fence->SetEventOnCompletion(1, event), "drain event");
    const bool done = WaitForSingleObject(event, milliseconds) == WAIT_OBJECT_0;
    CloseHandle(event);
    return done;
}

// DCS Control (0288, after upstream V499's test): frames handed out before a
// live rebuild (reconfigure) carry their fence values past it: the presenter
// joins the runtime's queue on them and asks for their held-back copies.
// Those joins complete, on the rebuilt synthesizer's fence and with the
// values going on from where they were.
void test_reconfigure_keeps_fence_values_in_flight(D3D12WarpFixture& fixture) {
    D3D12_COMMAND_QUEUE_DESC queue_description{};
    queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> synthesis_queue;
    require_hresult(fixture.device()->CreateCommandQueue(
        &queue_description, IID_PPV_ARGS(synthesis_queue.GetAddressOf())),
        "reconfigure test queue creation");
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture), create_source_texture(fixture), create_source_texture(fixture)};
    std::array<ComPtr<ID3D12Resource>, 2> currents{
        create_source_texture(fixture), create_source_texture(fixture)};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{
        create_source_texture(fixture), create_source_texture(fixture)};
    std::array<ID3D12Resource*, 3> source_pointers{sources[0].Get(), sources[1].Get(), sources[2].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
    std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(fixture.device(), fixture.queue(),
        std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
        D3D12_RESOURCE_STATE_RENDER_TARGET)), "reconfigure test history initialization");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(fixture.device(), synthesis_queue.Get(), history,
        std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
        std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
        kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET)), "reconfigure test synthesizer initialization");
    const ReprojectionViews views = make_reprojection_views();

    std::uint64_t last_value = 0;
    std::uint32_t frame = 0;
    // As the layer's frames: joined to the synthesis queue, primed first,
    // then pairs whose current copy is held back, two rebuilds one after
    // the other.
    for (std::uint32_t round = 0; round < 3; ++round) {
        std::vector<xrfg::D3D12FrameSynthesisTicket> in_flight;
        for (std::uint32_t index = 0; index < 4; ++index, ++frame) {
            require(operation_succeeded(synthesizer.synchronize_producer_queue(fixture.queue())),
                "reconfigure test producer join");
            xrfg::D3D12HistoryCaptureTicket capture{};
            require(operation_succeeded(history->capture(frame % 2, &capture)) &&
                operation_succeeded(history->commit(capture)), "reconfigure test capture");
            xrfg::D3D12FrameSynthesisTicket ticket{};
            if (index == 0) {
                require(operation_succeeded(synthesizer.submit_prime(capture, views, 0, &ticket)),
                    "reconfigure test prime");
            } else {
                require(operation_succeeded(synthesizer.submit_pair(capture, views, views,
                    index % 2, (index + 1) % 2, &ticket, std::nullopt, {}, true)),
                    "reconfigure test pair");
                in_flight.push_back(ticket);
                if (index < 3) {
                    require(operation_succeeded(synthesizer.flush_current_copy(
                        fixture.queue(), ticket.fence_value)), "reconfigure test copy flush");
                }
            }
            require(ticket.fence_value > last_value &&
                (ticket.synthetic_fence_value == 0 || ticket.synthetic_fence_value > last_value),
                "the rebuilt synthesizer began its fence values again");
            last_value = ticket.fence_value;
            require(operation_succeeded(synthesizer.wait_for_previous_submission(2000)),
                "reconfigure test submission");
        }
        // The change, the last pair's copy not flushed yet.
        require(operation_succeeded(synthesizer.reconfigure(
            xrfg::D3D12OpticalFlowBackend::fidelity_fx, xrfg::D3D12NvidiaOpticalFlowOptions{})),
            "reconfigure failed");
        // The presenter, with the frames it still holds.
        for (const auto& ticket : in_flight) {
            require(operation_succeeded(synthesizer.synchronize_consumer_queue(fixture.queue(), ticket)),
                "join on a frame from before the rebuild");
            require(operation_succeeded(synthesizer.flush_current_copy(fixture.queue(), ticket.fence_value)),
                "flush for a frame from before the rebuild");
        }
        require(queue_drains_within(fixture, fixture.queue(), 5000),
            "the runtime's queue waits for a fence value from before the rebuild");
        // Everything submitted has completed: nothing the rebuilt one reports
        // is still to come.
        ComPtr<ID3D12Fence> reads;
        std::uint64_t reads_value = 0;
        const HRESULT asked = synthesizer.submitted_reads_fence(reads.GetAddressOf(), &reads_value);
        require(asked == S_FALSE || (asked == S_OK && reads->GetCompletedValue() >= reads_value),
            "the rebuilt synthesizer names reads that nobody will complete");
        require(operation_succeeded(synthesizer.wait_for_previous_submission(0)),
            "the rebuilt synthesizer is busy before its first submission");
    }
    require(operation_succeeded(synthesizer.wait_for_idle()), "idle after the rebuilds");
}

void test_rolling_frame_synthesizer(D3D12WarpFixture& fixture) {
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ComPtr<ID3D12Resource>, 3> current_destinations{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ComPtr<ID3D12Resource>, 3> synthetic_destinations{
        create_source_texture(fixture),
        create_source_texture(fixture),
        create_source_texture(fixture),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(),
        sources[1].Get(),
        sources[2].Get(),
    };
    std::array<ID3D12Resource*, 3> current_destination_pointers{
        current_destinations[0].Get(),
        current_destinations[1].Get(),
        current_destinations[2].Get(),
    };
    std::array<ID3D12Resource*, 3> synthetic_destination_pointers{
        synthetic_destinations[0].Get(),
        synthetic_destinations[1].Get(),
        synthetic_destinations[2].Get(),
    };

    const StereoPattern pattern_a = make_solid_pattern({
        RgbaBytes{16, 40, 72, 255},
        RgbaBytes{32, 56, 88, 255},
    });
    const StereoPattern pattern_b = make_solid_pattern({
        RgbaBytes{80, 104, 136, 255},
        RgbaBytes{96, 120, 152, 255},
    });
    const StereoPattern pattern_c = make_solid_pattern({
        RgbaBytes{160, 184, 208, 255},
        RgbaBytes{176, 200, 224, 255},
    });
    const StereoPattern pattern_d = make_solid_pattern({
        RgbaBytes{24, 112, 200, 255},
        RgbaBytes{48, 136, 224, 255},
    });
    upload_pattern(fixture, sources[0].Get(), pattern_a);
    upload_pattern(fixture, sources[1].Get(), pattern_b);
    upload_pattern(fixture, sources[2].Get(), pattern_c);

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "rolling synthesizer history initialization failed");

    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(),
            fixture.queue(),
            history,
            std::span<ID3D12Resource* const>(
                current_destination_pointers.data(),
                current_destination_pointers.size()),
            std::span<ID3D12Resource* const>(
                synthetic_destination_pointers.data(),
             synthetic_destination_pointers.size()),
            kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "rolling frame synthesizer initialization failed");
    require(synthesizer.initialized(), "rolling frame synthesizer did not report initialized");
    const ReprojectionViews static_views = make_reprojection_views();

    xrfg::D3D12FrameSynthesizer invalid_synthesizer;
    require(
        FAILED(invalid_synthesizer.initialize(
            fixture.device(),
            fixture.queue(),
            history,
            {},
            std::span<ID3D12Resource* const>(
                synthetic_destination_pointers.data(),
                synthetic_destination_pointers.size()),
            kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "synthesizer accepted an empty current-destination set");

    ComPtr<ID3D12Fence> gate;
    require_hresult(
        fixture.device()->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(gate.GetAddressOf())),
        "ID3D12Device::CreateFence(synthesis gate)");
    require_hresult(
        fixture.queue()->Wait(gate.Get(), 1),
        "ID3D12CommandQueue::Wait(synthesis gate)");

    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(
        operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "prime capture A failed");
    require(
        capture_a.serial == 1 && capture_a.slot == 0 && capture_a.source_index == 0,
        "prime capture A chronology is incorrect");

    xrfg::D3D12FrameSynthesisTicket invalid_prime{};
    require(
        FAILED(synthesizer.submit_prime(
            capture_a,
            std::span<const xrfg::D3D12ReprojectionView>(static_views.data(), 1),
            0,
            &invalid_prime)) &&
            invalid_prime.current_serial == 0 && invalid_prime.fence_value == 0,
        "prime accepted incomplete per-eye camera metadata");
    require(
        FAILED(synthesizer.submit_prime(
            capture_a,
            static_views,
            static_cast<std::uint32_t>(current_destinations.size()),
            &invalid_prime)) &&
            invalid_prime.current_serial == 0 && invalid_prime.fence_value == 0,
        "out-of-range prime submission was not rejected atomically");

    struct SynthesisOutcome {
        HRESULT result{E_FAIL};
        xrfg::D3D12FrameSynthesisTicket ticket{};
    };
    std::future<SynthesisOutcome> prime_future = std::async(
        std::launch::async,
        [&synthesizer, &capture_a, &static_views] {
            SynthesisOutcome outcome{};
            outcome.result =
                synthesizer.submit_prime(capture_a, static_views, 2, &outcome.ticket);
            return outcome;
        });
    if (prime_future.wait_for(std::chrono::milliseconds(500)) !=
        std::future_status::ready) {
        require_hresult(gate->Signal(1), "ID3D12Fence::Signal(prime timeout cleanup)");
        (void)prime_future.get();
        fail("prime submission blocked the CPU on GPU completion");
    }
    const SynthesisOutcome prime = prime_future.get();
    require(operation_succeeded(prime.result), "asynchronous prime submission failed");
    require(
        prime.ticket.previous_serial == 0 &&
            prime.ticket.current_serial == capture_a.serial &&
            prime.ticket.fence_value != 0 &&
            prime.ticket.synthetic_destination_index ==
                std::numeric_limits<std::uint32_t>::max() &&
            prime.ticket.current_destination_index == 2,
        "prime synthesis ticket is incorrect");

    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(
        operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "pair capture B failed while prime work was queued");
    require(
        capture_b.serial == 2 && capture_b.slot == 1 && capture_b.source_index == 1 &&
            capture_b.fence_value > capture_a.fence_value,
        "capture B chronology is incorrect");

    xrfg::D3D12FrameSynthesisTicket invalid_pair{};
    const ReprojectionViews mismatched_target_views = make_reprojection_views(0.05F);
    require(
        FAILED(synthesizer.submit_pair(
            capture_b,
            static_views,
            mismatched_target_views,
            0,
            0,
            &invalid_pair)) &&
            invalid_pair.current_serial == 0 && invalid_pair.fence_value == 0,
        "synthesizer accepted a target camera different from render pose B");
    require(
        FAILED(synthesizer.submit_pair(
            capture_b,
            static_views,
            static_views,
            static_cast<std::uint32_t>(synthetic_destinations.size()),
            0,
            &invalid_pair)) &&
            invalid_pair.current_serial == 0 && invalid_pair.fence_value == 0,
        "out-of-range pair submission was not rejected atomically");

    // Release the deliberately blocked queue, then model V090's frame-start
    // gate before advancing the temporal pair. Submission itself remains
    // nonblocking and cannot accumulate another complete transaction.
    require_hresult(gate->Signal(1), "ID3D12Fence::Signal(synthesis gate)");
    require(
        operation_succeeded(synthesizer.wait_for_previous_submission(500)),
        "frame-start synthesis gate did not settle the asynchronous prime");

    std::future<SynthesisOutcome> pair_future = std::async(
        std::launch::async,
        [&synthesizer, &capture_b, &static_views] {
            SynthesisOutcome outcome{};
            outcome.result = synthesizer.submit_pair(
                capture_b,
                static_views,
                static_views,
                2,
                1,
                &outcome.ticket);
            return outcome;
        });
    if (pair_future.wait_for(std::chrono::milliseconds(500)) !=
        std::future_status::ready) {
        require_hresult(gate->Signal(1), "ID3D12Fence::Signal(pair timeout cleanup)");
        (void)pair_future.get();
        fail("pair submission blocked the CPU on GPU completion");
    }
    const SynthesisOutcome pair_ab = pair_future.get();
    require(operation_succeeded(pair_ab.result), "asynchronous A/B pair submission failed");
    require(
        pair_ab.ticket.previous_serial == capture_a.serial &&
            pair_ab.ticket.current_serial == capture_b.serial &&
            pair_ab.ticket.fence_value > prime.ticket.fence_value &&
            pair_ab.ticket.work_slot != prime.ticket.work_slot &&
            pair_ab.ticket.synthetic_destination_index == 2 &&
            pair_ab.ticket.current_destination_index == 1,
        "A/B synthesis ticket is incorrect");

    require(
        operation_succeeded(synthesizer.wait_for_previous_submission(500)),
        "frame-start synthesis gate did not settle the A/B pair");
    xrfg::D3D12FrameSynthesisTicket repeated_pair{};
    const ReprojectionViews repeated_views = make_reprojection_views(0.025F);
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_b,
            repeated_views,
            repeated_views,
            0,
            0,
            &repeated_pair)) &&
            repeated_pair.previous_serial == capture_b.serial &&
            repeated_pair.current_serial == capture_b.serial &&
            repeated_pair.fence_value > pair_ab.ticket.fence_value &&
            repeated_pair.synthetic_destination_index == 0 &&
            repeated_pair.current_destination_index == 0,
        "rolling synthesizer did not reuse an unchanged eye capture");

    xrfg::D3D12HistoryCaptureTicket capture_c{};
    require(
        operation_succeeded(history->capture(2, &capture_c)) &&
            operation_succeeded(history->commit(capture_c)),
        "third rolling slot did not accept C while A/B work was in flight");
    require(
        capture_c.serial == 3 && capture_c.slot == 2 && capture_c.source_index == 2 &&
            capture_c.fence_value > capture_b.fence_value,
        "capture C did not preserve A0/B1/C2 rolling chronology");

    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});

    require_readback_matches(
        fixture,
        current_destinations[2].Get(),
        pattern_a,
        "prime current A",
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    require_readback_matches(
        fixture,
        current_destinations[1].Get(),
        pattern_b,
        "pair current B",
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    const StereoPattern synthetic_ab = readback_pattern(
        fixture,
        synthetic_destinations[2].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    require(
        synthetic_ab != pattern_a && synthetic_ab != pattern_b,
        "A/B synthetic output did not remain temporally distinct");
    require_source_is_render_target(fixture, sources[0].Get());
    require_source_is_render_target(fixture, sources[1].Get());
    require_readback_matches(
        fixture,
        current_destinations[0].Get(),
        pattern_b,
        "repeated current B",
        D3D12_RESOURCE_STATE_RENDER_TARGET);

    xrfg::D3D12FrameSynthesisTicket pair_bc{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_c,
            static_views,
            static_views,
            0,
            0,
            &pair_bc)),
        "B/C rolling pair submission failed");
    require(
        pair_bc.previous_serial == capture_b.serial &&
            pair_bc.current_serial == capture_c.serial &&
            pair_bc.fence_value > pair_ab.ticket.fence_value &&
            pair_bc.synthetic_destination_index == 0 &&
            pair_bc.current_destination_index == 0,
        "B/C synthesis ticket is incorrect");

    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    require_readback_matches(
        fixture,
        current_destinations[0].Get(),
        pattern_c,
        "pair current C",
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    const StereoPattern synthetic_bc = readback_pattern(
        fixture,
        synthetic_destinations[0].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    require(
        synthetic_bc != pattern_b && synthetic_bc != pattern_c,
        "B/C synthetic output did not remain temporally distinct");
    require_source_is_render_target(fixture, sources[2].Get());

    upload_pattern(fixture, sources[0].Get(), pattern_d);
    xrfg::D3D12HistoryCaptureTicket capture_d{};
    require(
        operation_succeeded(history->capture(0, &capture_d)) &&
            operation_succeeded(history->commit(capture_d)),
        "capture D did not reuse slot zero after synthesis completion");
    require(
        capture_d.serial == 4 && capture_d.slot == 0 && capture_d.source_index == 0 &&
            capture_d.fence_value > capture_c.fence_value,
        "capture D did not preserve A0/B1/C2/D0 rolling chronology");

    xrfg::D3D12FrameSynthesisTicket repeated_c{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_c,
            static_views,
            static_views,
            1,
            1,
            &repeated_c)) &&
            repeated_c.previous_serial == capture_c.serial &&
            repeated_c.current_serial == capture_c.serial &&
            repeated_c.fence_value > pair_bc.fence_value,
        "rolling synthesizer did not retain a repeated capture after an advancing pair");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    require_readback_matches(
        fixture,
        current_destinations[1].Get(),
        pattern_c,
        "repeated current C",
        D3D12_RESOURCE_STATE_RENDER_TARGET);

    require(
        operation_succeeded(synthesizer.retire_previous()),
        "rolling previous retirement failed");
    require(
        operation_succeeded(synthesizer.retire_previous()),
        "rolling previous retirement was not idempotent");
    require(operation_succeeded(synthesizer.wait_for_idle()), "synthesizer drain failed");

    CaptureResources history_b = acquire_capture_for_inspection(*history, capture_b);
    fixture.wait_for_fence(history_b.fence.Get(), capture_b.fence_value);
    require_readback_matches(
        fixture,
        history_b.resource.Get(),
        pattern_b,
        "history B after rolling synthesis");
    retire_completed_inspection(fixture, *history, history_b);

    CaptureResources history_c = acquire_capture_for_inspection(*history, capture_c);
    fixture.wait_for_fence(history_c.fence.Get(), capture_c.fence_value);
    require_readback_matches(
        fixture,
        history_c.resource.Get(),
        pattern_c,
        "history C after rolling synthesis");
    retire_completed_inspection(fixture, *history, history_c);
    CaptureResources history_d = acquire_capture_for_inspection(*history, capture_d);
    fixture.wait_for_fence(history_d.fence.Get(), capture_d.fence_value);
    require_readback_matches(
        fixture,
        history_d.resource.Get(),
        pattern_d,
        "history D after rolling synthesis");
    retire_completed_inspection(fixture, *history, history_d);
    require(operation_succeeded(history->wait_for_idle()), "synthesis leases did not retire");

    xrfg::D3D12HistoryConsumerLease stale_lease{};
    ID3D12Resource* stale_resource = nullptr;
    ID3D12Fence* stale_fence = nullptr;
    require(
        FAILED(history->acquire_consumer(
            capture_a,
            &stale_lease,
            &stale_resource,
            &stale_fence)) &&
            stale_resource == nullptr && stale_fence == nullptr,
        "overwritten capture A remained consumable after serial 3");

    require(operation_succeeded(history->invalidate()), "synthesis history invalidate failed");
}

void test_stereo_motion_synthesis_beats_same_pixel_blend(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend =
        xrfg::D3D12OpticalFlowBackend::fidelity_fx,
    bool validate_repeated_capture = false,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options = {}) {
    constexpr UINT kMotionWidth = 1024;
    constexpr UINT kMotionHeight = 512;
    constexpr UINT kEvaluationMargin = 32;

    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, kMotionWidth, kMotionHeight),
        create_source_texture(fixture, kMotionWidth, kMotionHeight),
    };
    std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
        create_source_texture(fixture, kMotionWidth, kMotionHeight),
        create_source_texture(fixture, kMotionWidth, kMotionHeight),
    };
    std::array<ComPtr<ID3D12Resource>, 1> synthetic_destinations{
        create_source_texture(fixture, kMotionWidth, kMotionHeight),
    };
    std::array<ID3D12Resource*, 2> source_pointers{
        sources[0].Get(),
        sources[1].Get(),
    };
    std::array<ID3D12Resource*, 2> current_destination_pointers{
        current_destinations[0].Get(),
        current_destinations[1].Get(),
    };
    std::array<ID3D12Resource*, 1> synthetic_destination_pointers{
        synthetic_destinations[0].Get(),
    };

    const StereoPattern previous = translated_motion_pattern(
        kMotionWidth,
        kMotionHeight,
        {0, 0});
    const StereoPattern current = translated_motion_pattern(
        kMotionWidth,
        kMotionHeight,
        {16, -16});
    const StereoPattern expected_midpoint = translated_motion_pattern(
        kMotionWidth,
        kMotionHeight,
        {8, -8});
    const StereoPattern same_pixel_blend = midpoint_pattern(previous, current);
    upload_pattern(fixture, sources[0].Get(), previous);
    upload_pattern(fixture, sources[1].Get(), current);

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "motion synthesis history initialization failed");

    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(),
            fixture.queue(),
            history,
            std::span<ID3D12Resource* const>(
                current_destination_pointers.data(),
                current_destination_pointers.size()),
            std::span<ID3D12Resource* const>(
                synthetic_destination_pointers.data(),
                synthetic_destination_pointers.size()),
            kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            backend,
            nvidia_options,
            backend == xrfg::D3D12OpticalFlowBackend::nvidia)),
        "motion frame synthesizer initialization failed");
    const ReprojectionViews static_views = make_reprojection_views();

    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(
        operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "motion capture A failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(
        operation_succeeded(
            synthesizer.submit_prime(capture_a, static_views, 0, &prime)),
        "motion prime submission failed");
    require_frame_start_gate(synthesizer, "motion frame-start gate");

    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(
        operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "motion capture B failed");
    require(
        capture_a.serial == 1 && capture_a.slot == 0 &&
            capture_b.serial == 2 && capture_b.slot == 1,
        "motion pair history chronology is incorrect");
    xrfg::D3D12FrameSynthesisTicket pair{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_b,
            static_views,
            static_views,
            0,
            1,
            &pair)),
        "motion A/B pair submission failed");
    require(
        pair.previous_serial == capture_a.serial &&
            pair.current_serial == capture_b.serial,
        "motion pair synthesis ticket is incorrect");
    const StereoPattern actual_current = readback_pattern(
        fixture,
        current_destinations[1].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    const StereoPattern actual_synthetic = readback_pattern(
        fixture,
        synthetic_destinations[0].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    require(actual_current == current, "motion current output is not a bit-exact copy of B");
    require(
        actual_synthetic != previous && actual_synthetic != current,
        "motion synthetic output duplicates one of its inputs");
    require(
        actual_synthetic != same_pixel_blend,
        "motion synthetic output ignored the optical-flow field");

    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const double synthetic_error = mean_absolute_rgb_error(
            actual_synthetic,
            expected_midpoint,
            kMotionWidth,
            kMotionHeight,
            eye,
            kEvaluationMargin);
        const double blend_error = mean_absolute_rgb_error(
            same_pixel_blend,
            expected_midpoint,
            kMotionWidth,
            kMotionHeight,
            eye,
            kEvaluationMargin);
        const double previous_duplicate_error = mean_absolute_rgb_error(
            previous,
            expected_midpoint,
            kMotionWidth,
            kMotionHeight,
            eye,
            kEvaluationMargin);
        const double current_duplicate_error = mean_absolute_rgb_error(
            current,
            expected_midpoint,
            kMotionWidth,
            kMotionHeight,
            eye,
            kEvaluationMargin);
        std::cout << "motion eye=" << eye
                  << " synthetic_mae=" << synthetic_error
                  << " blend_mae=" << blend_error
                  << " previous_mae=" << previous_duplicate_error
                  << " current_mae=" << current_duplicate_error << '\n';
        require(
            synthetic_error <= blend_error * 1.10 &&
                synthetic_error < previous_duplicate_error &&
                synthetic_error < current_duplicate_error,
            "motion midpoint is less stable than blend/duplicates for eye " +
                std::to_string(eye) +
                ": synthetic=" + std::to_string(synthetic_error) +
                " blend=" + std::to_string(blend_error));
    }

    require_source_is_render_target(fixture, sources[0].Get());
    require_source_is_render_target(fixture, sources[1].Get());
    if (validate_repeated_capture) {
        const ReprojectionViews repeated_views = static_views;
        xrfg::D3D12FrameSynthesisTicket repeated{};
        require(
            operation_succeeded(synthesizer.submit_pair(
                capture_b,
                repeated_views,
                repeated_views,
                0,
                0,
                &repeated)) &&
                repeated.previous_serial == capture_b.serial &&
                repeated.current_serial == capture_b.serial &&
                repeated.fence_value > pair.fence_value,
            "motion synthesizer did not accept an unchanged capture");
        require(
            operation_succeeded(synthesizer.wait_for_idle()),
            "repeated motion synthesis drain failed");
        fixture.require_no_debug_errors();
        const StereoPattern repeated_current = readback_pattern(
            fixture,
            current_destinations[0].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        require(
            repeated_current == current,
            "repeated motion current output is not a bit-exact copy of B");
        const StereoPattern repeated_synthetic = readback_pattern(
            fixture,
            synthetic_destinations[0].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            const double repeated_error = mean_absolute_rgb_error(
                repeated_synthetic,
                current,
                kMotionWidth,
                kMotionHeight,
                eye,
                kEvaluationMargin);
            require(
                repeated_error < 0.5,
                "repeated capture pose synthesis is unstable for eye " +
                    std::to_string(eye) + ": error=" +
                    std::to_string(repeated_error));
        }
    } else {
        require(
            operation_succeeded(synthesizer.wait_for_idle()),
            "motion synthesis drain failed");
    }
    if (backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
        xrfg::D3D12NvidiaGpuTiming timing{};
        require(
            synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK &&
                timing.previous_serial == capture_a.serial &&
                timing.current_serial == capture_b.serial &&
                timing.eye_count == kEyeCount &&
                timing.total_microseconds >=
                    timing.pack_microseconds +
                        timing.optical_flow_microseconds +
                        timing.composition_microseconds - 3U, // DCS Control (0235): each rounded
            "NVIDIA GPU timing did not resolve the measured stereo pair");
        std::cout << "nvidia gpu pack_us=" << timing.pack_microseconds
                  << " optical_flow_us=" << timing.optical_flow_microseconds
                  << " composition_us=" << timing.composition_microseconds
                  << " total_us=" << timing.total_microseconds << '\n';
    }
    require(operation_succeeded(history->invalidate()), "motion history invalidate failed");
}

void test_dlss_motion_vector_stereo_stream_pairing(D3D12WarpFixture& fixture) {
    xrfg::configure_dlss_motion_vector_tracking(true);
    constexpr UINT width = 64;
    constexpr UINT height = 32;
    const auto create_texture = [&](UINT texture_width, UINT texture_height, UINT16 slices) {
        D3D12_RESOURCE_DESC description =
            stereo_texture_description(texture_width, texture_height);
        description.DepthOrArraySize = slices;
        description.Flags = D3D12_RESOURCE_FLAG_NONE;
        const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
        ComPtr<ID3D12Resource> texture;
        require_hresult(fixture.device()->CreateCommittedResource(
            &properties, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(texture.GetAddressOf())),
            "create DLSS provenance texture");
        return texture;
    };
    const auto left_output = create_texture(width, height, 1);
    const auto right_output = create_texture(width, height, 1);
    const auto motion = create_texture(width / 2, height / 2, 1);
    const auto xr_output = create_texture(width, height, 2);

    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        xrfg::publish_dlss_motion_vectors({
            101, left_output.Get(), motion.Get(), fixture.queue(), 0, 0, width, height,
            0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
            D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
        xrfg::publish_dlss_motion_vectors({
            202, right_output.Get(), motion.Get(), fixture.queue(), 0, 0, width, height,
            0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
            D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
    });

    const auto resolved = xrfg::resolve_dlss_motion_vectors(
        xr_output.Get(), fixture.queue());
    require(resolved && resolved->eye_count == 2 && resolved->eyes[0] &&
            resolved->eyes[1] && resolved->eyes[0]->stream == 101 &&
            resolved->eyes[1]->stream == 202 &&
            resolved->eyes[0]->motion_vectors.Get() != motion.Get() &&
            resolved->eyes[1]->motion_vectors.Get() != motion.Get() &&
            resolved->eyes[0]->motion_vectors.Get() !=
                resolved->eyes[1]->motion_vectors.Get() &&
            resolved->eyes[0]->output_slice == 0 &&
            resolved->eyes[1]->output_slice == 0,
        "two DLSS streams were not associated with the XR stereo image");

    // Publish in the opposite order. Eye assignment must remain tied to the
    // stable first-seen stream order, not to this frame's evaluation order.
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        xrfg::publish_dlss_motion_vectors({
            202, right_output.Get(), motion.Get(), fixture.queue(), 0, 0, width, height,
            0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
            D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
        xrfg::publish_dlss_motion_vectors({
            101, left_output.Get(), motion.Get(), fixture.queue(), 0, 0, width, height,
            0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
            D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
    });
    const auto reordered = xrfg::resolve_dlss_motion_vectors(
        xr_output.Get(), fixture.queue());
    require(reordered && reordered->eyes[0]->stream == 101 &&
            reordered->eyes[1]->stream == 202 &&
            reordered->eyes[0]->serial == 2 &&
            reordered->eyes[1]->serial == 2,
        "DLSS stream pairing changed eye assignment with evaluation order");

    const auto tracked = xrfg::dlss_motion_vector_statistics();
    require(tracked.published == 4 && tracked.snapshot_copies == 4 &&
            tracked.snapshot_failures == 0 && tracked.matched == 2 &&
            tracked.resolve_missing_streams == 0 &&
            tracked.resolve_stale_pairs == 0,
        "DLSS stream diagnostics did not account for the stereo pair");
    xrfg::report_dlss_motion_vector_use();
    const auto used = xrfg::dlss_motion_vector_statistics();
    require(used.status == xrfg::DlssMotionVectorStatus::used && used.used == 1 &&
            used.last_used_publication == used.published,
        "DLSS stream diagnostics did not retain the last successful use");
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
        xrfg::publish_dlss_motion_vectors({
            101, left_output.Get(), motion.Get(), fixture.queue(), 0, 0, width, height,
            0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
            D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
    });
    require(xrfg::dlss_motion_vector_statistics().status ==
                xrfg::DlssMotionVectorStatus::used,
        "a new DLSS publication falsely demoted a recently used vector route");
    xrfg::configure_dlss_motion_vector_tracking(false);
    require(!xrfg::resolve_dlss_motion_vectors(xr_output.Get(), fixture.queue()),
        "disabled DLSS vector tracking still resolved a pair");
    xrfg::configure_dlss_motion_vector_tracking(true);
    require(!xrfg::resolve_dlss_motion_vectors(xr_output.Get(), fixture.queue()),
        "re-enabled DLSS vector tracking exposed a stale pair");

    const auto publish_alternating_eye = [&](ID3D12Resource* eye_output) {
        fixture.execute_and_wait([&](ID3D12GraphicsCommandList* command_list) {
            xrfg::publish_dlss_motion_vectors({
                303, eye_output, motion.Get(), fixture.queue(), 0, 0, width, height,
                0, 0, width / 2, height / 2, 1.0F, 1.0F, 0.0F, 0.0F,
                D3D12_RESOURCE_STATE_COMMON, false, false, command_list});
        });
    };
    publish_alternating_eye(left_output.Get());
    require(!xrfg::resolve_dlss_motion_vectors(xr_output.Get(), fixture.queue()),
        "single DLSS stream resolved before the second eye arrived");
    publish_alternating_eye(right_output.Get());
    const auto alternating_ab = xrfg::resolve_dlss_motion_vectors(
        xr_output.Get(), fixture.queue());
    require(alternating_ab && alternating_ab->eyes[0] && alternating_ab->eyes[1] &&
            alternating_ab->eyes[0]->stream == 303 &&
            alternating_ab->eyes[1]->stream == 303 &&
            alternating_ab->eyes[0]->serial == 1 &&
            alternating_ab->eyes[1]->serial == 2 &&
            alternating_ab->eyes[0]->previous_serial == 0 &&
            alternating_ab->eyes[1]->previous_serial == 0,
        "single alternating DLSS stream did not form its first stereo pair");
    publish_alternating_eye(left_output.Get());
    require(!xrfg::resolve_dlss_motion_vectors(xr_output.Get(), fixture.queue()),
        "single alternating DLSS stream exposed a half-updated stereo pair");
    publish_alternating_eye(right_output.Get());
    const auto alternating_cd = xrfg::resolve_dlss_motion_vectors(
        xr_output.Get(), fixture.queue());
    require(alternating_cd && alternating_cd->eyes[0] && alternating_cd->eyes[1] &&
            alternating_cd->eyes[0]->serial == 3 &&
            alternating_cd->eyes[1]->serial == 4 &&
            alternating_cd->eyes[0]->previous_serial == 1 &&
            alternating_cd->eyes[1]->previous_serial == 2,
        "single alternating DLSS stream lost per-eye temporal continuity");
    xrfg::configure_dlss_motion_vector_tracking(false);
    xrfg::retire_dlss_motion_vector_stream(101);
    xrfg::retire_dlss_motion_vector_stream(202);
    xrfg::retire_dlss_motion_vector_stream(303);
}

void test_dlss_motion_vector_gpu_ingress(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend =
        xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr UINT width = 256;
    constexpr UINT height = 128;
    constexpr UINT motion_width = width / 2;
    constexpr UINT motion_height = height / 2;
    constexpr UINT margin = 16;
    const std::array<int, kEyeCount> translation{8, -8};

    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 1> synthetic_destinations{
        create_source_texture(fixture, width, height),
    };
    std::array<ID3D12Resource*, 2> source_pointers{
        sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 2> current_destination_pointers{
        current_destinations[0].Get(), current_destinations[1].Get()};
    std::array<ID3D12Resource*, 1> synthetic_destination_pointers{
        synthetic_destinations[0].Get()};

    const StereoPattern previous = translated_motion_pattern(width, height, {0, 0});
    const StereoPattern current = translated_motion_pattern(width, height, translation);
    const StereoPattern expected = translated_motion_pattern(width, height, {4, -4});
    const StereoPattern unscaled_expected = translated_motion_pattern(width, height, {2, -2});
    const StereoPattern same_pixel_blend = midpoint_pattern(previous, current);
    upload_pattern(fixture, sources[0].Get(), previous);
    upload_pattern(fixture, sources[1].Get(), current);
    ComPtr<ID3D12Resource> game_motion = create_and_upload_game_motion(
        fixture,
        motion_width,
        motion_height,
        {-static_cast<float>(translation[0]) * motion_width / width,
         -static_cast<float>(translation[1]) * motion_width / width});

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(), fixture.queue(), source_pointers,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "DLSS-motion history initialization failed");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(), fixture.queue(), history,
            current_destination_pointers, synthetic_destination_pointers,
            kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, backend)),
        "DLSS-motion synthesizer initialization failed");

    auto frame_a = std::make_shared<xrfg::DlssMotionVectorFrame>();
    frame_a->stream = 17;
    frame_a->epoch = 3;
    frame_a->serial = 1;
    frame_a->motion_vectors = game_motion;
    frame_a->producer_queue = fixture.queue();
    frame_a->output_width = width;
    frame_a->output_height = height;
    frame_a->motion_width = motion_width;
    frame_a->motion_height = motion_height;
    frame_a->resource_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    auto frame_b = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_a);
    frame_b->previous_serial = 1;
    frame_b->serial = 2;
    auto frame_a_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_a);
    frame_a_right->motion_slice = 1;
    auto frame_b_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_b);
    frame_b_right->motion_slice = 1;
    auto set_a = std::make_shared<xrfg::DlssMotionVectorSet>();
    set_a->eye_count = kEyeCount;
    set_a->eyes = {frame_a, frame_a_right};
    auto set_b = std::make_shared<xrfg::DlssMotionVectorSet>();
    set_b->eye_count = kEyeCount;
    set_b->eyes = {frame_b, frame_b_right};

    const ReprojectionViews views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(
        operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "DLSS-motion capture A failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(
        operation_succeeded(synthesizer.submit_prime(
            capture_a, views, 0, &prime, set_a)),
        "DLSS-motion prime failed");
    require_frame_start_gate(synthesizer, "DLSS-motion frame-start gate");

    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(
        operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "DLSS-motion capture B failed");
    const auto statistics_before = xrfg::dlss_motion_vector_statistics();
    xrfg::D3D12FrameSynthesisTicket pair{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_b, views, views, 0, 1, &pair, std::nullopt, set_b)),
        "DLSS-motion pair failed");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    const auto statistics_after = xrfg::dlss_motion_vector_statistics();
    require(
        statistics_after.used == statistics_before.used + 1 &&
            statistics_after.status == xrfg::DlssMotionVectorStatus::used,
        "DLSS-motion path was not selected by the GPU synthesizer");

    const StereoPattern actual = readback_pattern(
        fixture, synthetic_destinations[0].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    // The normal backend invocation above proves shader sampling. The NVIDIA
    // fixture reuses this case specifically to exercise its extra work-list
    // lifetime while game motion bypasses OFA; rounding can make its confidence
    // result byte-identical to the smooth same-pixel reference.
    if (backend != xrfg::D3D12OpticalFlowBackend::nvidia) {
        require(actual != same_pixel_blend,
            "DLSS-motion texture was not consumed by the synthesis shader");
    }
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const double actual_error = mean_absolute_rgb_error(
            actual, expected, width, height, eye, margin);
        const double blend_error = mean_absolute_rgb_error(
            same_pixel_blend, expected, width, height, eye, margin);
        const double unscaled_error = mean_absolute_rgb_error(
            actual, unscaled_expected, width, height, eye, margin);
        const double previous_error = mean_absolute_rgb_error(
            previous, expected, width, height, eye, margin);
        const double current_error = mean_absolute_rgb_error(
            current, expected, width, height, eye, margin);
        std::cout << "DLSS motion eye=" << eye
                  << " synthetic_mae=" << actual_error
                  << " unscaled_mae=" << unscaled_error
                  << " blend_mae=" << blend_error << '\n';
        require(
            actual_error < 0.05 && actual_error < unscaled_error &&
                actual_error < previous_error && actual_error < current_error,
            "DLSS-motion low-resolution vectors were not exactly converted to output space for eye " +
                std::to_string(eye));
    }

    // Exercise enough advancing pairs to reuse a work slot. NVIDIA owns an
    // additional OFA command list per slot even though this path bypasses OFA.
    std::uint64_t guide_serial = frame_b->serial;
    for (UINT iteration = 0; iteration < 3; ++iteration) {
        const std::uint32_t source_index = iteration % 2U;
        xrfg::D3D12HistoryCaptureTicket capture{};
        require(
            operation_succeeded(history->capture(source_index, &capture)) &&
                operation_succeeded(history->commit(capture)),
            "DLSS-motion slot-reuse capture failed");
        auto guide_left = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_b);
        guide_left->previous_serial = guide_serial;
        guide_left->serial = ++guide_serial;
        auto guide_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*guide_left);
        guide_right->motion_slice = 1;
        auto guide = std::make_shared<xrfg::DlssMotionVectorSet>();
        guide->eye_count = kEyeCount;
        guide->eyes = {guide_left, guide_right};
        xrfg::D3D12FrameSynthesisTicket advancing{};
        require(
            operation_succeeded(synthesizer.submit_pair(
                capture, views, views, 0, source_index, &advancing,
                std::nullopt, guide)),
            "DLSS-motion work-slot reuse failed");
        fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    }
    require(
        operation_succeeded(synthesizer.wait_for_idle()),
        "DLSS-motion final drain failed");
    require(
        operation_succeeded(history->invalidate()),
        "DLSS-motion history invalidate failed");
}

void test_dlss_motion_vector_strafe_rejects_double_edges(
    D3D12WarpFixture& fixture) {
    constexpr UINT width = 256;
    constexpr UINT height = 128;
    constexpr UINT object_width = 64;
    constexpr UINT object_top = 32;
    constexpr UINT object_bottom = 96;
    const std::array<int, kEyeCount> previous_left{48, 144};
    const std::array<int, kEyeCount> displacement{32, -32};
    const std::array<RgbaBytes, kEyeCount> background{
        RgbaBytes{12, 20, 28, 255},
        RgbaBytes{20, 12, 32, 255}};
    const RgbaBytes foreground{238, 222, 56, 255};

    const auto make_scene = [&](bool current) {
        StereoPattern pattern;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& bytes = pattern[eye];
            bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            const int left = previous_left[eye] +
                (current ? displacement[eye] : 0);
            const int right = left + static_cast<int>(object_width);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const bool object = y >= object_top && y < object_bottom &&
                        static_cast<int>(x) >= left && static_cast<int>(x) < right;
                    const auto& color = object ? foreground : background[eye];
                    const std::size_t offset =
                        (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    std::copy(color.begin(), color.end(), bytes.begin() + offset);
                }
            }
        }
        return pattern;
    };

    const StereoPattern previous = make_scene(false);
    const StereoPattern current = make_scene(true);
    auto game_motion = create_and_upload_game_motion_field(
        fixture, width, height, [&](UINT eye, UINT x, UINT y) {
            const int left = previous_left[eye] + displacement[eye];
            const int right = left + static_cast<int>(object_width);
            const bool object = y >= object_top && y < object_bottom &&
                static_cast<int>(x) >= left && static_cast<int>(x) < right;
            return std::array<float, 2>{
                object ? static_cast<float>(-displacement[eye]) : 0.0F,
                0.0F};
        });

    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height)};
    std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height)};
    std::array<ComPtr<ID3D12Resource>, 1> synthetic_destinations{
        create_source_texture(fixture, width, height)};
    upload_pattern(fixture, sources[0].Get(), previous);
    upload_pattern(fixture, sources[1].Get(), current);
    std::array<ID3D12Resource*, 2> source_pointers{
        sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{
        current_destinations[0].Get(), current_destinations[1].Get()};
    std::array<ID3D12Resource*, 1> synthetic_pointers{
        synthetic_destinations[0].Get()};

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(
                fixture.device(), fixture.queue(), source_pointers,
                D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "strafe history initialization failed");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(
                fixture.device(), fixture.queue(), history, current_pointers,
                synthetic_pointers, kFormat,
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                xrfg::D3D12OpticalFlowBackend::fidelity_fx)),
        "strafe synthesizer initialization failed");

    auto frame_a = std::make_shared<xrfg::DlssMotionVectorFrame>();
    frame_a->stream = 301;
    frame_a->epoch = 7;
    frame_a->serial = 1;
    frame_a->motion_vectors = game_motion;
    frame_a->producer_queue = fixture.queue();
    frame_a->output_width = width;
    frame_a->output_height = height;
    frame_a->motion_width = width;
    frame_a->motion_height = height;
    frame_a->resource_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    auto frame_b = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_a);
    frame_b->previous_serial = 1;
    frame_b->serial = 2;
    auto frame_a_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_a);
    frame_a_right->stream = 302;
    frame_a_right->motion_slice = 1;
    auto frame_b_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*frame_b);
    frame_b_right->stream = 302;
    frame_b_right->motion_slice = 1;
    auto set_a = std::make_shared<xrfg::DlssMotionVectorSet>();
    set_a->eye_count = kEyeCount;
    set_a->eyes = {frame_a, frame_a_right};
    auto set_b = std::make_shared<xrfg::DlssMotionVectorSet>();
    set_b->eye_count = kEyeCount;
    set_b->eyes = {frame_b, frame_b_right};

    const ReprojectionViews views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "strafe capture A failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(operation_succeeded(synthesizer.submit_prime(
                capture_a, views, 0, &prime, set_a)),
        "strafe prime failed");
    require_frame_start_gate(synthesizer, "strafe frame-start gate");
    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "strafe capture B failed");
    xrfg::D3D12FrameSynthesisTicket pair{};
    require(operation_succeeded(synthesizer.submit_pair(
                capture_b, views, views, 0, 1, &pair, std::nullopt, set_b)),
        "strafe pair failed");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});

    const StereoPattern actual = readback_pattern(
        fixture, synthetic_destinations[0].Get(),
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    const StereoPattern same_pixel_blend = midpoint_pattern(previous, current);
    std::array<std::size_t, kEyeCount> double_edge_pixels{};
    std::array<std::size_t, kEyeCount> baseline_double_edge_pixels{};
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const int minimum_x = std::min(previous_left[eye],
            previous_left[eye] + displacement[eye]) - 2;
        const int maximum_x = std::max(previous_left[eye],
            previous_left[eye] + displacement[eye]) +
            static_cast<int>(object_width) + 2;
        for (UINT y = object_top + 4; y < object_bottom - 4; ++y) {
            for (int x = minimum_x; x < maximum_x; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * width +
                        static_cast<UINT>(x)) * kBytesPerPixel;
                const auto distance = [&](const RgbaBytes& color) {
                    return std::abs(static_cast<int>(actual[eye][offset]) - color[0]) +
                        std::abs(static_cast<int>(actual[eye][offset + 1]) - color[1]) +
                        std::abs(static_cast<int>(actual[eye][offset + 2]) - color[2]);
                };
                if (std::min(distance(background[eye]), distance(foreground)) > 24) {
                    ++double_edge_pixels[eye];
                }
                const auto baseline_distance = [&](const RgbaBytes& color) {
                    return std::abs(static_cast<int>(same_pixel_blend[eye][offset]) - color[0]) +
                        std::abs(static_cast<int>(same_pixel_blend[eye][offset + 1]) - color[1]) +
                        std::abs(static_cast<int>(same_pixel_blend[eye][offset + 2]) - color[2]);
                };
                if (std::min(baseline_distance(background[eye]),
                        baseline_distance(foreground)) > 24) {
                    ++baseline_double_edge_pixels[eye];
                }
            }
        }
        std::cout << "DLSS strafe eye=" << eye
                  << " double_edge_pixels=" << double_edge_pixels[eye]
                  << " same_pixel_baseline=" << baseline_double_edge_pixels[eye] << '\n';
        require(double_edge_pixels[eye] * 2 <=
                baseline_double_edge_pixels[eye] + 64,
            "DLSS strafe did not remove the motion-compensable double edge for eye " +
                std::to_string(eye));
    }
    require(operation_succeeded(synthesizer.wait_for_idle()),
        "strafe final drain failed");
    require(operation_succeeded(history->invalidate()),
        "strafe history invalidate failed");
}

void test_rotation_aware_synthesis_beats_uncompensated_flow(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend =
        xrfg::D3D12OpticalFlowBackend::fidelity_fx,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options = {}) {
    constexpr UINT kRotationWidth = 160;
    constexpr UINT kRotationHeight = 80;
    constexpr UINT kEvaluationMargin = 20;
    constexpr float kYawRadians = 0.2094395102393195F;

    const ReprojectionViews views_a = make_reprojection_views(0.0F);
    const ReprojectionViews views_b = make_reprojection_views(kYawRadians);
    const ReprojectionViews identity_views = make_reprojection_views(0.0F);
    const StereoPattern previous =
        ray_direction_pattern(kRotationWidth, kRotationHeight, views_a);
    const StereoPattern current =
        ray_direction_pattern(kRotationWidth, kRotationHeight, views_b);
    const StereoPattern same_pixel_blend = midpoint_pattern(previous, current);

    const auto synthesize = [&](const char* label,
                                const ReprojectionViews& source_views_a,
                                const ReprojectionViews& source_views_b,
                                const ReprojectionViews& target_views,
                                const StereoPattern& input_previous,
                                const StereoPattern& input_current,
                                std::shared_ptr<const xrfg::DlssMotionVectorSet> motion_a = {},
                                std::shared_ptr<const xrfg::DlssMotionVectorSet> motion_b = {}) {
        std::array<ComPtr<ID3D12Resource>, 2> sources{
            create_source_texture(fixture, kRotationWidth, kRotationHeight),
            create_source_texture(fixture, kRotationWidth, kRotationHeight),
        };
        std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
            create_source_texture(fixture, kRotationWidth, kRotationHeight),
            create_source_texture(fixture, kRotationWidth, kRotationHeight),
        };
        std::array<ComPtr<ID3D12Resource>, 1> synthetic_destinations{
            create_source_texture(fixture, kRotationWidth, kRotationHeight),
        };
        std::array<ID3D12Resource*, 2> source_pointers{
            sources[0].Get(),
            sources[1].Get(),
        };
        std::array<ID3D12Resource*, 2> current_destination_pointers{
            current_destinations[0].Get(),
            current_destinations[1].Get(),
        };
        std::array<ID3D12Resource*, 1> synthetic_destination_pointers{
            synthetic_destinations[0].Get(),
        };
        upload_pattern(fixture, sources[0].Get(), input_previous);
        upload_pattern(fixture, sources[1].Get(), input_current);

        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(
            operation_succeeded(history->initialize(
                fixture.device(),
                fixture.queue(),
                std::span<ID3D12Resource* const>(
                    source_pointers.data(),
                    source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET)),
            std::string(label) + " history initialization failed");
        xrfg::D3D12FrameSynthesizer synthesizer;
        require(
            operation_succeeded(synthesizer.initialize(
                fixture.device(),
                fixture.queue(),
                history,
                std::span<ID3D12Resource* const>(
                    current_destination_pointers.data(),
                    current_destination_pointers.size()),
                std::span<ID3D12Resource* const>(
                    synthetic_destination_pointers.data(),
                    synthetic_destination_pointers.size()),
                kFormat,
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                backend,
                nvidia_options)),
            std::string(label) + " synthesizer initialization failed");
        xrfg::D3D12HistoryCaptureTicket capture_a{};
        require(
            operation_succeeded(history->capture(0, &capture_a)) &&
                operation_succeeded(history->commit(capture_a)),
            std::string(label) + " capture A failed");
        xrfg::D3D12FrameSynthesisTicket prime{};
        require(
            operation_succeeded(synthesizer.submit_prime(
                capture_a,
                source_views_a,
                0,
                &prime,
                std::move(motion_a))),
            std::string(label) + " prime submission failed");
        require_frame_start_gate(
            synthesizer, std::string(label) + " frame-start gate");

        xrfg::D3D12HistoryCaptureTicket capture_b{};
        require(
            operation_succeeded(history->capture(1, &capture_b)) &&
                operation_succeeded(history->commit(capture_b)),
            std::string(label) + " capture B failed");
        xrfg::D3D12FrameSynthesisTicket pair{};
        require(
            operation_succeeded(synthesizer.submit_pair(
                capture_b,
                source_views_b,
                target_views,
                0,
                1,
                &pair,
                std::nullopt,
                std::move(motion_b))),
            std::string(label) + " pair submission failed");
        require(
            pair.previous_serial == capture_a.serial &&
                pair.current_serial == capture_b.serial,
            std::string(label) + " pair chronology is incorrect");
        require(
            operation_succeeded(synthesizer.wait_for_idle()),
            std::string(label) + " synthesis drain failed");

        const StereoPattern actual_current = readback_pattern(
            fixture,
            current_destinations[1].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        const StereoPattern actual_synthetic = readback_pattern(
            fixture,
            synthetic_destinations[0].Get(),
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        require(
            actual_current == input_current,
            std::string(label) + " current output is not a bit-exact copy of B");
        require_source_is_render_target(fixture, sources[0].Get());
        require_source_is_render_target(fixture, sources[1].Get());
        require(
            operation_succeeded(history->invalidate()),
            std::string(label) + " history invalidate failed");
        return actual_synthetic;
    };

    const auto validate_cropped_viewport = [&] {
        constexpr xrfg::D3D12ImageRect kCroppedRect{16, 20, 128, 40};
        ReprojectionViews cropped_views_a = make_reprojection_views(0.0F);
        ReprojectionViews cropped_views_b = make_reprojection_views(kYawRadians);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            cropped_views_a[eye].image_rect = kCroppedRect;
            cropped_views_b[eye].image_rect = kCroppedRect;
        }
        const StereoPattern cropped_previous = ray_direction_pattern(
            kRotationWidth, kRotationHeight, cropped_views_a);
        const StereoPattern cropped_current = ray_direction_pattern(
            kRotationWidth, kRotationHeight, cropped_views_b);
        const StereoPattern cropped_synthetic = synthesize(
            "cropped rotation-aware",
            cropped_views_a,
            cropped_views_b,
            cropped_views_b,
            cropped_previous,
            cropped_current);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            const double cropped_error = mean_absolute_rgb_error_rect(
                cropped_synthetic,
                cropped_current,
                kRotationWidth,
                eye,
                kCroppedRect,
                8);
            std::cout << "cropped rotation eye=" << eye
                      << " aware_mae=" << cropped_error << '\n';
            require(
                cropped_error <= 1.0,
                "cropped viewport camera mapping is inaccurate for eye " +
                    std::to_string(eye) + ": aware=" +
                    std::to_string(cropped_error));
        }
    };

    if (backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
        validate_cropped_viewport();
        return;
    }

    const StereoPattern rotation_aware = synthesize(
        "rotation-aware",
        views_a,
        views_b,
        views_b,
        previous,
        current);
    // Feed a dense B-to-A field that already includes the complete projective
    // head rotation. Subtracting the pose as a linear pixel displacement is
    // only an approximation and leaves rotation residue. The shader must map
    // the source endpoint back through the exact inverse OpenXR camera map.
    ComPtr<ID3D12Resource> pose_inclusive_game_motion =
        create_and_upload_game_motion_field(
            fixture,
            kRotationWidth,
            kRotationHeight,
            [&](UINT eye, UINT x, UINT y) {
                float source_x = static_cast<float>(x);
                float source_y = static_cast<float>(y);
                const bool valid = target_pixel_maps_to_source(
                    views_a[eye],
                    views_b[eye],
                    kRotationWidth,
                    kRotationHeight,
                    x,
                    y,
                    &source_x,
                    &source_y);
                return valid
                    ? std::array<float, 2>{
                          source_x - static_cast<float>(x),
                          source_y - static_cast<float>(y)}
                    : std::array<float, 2>{0.0F, 0.0F};
            });
    auto game_frame_a = std::make_shared<xrfg::DlssMotionVectorFrame>();
    game_frame_a->stream = 31;
    game_frame_a->epoch = 1;
    game_frame_a->serial = 1;
    game_frame_a->motion_vectors = pose_inclusive_game_motion;
    game_frame_a->producer_queue = fixture.queue();
    game_frame_a->output_width = kRotationWidth;
    game_frame_a->output_height = kRotationHeight;
    game_frame_a->motion_width = kRotationWidth;
    game_frame_a->motion_height = kRotationHeight;
    game_frame_a->resource_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    auto game_frame_b = std::make_shared<xrfg::DlssMotionVectorFrame>(*game_frame_a);
    game_frame_b->previous_serial = 1;
    game_frame_b->serial = 2;
    auto game_frame_a_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*game_frame_a);
    game_frame_a_right->stream = 32;
    game_frame_a_right->motion_slice = 1;
    auto game_frame_b_right = std::make_shared<xrfg::DlssMotionVectorFrame>(*game_frame_b);
    game_frame_b_right->stream = 32;
    game_frame_b_right->motion_slice = 1;
    auto game_set_a = std::make_shared<xrfg::DlssMotionVectorSet>();
    game_set_a->eye_count = kEyeCount;
    game_set_a->eyes = {game_frame_a, game_frame_a_right};
    auto game_set_b = std::make_shared<xrfg::DlssMotionVectorSet>();
    game_set_b->eye_count = kEyeCount;
    game_set_b->eyes = {game_frame_b, game_frame_b_right};
    const StereoPattern game_pose_separated = synthesize(
        "DLSS iterative endpoint inversion",
        views_a,
        views_b,
        views_b,
        previous,
        current,
        game_set_a,
        game_set_b);
    const StereoPattern uncompensated = synthesize(
        "uncompensated-flow baseline",
        identity_views,
        identity_views,
        identity_views,
        previous,
        current);

    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const double aware_error = mean_absolute_rgb_error(
            rotation_aware,
            current,
            kRotationWidth,
            kRotationHeight,
            eye,
            kEvaluationMargin);
        const double uncompensated_error = mean_absolute_rgb_error(
            uncompensated,
            current,
            kRotationWidth,
            kRotationHeight,
            eye,
            kEvaluationMargin);
        const double blend_error = mean_absolute_rgb_error(
            same_pixel_blend,
            current,
            kRotationWidth,
            kRotationHeight,
            eye,
            kEvaluationMargin);
        const double previous_error = mean_absolute_rgb_error(
            previous,
            current,
            kRotationWidth,
            kRotationHeight,
            eye,
            kEvaluationMargin);
        const double game_pose_error = mean_absolute_rgb_error(
            game_pose_separated,
            current,
            kRotationWidth,
            kRotationHeight,
            eye,
            kEvaluationMargin);
        double uncovered_total = 0.0;
        std::size_t uncovered_samples = 0;
        for (UINT y = 0; y < kRotationHeight; ++y) {
            for (UINT x = 0; x < kRotationWidth; ++x) {
                if (target_pixel_maps_to_source(
                        views_a[eye],
                        views_b[eye],
                        kRotationWidth,
                        kRotationHeight,
                        x,
                        y)) {
                    continue;
                }
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * kRotationWidth + x) *
                    kBytesPerPixel;
                for (UINT channel = 0; channel < 3; ++channel) {
                    uncovered_total += std::abs(
                        static_cast<int>(rotation_aware[eye][offset + channel]) -
                        static_cast<int>(current[eye][offset + channel]));
                    ++uncovered_samples;
                }
            }
        }
        require(uncovered_samples != 0, "rotation fixture has no uncovered target edge");
        const double uncovered_error =
            uncovered_total / static_cast<double>(uncovered_samples);
        std::cout << "rotation eye=" << eye
                  << " aware_mae=" << aware_error
                  << " game_pose_mae=" << game_pose_error
                  << " uncompensated_flow_mae=" << uncompensated_error
                  << " blend_mae=" << blend_error
                  << " previous_mae=" << previous_error
                  << " uncovered_mae=" << uncovered_error << '\n';
        require(
            aware_error < uncompensated_error * 0.35 &&
                aware_error < blend_error * 0.35 &&
                aware_error < previous_error * 0.25 &&
                uncovered_error <= 0.5,
            "rotation-aware synthesis does not materially beat uncompensated flow for eye " +
                std::to_string(eye) + ": aware=" + std::to_string(aware_error) +
                " uncompensated=" + std::to_string(uncompensated_error) +
                " uncovered=" + std::to_string(uncovered_error));
        require(
            game_pose_error <= 1.0,
            "DLSS vectors retained projective OpenXR rotation residue for eye " +
                std::to_string(eye) + ": game_pose=" +
                std::to_string(game_pose_error));
    }

    validate_cropped_viewport();
}

void test_double_wide_single_slice_views(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend =
        xrfg::D3D12OpticalFlowBackend::fidelity_fx,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options = {}) {
    constexpr UINT kHalfWidth = 64;
    constexpr UINT kDoubleWidth = kHalfWidth * 2U;
    constexpr UINT kDoubleHeight = 64;

    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_single_slice_texture(fixture, kDoubleWidth, kDoubleHeight),
        create_single_slice_texture(fixture, kDoubleWidth, kDoubleHeight),
    };
    std::array<ComPtr<ID3D12Resource>, 2> current_destinations{
        create_single_slice_texture(fixture, kDoubleWidth, kDoubleHeight),
        create_single_slice_texture(fixture, kDoubleWidth, kDoubleHeight),
    };
    std::array<ComPtr<ID3D12Resource>, 1> synthetic_destinations{
        create_single_slice_texture(fixture, kDoubleWidth, kDoubleHeight),
    };
    clear_double_wide_pattern(
        fixture, sources[0].Get(), kHalfWidth, kDoubleHeight);
    clear_double_wide_pattern(
        fixture, sources[1].Get(), kHalfWidth, kDoubleHeight);

    std::array<ID3D12Resource*, 2> source_pointers{
        sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{
        current_destinations[0].Get(), current_destinations[1].Get()};
    std::array<ID3D12Resource*, 1> synthetic_pointers{
        synthetic_destinations[0].Get()};

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(),
            fixture.queue(),
            std::span<ID3D12Resource* const>(
                source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "double-wide history initialization failed");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(),
            fixture.queue(),
            history,
            std::span<ID3D12Resource* const>(
                current_pointers.data(), current_pointers.size()),
            std::span<ID3D12Resource* const>(
                synthetic_pointers.data(), synthetic_pointers.size()),
            kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            backend,
            nvidia_options)),
        "double-wide synthesizer initialization failed");

    ReprojectionViews views = make_reprojection_views();
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        views[eye].image_rect = {
            eye * kHalfWidth, 0, kHalfWidth, kDoubleHeight};
        views[eye].array_slice = 0;
    }

    xrfg::D3D12HistoryCaptureTicket capture{};
    require(
        operation_succeeded(history->capture(0, &capture)) &&
            operation_succeeded(history->commit(capture)),
        "double-wide capture failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(
        operation_succeeded(synthesizer.submit_prime(
            capture, views, 0, &prime)),
        "double-wide prime failed");
    require_frame_start_gate(synthesizer, "double-wide frame-start gate");
    xrfg::D3D12FrameSynthesisTicket repeated{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture, views, views, 0, 1, &repeated)),
        "double-wide repeated pair failed");
    const auto validate_pattern = [&](ID3D12Resource* resource,
                                      const char* label,
                                      double maximum_mae) {
        const std::vector<std::uint8_t> pixels = readback_single_slice(
            fixture, resource, D3D12_RESOURCE_STATE_RENDER_TARGET);
        double total_error = 0.0;
        std::size_t sample_count = 0;
        for (UINT y = 0; y < kDoubleHeight; ++y) {
            for (UINT x = 0; x < kDoubleWidth; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * kDoubleWidth + x) *
                    kBytesPerPixel;
                const RgbaBytes expected = x < kHalfWidth
                    ? RgbaBytes{255, 0, 0, 255}
                    : RgbaBytes{0, 0, 255, 255};
                for (UINT channel = 0; channel < 3; ++channel) {
                    total_error += std::abs(
                        static_cast<int>(pixels[offset + channel]) -
                        static_cast<int>(expected[channel]));
                    ++sample_count;
                }
            }
        }
        const double mae = total_error / static_cast<double>(sample_count);
        if (maximum_mae > 0.0) {
            std::cout << label << " mae=" << mae << '\n';
        }
        require(
            mae <= maximum_mae,
            std::string(label) +
                " does not preserve both single-slice eye viewports: mae=" +
                std::to_string(mae));
    };
    validate_pattern(
        current_destinations[1].Get(), "double-wide current output", 0.0);
    validate_pattern(
        synthetic_destinations[0].Get(), "double-wide synthetic output", 0.0);

    xrfg::D3D12HistoryCaptureTicket advanced_capture{};
    require(
        operation_succeeded(history->capture(1, &advanced_capture)) &&
            operation_succeeded(history->commit(advanced_capture)),
        "double-wide advancing capture failed");
    xrfg::D3D12FrameSynthesisTicket advanced_pair{};
    const HRESULT advanced_pair_result = synthesizer.submit_pair(
        advanced_capture, views, views, 0, 0, &advanced_pair);
    require(
        operation_succeeded(advanced_pair_result),
        "double-wide advancing pair failed with HRESULT " +
            std::to_string(static_cast<std::int32_t>(advanced_pair_result)));
    require(
        operation_succeeded(synthesizer.wait_for_idle()),
        "double-wide advancing synthesis drain failed");
    validate_pattern(
        current_destinations[0].Get(),
        "double-wide advancing current output",
        0.0);
    validate_pattern(
        synthetic_destinations[0].Get(),
        "double-wide advancing synthetic output",
        backend == xrfg::D3D12OpticalFlowBackend::nvidia ? 2.0 : 0.0);
    require(
        operation_succeeded(history->invalidate()),
        "double-wide history invalidate failed");
}

void test_submission_backpressure_and_recovery(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options = {}) {
    constexpr UINT width = 1024;
    constexpr UINT height = 512;
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 3> current_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 2> synthetic_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(), sources[1].Get(), sources[2].Get()};
    std::array<ID3D12Resource*, 3> current_destination_pointers{
        current_destinations[0].Get(), current_destinations[1].Get(),
        current_destinations[2].Get()};
    std::array<ID3D12Resource*, 2> synthetic_destination_pointers{
        synthetic_destinations[0].Get(), synthetic_destinations[1].Get()};

    upload_pattern(
        fixture, sources[0].Get(),
        translated_motion_pattern(width, height, {0, 0}));
    upload_pattern(
        fixture, sources[1].Get(),
        translated_motion_pattern(width, height, {16, -16}));
    upload_pattern(
        fixture, sources[2].Get(),
        translated_motion_pattern(width, height, {32, -32}));

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(), fixture.queue(), source_pointers,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "backpressure history initialization failed");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(), fixture.queue(), history,
            current_destination_pointers, synthetic_destination_pointers,
            kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
            backend, nvidia_options)),
        "backpressure synthesizer initialization failed");

    ComPtr<ID3D12Fence> gate;
    require_hresult(
        fixture.device()->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gate.GetAddressOf())),
        "ID3D12Device::CreateFence(backpressure gate)");
    require_hresult(
        fixture.queue()->Wait(gate.Get(), 1),
        "ID3D12CommandQueue::Wait(backpressure gate)");

    const ReprojectionViews views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket capture_a{};
    require(
        operation_succeeded(history->capture(0, &capture_a)) &&
            operation_succeeded(history->commit(capture_a)),
        "backpressure capture A failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(
        operation_succeeded(
            synthesizer.submit_prime(capture_a, views, 0, &prime)),
        "backpressure prime failed");

    xrfg::D3D12HistoryCaptureTicket capture_b{};
    require(
        operation_succeeded(history->capture(1, &capture_b)) &&
            operation_succeeded(history->commit(capture_b)),
        "backpressure capture B failed");
    // Backpressure is per-resource, not global. A pair that reuses the
    // destination the prime is still writing - current index 0 here, the
    // prime's - must be refused, and refused without blocking: the caller
    // fails open on ERROR_BUSY and cannot afford a stall to learn that.
    xrfg::D3D12FrameSynthesisTicket collided{};
    const auto immediate_started = std::chrono::steady_clock::now();
    const HRESULT immediate_result = synthesizer.submit_pair(
        capture_b, views, views, 1, 0, &collided);
    const auto immediate_elapsed =
        std::chrono::steady_clock::now() - immediate_started;
    require(
        immediate_result == HRESULT_FROM_WIN32(ERROR_BUSY) &&
            collided.fence_value == 0 &&
            immediate_elapsed < std::chrono::milliseconds(50),
        "a pair reusing the prime's destination was not refused immediately");

    // A pair whose resources do not collide is admitted while the prime is
    // still outstanding, and its work queues behind the prime's on the GPU.
    // The synthesiser holds three work slots and alternating destinations so
    // that this is legal; there is deliberately no global gate that would
    // collapse it to one submission in flight.
    xrfg::D3D12FrameSynthesisTicket pair_ab{};
    require(
        operation_succeeded(synthesizer.submit_pair(
            capture_b, views, views, 0, 1, &pair_ab)) &&
            pair_ab.previous_serial == capture_a.serial &&
            pair_ab.current_serial == capture_b.serial &&
            pair_ab.fence_value > prime.fence_value,
        "a non-colliding pair was refused while earlier work was outstanding");

    const auto blocked_started = std::chrono::steady_clock::now();
    const HRESULT blocked_result =
        synthesizer.wait_for_previous_submission(100);
    const auto blocked_elapsed = std::chrono::steady_clock::now() - blocked_started;
    require(
        blocked_result == HRESULT_FROM_WIN32(ERROR_BUSY) &&
            blocked_elapsed >= std::chrono::milliseconds(80),
        "the drain wait did not block on unfinished bridge work");

    require_hresult(
        gate->Signal(1),
        "ID3D12Fence::Signal(backpressure release)");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    require(
        operation_succeeded(synthesizer.wait_for_previous_submission(100)),
        "the drain wait did not recover after the queue advanced");
    const HRESULT drain_result = synthesizer.wait_for_idle();
    require(
        operation_succeeded(drain_result),
        "backpressure final drain failed with HRESULT " +
            std::to_string(static_cast<std::int32_t>(drain_result)));
    require(
        operation_succeeded(history->invalidate()),
        "backpressure history invalidate failed");
}

void test_nvidia_serialized_eye_context_stress(
    D3D12WarpFixture& fixture,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options) {
    constexpr UINT width = 1024;
    constexpr UINT height = 512;
    constexpr std::uint32_t pair_count = 1000;
    std::array<ComPtr<ID3D12Resource>, 3> sources{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 3> current_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ComPtr<ID3D12Resource>, 3> synthetic_destinations{
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
        create_source_texture(fixture, width, height),
    };
    std::array<ID3D12Resource*, 3> source_pointers{
        sources[0].Get(), sources[1].Get(), sources[2].Get()};
    std::array<ID3D12Resource*, 3> current_pointers{
        current_destinations[0].Get(), current_destinations[1].Get(),
        current_destinations[2].Get()};
    std::array<ID3D12Resource*, 3> synthetic_pointers{
        synthetic_destinations[0].Get(), synthetic_destinations[1].Get(),
        synthetic_destinations[2].Get()};
    for (UINT index = 0; index < sources.size(); ++index) {
        upload_pattern(
            fixture,
            sources[index].Get(),
            translated_motion_pattern(
                width,
                height,
                {static_cast<int>(index * 16),
                 -static_cast<int>(index * 16)}));
    }

    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(
        operation_succeeded(history->initialize(
            fixture.device(), fixture.queue(), source_pointers,
            D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "NVIDIA context stress history initialization failed");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(
        operation_succeeded(synthesizer.initialize(
            fixture.device(), fixture.queue(), history, current_pointers,
            synthetic_pointers, kFormat,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            xrfg::D3D12OpticalFlowBackend::nvidia, nvidia_options)),
        "NVIDIA context stress synthesizer initialization failed");

    const ReprojectionViews views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket first{};
    require(
        operation_succeeded(history->capture(0, &first)) &&
            operation_succeeded(history->commit(first)),
        "NVIDIA context stress prime capture failed");
    xrfg::D3D12FrameSynthesisTicket prime{};
    require(
        operation_succeeded(
            synthesizer.submit_prime(first, views, 0, &prime)),
        "NVIDIA context stress prime failed");

    const auto started = std::chrono::steady_clock::now();
    for (std::uint32_t pair = 1; pair <= pair_count; ++pair) {
        const std::uint32_t index = static_cast<std::uint32_t>(
            pair % sources.size());
        xrfg::D3D12HistoryCaptureTicket capture{};
        HRESULT capture_result = E_FAIL;
        const auto capture_deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            capture_result = history->capture(index, &capture);
            if (capture_result == HRESULT_FROM_WIN32(ERROR_BUSY)) {
                Sleep(0);
            }
        } while (capture_result == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                 std::chrono::steady_clock::now() < capture_deadline);
        require(
            operation_succeeded(capture_result) &&
                operation_succeeded(history->commit(capture)),
            "NVIDIA context stress capture failed at pair " +
                std::to_string(pair) + " HRESULT " +
                std::to_string(static_cast<std::int32_t>(capture_result)));
        xrfg::D3D12FrameSynthesisTicket output{};
        HRESULT submit_result = E_FAIL;
        const auto submit_deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            submit_result = synthesizer.submit_pair(
                capture, views, views, index, index, &output);
            if (submit_result == HRESULT_FROM_WIN32(ERROR_BUSY)) {
                Sleep(0);
            }
        } while (submit_result == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                 std::chrono::steady_clock::now() < submit_deadline);
        require(
            operation_succeeded(submit_result),
            "NVIDIA context stress submit failed at pair " +
                std::to_string(pair) + " HRESULT " +
                std::to_string(static_cast<std::int32_t>(submit_result)) +
                " serial " + std::to_string(capture.serial) + " slot " +
                std::to_string(capture.slot));
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    require(
        operation_succeeded(synthesizer.wait_for_idle()) &&
            operation_succeeded(history->invalidate()),
        "NVIDIA context stress retirement failed");
    fixture.require_no_debug_errors();
    std::cout << "NVIDIA serialized eye-context stress passed "
              << pair_count << " pairs in " << elapsed.count() << " ms\n";
}

#include "nvidia_fast_patterns.inc"
#include "fg_focus_motion.inc" // DCS Control (0128)
#include "fg_cover.inc" // DCS Control (0130)
#define XRFG_BENCH_FG_EXTRAS 1 // DCS Control (0123): this tree has the quality keys
#include "fg_triple_bench.inc" // DCS Control (0123)
#include "fg_extras_async.inc" // DCS Control (0125)

}  // namespace

// DCS VR Control (0010): the smooth mouse cursor. A small arrow that moves
// further than its own size between two real frames over a textured,
// otherwise still image: in the generated frames it must appear exactly once,
// at its position for that frame's instant, with neither real frame's copy
// left behind; and wherever the detection cannot be sure (a look-alike next
// to it, no cursor, an idle mouse) every generated pixel must come out exactly
// as with the feature off.
constexpr UINT kCursorWidth = 320;
constexpr UINT kCursorHeight = 240;

[[nodiscard]] RgbaBytes cursor_background_texel(UINT x, UINT y, UINT eye) noexcept {
    // A panel-like texture: soft shading, grain and a few hard-edged blocks.
    std::uint32_t hash = (x * 73856093U) ^ (y * 19349663U) ^ (eye * 83492791U);
    hash ^= hash >> 13U;
    hash *= 0x5bd1e995U;
    hash ^= hash >> 15U;
    const float grain = static_cast<float>(hash & 31U) - 16.0F;
    const float xf = static_cast<float>(x);
    const float yf = static_cast<float>(y);
    float base = 70.0F + 30.0F * std::sin(xf * 0.05F) * std::cos(yf * 0.07F) + grain;
    if (((x / 40U) + (y / 30U)) % 5U == 0U) {
        base += 60.0F;
    }
    const auto channel = [](float value) noexcept {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 255.0F)));
    };
    return {channel(base + 6.0F), channel(base), channel(base * 0.8F + 10.0F), 255};
}

[[nodiscard]] StereoPattern cursor_background() {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        pattern[eye].resize(static_cast<std::size_t>(kCursorWidth) * kCursorHeight * kBytesPerPixel);
        for (UINT y = 0; y < kCursorHeight; ++y) {
            for (UINT x = 0; x < kCursorWidth; ++x) {
                const RgbaBytes texel = cursor_background_texel(x, y, eye);
                std::copy(texel.begin(), texel.end(), pattern[eye].begin() +
                    static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * kCursorWidth + x) * kBytesPerPixel));
            }
        }
    }
    return pattern;
}

using CursorPosition = std::array<int, 2>;

// A control marker in the manner of DCS's: a plain green cross, one colour
// and no outline, so it can only be matched by its shape.
[[nodiscard]] xrfg::D3D12CursorTemplate marker_template() noexcept {
    xrfg::D3D12CursorTemplate marker{};
    for (UINT y = 4; y < 19; ++y) {
        for (UINT x = 4; x < 19; ++x) {
            const bool bar = (x >= 10 && x < 13) || (y >= 10 && y < 13);
            marker.rgba[y * xrfg::kD3D12CursorTemplateSize + x] = bar ? 0xff28dc00U : 0U;
        }
    }
    return marker;
}

// (0011) DCS's cockpit cursor in the manner of its yellow cross (147): one
// colour, two 2-texel bars over 18x18 texels.
[[nodiscard]] xrfg::D3D12CursorTemplate yellow_cross_template() noexcept {
    xrfg::D3D12CursorTemplate cross{};
    for (UINT y = 7; y < 25; ++y) {
        for (UINT x = 7; x < 25; ++x) {
            const bool bar = (x >= 15 && x < 17) || (y >= 15 && y < 17);
            cross.rgba[y * xrfg::kD3D12CursorTemplateSize + x] = bar ? 0xff00ffffU : 0U;
        }
    }
    return cross;
}

// A cursor image as drawn: the template resized by nearest texel, the way
// the detection and the composition map pixels to texels.
struct Sprite {
    int size{};
    std::vector<std::uint32_t> rgba;
};

[[nodiscard]] Sprite make_sprite(const xrfg::D3D12CursorTemplate& source, float scale = 1.0F) {
    Sprite sprite;
    sprite.size = static_cast<int>(std::ceil(static_cast<float>(xrfg::kD3D12CursorTemplateSize) * scale));
    sprite.rgba.assign(static_cast<std::size_t>(sprite.size) * static_cast<std::size_t>(sprite.size), 0U);
    for (int y = 0; y < sprite.size; ++y) {
        for (int x = 0; x < sprite.size; ++x) {
            const int tx = static_cast<int>(std::floor((static_cast<float>(x) + 0.5F) / scale));
            const int ty = static_cast<int>(std::floor((static_cast<float>(y) + 0.5F) / scale));
            if (tx < static_cast<int>(xrfg::kD3D12CursorTemplateSize) &&
                ty < static_cast<int>(xrfg::kD3D12CursorTemplateSize)) {
                sprite.rgba[static_cast<std::size_t>(y * sprite.size + x)] =
                    source.rgba[static_cast<std::size_t>(ty) * xrfg::kD3D12CursorTemplateSize +
                        static_cast<std::size_t>(tx)];
            }
        }
    }
    return sprite;
}

void draw_cursor_sized(StereoPattern* pattern, UINT eye, UINT width, UINT height,
    CursorPosition at, const Sprite& sprite) {
    for (int ty = 0; ty < sprite.size; ++ty) {
        for (int tx = 0; tx < sprite.size; ++tx) {
            const std::uint32_t rgba = sprite.rgba[static_cast<std::size_t>(ty * sprite.size + tx)];
            const std::uint32_t alpha = rgba >> 24U;
            const int x = at[0] + tx;
            const int y = at[1] + ty;
            if (alpha == 0U || x < 0 || y < 0 || x >= static_cast<int>(width) ||
                y >= static_cast<int>(height)) {
                continue;
            }
            const std::size_t offset =
                (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * kBytesPerPixel;
            for (UINT channel = 0; channel < 3U; ++channel) {
                const std::uint32_t colour = (rgba >> (8U * channel)) & 0xffU;
                const std::uint32_t under = (*pattern)[eye][offset + channel];
                (*pattern)[eye][offset + channel] = static_cast<std::uint8_t>(
                    (colour * alpha + under * (255U - alpha) + 127U) / 255U);
            }
        }
    }
}

void draw_cursor(StereoPattern* pattern, UINT eye, CursorPosition at, const Sprite& sprite) {
    draw_cursor_sized(pattern, eye, kCursorWidth, kCursorHeight, at, sprite);
}

// (0011) As DCS's cockpit draws it (enlight/rayCursor.fx): the image as a
// spot, brighter at its centre (x0.5 at the rim to x1.5), lit by the scene so
// its yellow arrives orange, added over the panel with 30 % of the panel
// still showing under its opaque texels.
void draw_ray_cursor(StereoPattern* pattern, UINT eye, CursorPosition at, const Sprite& sprite) {
    const float half = static_cast<float>(sprite.size) * 0.5F;
    for (int ty = 0; ty < sprite.size; ++ty) {
        for (int tx = 0; tx < sprite.size; ++tx) {
            const std::uint32_t rgba = sprite.rgba[static_cast<std::size_t>(ty * sprite.size + tx)];
            const int x = at[0] + tx;
            const int y = at[1] + ty;
            if ((rgba >> 24U) == 0U || x < 0 || y < 0 || x >= static_cast<int>(kCursorWidth) ||
                y >= static_cast<int>(kCursorHeight)) {
                continue;
            }
            const float dx = (static_cast<float>(tx) + 0.5F - half) / half;
            const float dy = (static_cast<float>(ty) + 0.5F - half) / half;
            const float t = std::clamp(1.0F - (dx * dx + dy * dy), 0.0F, 1.0F);
            const float gain = (t * t * (3.0F - 2.0F * t) + 0.5F) / 1.5F;
            const std::array<float, 3> lit{235.0F, 150.0F, 20.0F};
            const std::size_t offset =
                (static_cast<std::size_t>(y) * kCursorWidth + static_cast<std::size_t>(x)) * kBytesPerPixel;
            for (UINT channel = 0; channel < 3U; ++channel) {
                const float under = static_cast<float>((*pattern)[eye][offset + channel]);
                (*pattern)[eye][offset + channel] = static_cast<std::uint8_t>(
                    std::lround(std::clamp(under * 0.3F + lit[channel] * gain, 0.0F, 255.0F)));
            }
        }
    }
}

void draw_cursor_into(StereoPattern* pattern, UINT width, UINT height, CursorPosition at,
    const Sprite& sprite) {
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        draw_cursor_sized(pattern, eye, width, height, at, sprite);
    }
}

struct CursorScenario {
    // The cursor's top-left corner in the previous frame, per eye, and how
    // far it moves (the same in both eyes: it is view-locked).
    std::array<CursorPosition, kEyeCount> previous{CursorPosition{60, 70}, CursorPosition{48, 70}};
    CursorPosition motion{24, 10};
    bool draw{true};
    // A second, identical arrow that does not move, relative to the
    // previous position.
    std::optional<CursorPosition> distractor;
    bool feature{true};
    bool mouse_moves{true};
    // DCS Control (0042): the mouse's movement when it is not `motion`.
    std::optional<CursorPosition> mouse;
    bool triple{false};
    // The cursor is the green marker rather than the arrow (both are
    // offered to the detection).
    bool marker{false};
    // How large DCS draws it against the 32x32 image.
    float scale{1.0F};
    // (0011) DCS's cockpit spot: the yellow cross drawn as draw_ray_cursor.
    bool ray{false};
    // (0011) Where the diagnostic capture goes (empty: none).
    std::filesystem::path capture;
    // Head yaw between the two frames (radians): the scene turns past the
    // view-locked cursor and the previous frame is warped into the current
    // camera.
    float yaw{0.0F};
    // DCS Control (0288): the synthesizer ran two frames and was rebuilt
    // (reconfigure) before these.
    bool rebuilt{false};
};

struct CursorRun {
    // The current camera's view without the cursor: what the generated
    // frame must show wherever the cursor is not.
    StereoPattern background;
    StereoPattern previous_frame;
    StereoPattern current_frame;
    StereoPattern current_output;
    std::array<StereoPattern, 2> synthetic;
    std::array<float, 2> fractions{0.5F, 0.5F};
    xrfg::D3D12SmoothCursorStats stats{};
};

[[nodiscard]] CursorRun run_cursor_scenario(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options,
    const CursorScenario& scenario) {
    const Sprite sprite = make_sprite(scenario.ray ? yellow_cross_template()
        : scenario.marker ? marker_template() : xrfg::built_in_arrow_template(), scenario.scale);
    const auto draw = [&](StereoPattern* pattern, UINT eye, CursorPosition at) {
        if (scenario.ray) {
            draw_ray_cursor(pattern, eye, at, sprite);
        } else {
            draw_cursor(pattern, eye, at, sprite);
        }
    };
    CursorRun run;
    const ReprojectionViews previous_views = make_reprojection_views();
    const ReprojectionViews current_views = make_reprojection_views(scenario.yaw);
    run.previous_frame = scenario.yaw == 0.0F
        ? cursor_background()
        : ray_direction_pattern(kCursorWidth, kCursorHeight, previous_views);
    run.current_frame = scenario.yaw == 0.0F
        ? run.previous_frame
        : ray_direction_pattern(kCursorWidth, kCursorHeight, current_views);
    run.background = run.current_frame;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const CursorPosition from = scenario.previous[eye];
        const CursorPosition to{from[0] + scenario.motion[0], from[1] + scenario.motion[1]};
        if (scenario.distractor) {
            const CursorPosition still{from[0] + (*scenario.distractor)[0], from[1] + (*scenario.distractor)[1]};
            draw(&run.previous_frame, eye, still);
            draw(&run.current_frame, eye, still);
        }
        if (scenario.draw) {
            draw(&run.previous_frame, eye, from);
            draw(&run.current_frame, eye, to);
        }
    }
    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, kCursorWidth, kCursorHeight),
        create_source_texture(fixture, kCursorWidth, kCursorHeight)};
    std::array<ComPtr<ID3D12Resource>, 2> currents{
        create_source_texture(fixture, kCursorWidth, kCursorHeight),
        create_source_texture(fixture, kCursorWidth, kCursorHeight)};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{
        create_source_texture(fixture, kCursorWidth, kCursorHeight),
        create_source_texture(fixture, kCursorWidth, kCursorHeight)};
    upload_pattern(fixture, sources[0].Get(), run.previous_frame);
    upload_pattern(fixture, sources[1].Get(), run.current_frame);
    std::array<ID3D12Resource*, 2> source_pointers{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
    std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(
                fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET)),
        "cursor: history initialization");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(
                fixture.device(), fixture.queue(), history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, backend, nvidia_options)),
        "cursor: synthesizer initialization");
    if (scenario.feature) {
        xrfg::D3D12SmoothCursorOptions options{};
        if (scenario.rebuilt) {
            // As the layer does it (0269): set up, frames, a rebuild, set up
            // again below - with the fence values going on (0288).
            xrfg::D3D12SmoothCursorOptions before{};
            before.enabled = true;
            before.templates.push_back(xrfg::built_in_arrow_template());
            require(synthesizer.set_smooth_cursor(before) == S_OK, "cursor: before the rebuild");
            xrfg::D3D12HistoryCaptureTicket earlier{};
            xrfg::D3D12FrameSynthesisTicket earlier_ticket{};
            require(operation_succeeded(history->capture(0, &earlier)) &&
                        operation_succeeded(history->commit(earlier)) &&
                        operation_succeeded(synthesizer.submit_prime(earlier, previous_views, 0, &earlier_ticket)),
                "cursor: prime before the rebuild");
            fixture.drain_queue(60'000);
            require(operation_succeeded(history->capture(1, &earlier)) &&
                        operation_succeeded(history->commit(earlier)) &&
                        operation_succeeded(synthesizer.submit_pair(
                            earlier, current_views, current_views, 0, 1, &earlier_ticket)),
                "cursor: pair before the rebuild");
            fixture.drain_queue(60'000);
            require(operation_succeeded(synthesizer.reconfigure(backend, nvidia_options)), "cursor: rebuild");
        }
        options.enabled = true;
        // DCS Control (0082): XRFG_TEST_CURSOR_FOLLOW=1 runs this rig with `cursor_follow_mouse`.
        options.follow_mouse = GetEnvironmentVariableA("XRFG_TEST_CURSOR_FOLLOW", nullptr, 0) != 0;
        options.templates.push_back(xrfg::built_in_arrow_template());
        options.templates.push_back(marker_template());
        options.templates.push_back(yellow_cross_template());
        options.capture_directory = scenario.capture;
        options.capture_limit = 1;
        options.capture_interval_ms = 0;
        require(synthesizer.set_smooth_cursor(options) == S_OK, "cursor: set_smooth_cursor");
    }
    synthesizer.note_cursor_position(1200, 700, 100'000);
    xrfg::D3D12HistoryCaptureTicket capture{};
    xrfg::D3D12FrameSynthesisTicket ticket{};
    require(operation_succeeded(history->capture(0, &capture)) &&
                operation_succeeded(history->commit(capture)) &&
                operation_succeeded(synthesizer.submit_prime(capture, previous_views, 0, &ticket)),
        "cursor: prime");
    if (scenario.feature) {
        xrfg::D3D12SmoothCursorOptions again{};
        again.enabled = true;
        again.templates.push_back(xrfg::built_in_arrow_template());
        require(synthesizer.set_smooth_cursor(again) == E_ILLEGAL_METHOD_CALL,
            "cursor: the templates were replaced after a submission");
    }
    require_frame_start_gate(synthesizer, "cursor: frame-start gate");
    const CursorPosition mouse = scenario.mouse.value_or(scenario.motion);
    synthesizer.note_cursor_position(
        scenario.mouse_moves ? 1200 + mouse[0] : 1200,
        scenario.mouse_moves ? 700 + mouse[1] : 700,
        100'011);
    std::optional<xrfg::D3D12ExtraSynthetic> extra;
    if (scenario.triple) {
        run.fractions = {1.0F / 3.0F, 2.0F / 3.0F};
        extra = xrfg::D3D12ExtraSynthetic{1, run.fractions[1]};
    }
    require(operation_succeeded(history->capture(1, &capture)) &&
                operation_succeeded(history->commit(capture)) &&
                operation_succeeded(synthesizer.submit_pair(
                    capture, current_views, current_views, 0, 1, &ticket, std::nullopt, {}, false,
                    run.fractions[0], extra)),
        "cursor: pair");
    // DCS Control (0233): the pair run to its end on the test's own bound
    // first. wait_for_idle bounds each fence wait at 2 s (0029: a fence nobody
    // signals must not hold the application), and on WARP each scenario's
    // pair with the cursor pass on (a new synthesizer, the pass's pixel shader
    // at its first use, see "cursor reacquire") takes 1.2-1.3 s alone, now
    // and then 2.5 s, and 1.6-1.9 s beside four other WARP tests (2026-12-13,
    // measured behind this drain; the pair always finished). With a full
    // build's load it crossed 2 s and the test failed at "cursor: idle" (10
    // of 10 runs beside four WARP tests and other builds, 0 of 10 alone).
    // submitted_reads_fence submits the held-back copy, so the drain behind
    // it covers all of the pair; a queue that never ends still fails here,
    // after 60 s. wait_for_idle then checks the same fences as before, now
    // complete.
    {
        const ULONGLONG settle_started = GetTickCount64();
        ComPtr<ID3D12Fence> reads;
        std::uint64_t reads_value = 0;
        if (synthesizer.submitted_reads_fence(reads.GetAddressOf(), &reads_value) == S_OK) {
            fixture.wait_for_fence(reads.Get(), reads_value, 60'000);
        }
        fixture.drain_queue(60'000);
        const ULONGLONG settled_ms = GetTickCount64() - settle_started;
        if (settled_ms > 2000) {
            std::cout << "cursor: the pair took " << settled_ms
                      << " ms to run (over wait_for_idle's 2 s bound)\n";
        }
    }
    require(operation_succeeded(synthesizer.wait_for_idle()), "cursor: idle");
    run.current_output = readback_pattern(fixture, currents[1].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    run.synthetic[0] = readback_pattern(fixture, synthetics[0].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (scenario.triple) {
        run.synthetic[1] = readback_pattern(fixture, synthetics[1].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    require(operation_succeeded(synthesizer.smooth_cursor_stats(&run.stats)), "cursor: stats");
    require(operation_succeeded(synthesizer.retire_previous()), "cursor: retire");
    return run;
}

struct CursorMeasure {
    // Opaque cursor texels at the expected position that differ by more than
    // 2/255 from the current real frame's cursor (the sprite's own colour,
    // or for DCS's spot what it left of the panel too), and the offset
    // (within 2 px) where the cursor matches best.
    std::size_t cursor_mismatches{};
    CursorPosition best_offset{};
    // Pixels near either real frame's position (but away from the expected
    // one): their mean distance from the true background, and the share of
    // them more than 40/255 away - a ghost.
    double ghost_mean{};
    double ghost_share{};
    // The same distance everywhere well away from the cursor: the
    // synthesis's own error on this scene, which the ghost region shares.
    double rest_mean{};
};

[[nodiscard]] CursorMeasure measure_cursor(
    const StereoPattern& output, const StereoPattern& background, const StereoPattern& current,
    UINT eye, CursorPosition from, CursorPosition to, CursorPosition expected, const Sprite& sprite) {
    const int kSize = sprite.size;
    const auto pixel = [&](const StereoPattern& pattern, int x, int y, UINT channel) {
        return static_cast<int>(pattern[eye][(static_cast<std::size_t>(y) * kCursorWidth +
            static_cast<std::size_t>(x)) * kBytesPerPixel + channel]);
    };
    const auto covered = [&](CursorPosition at, int x, int y, int grow) {
        for (int dy = -grow; dy <= grow; ++dy) {
            for (int dx = -grow; dx <= grow; ++dx) {
                const int tx = x + dx - at[0];
                const int ty = y + dy - at[1];
                if (tx >= 0 && ty >= 0 && tx < kSize && ty < kSize &&
                    (sprite.rgba[static_cast<std::size_t>(ty * kSize + tx)] >> 24U) != 0U) {
                    return true;
                }
            }
        }
        return false;
    };
    CursorMeasure measure{};
    std::size_t best = std::numeric_limits<std::size_t>::max();
    for (int oy = -2; oy <= 2; ++oy) {
        for (int ox = -2; ox <= 2; ++ox) {
            std::size_t mismatches = 0;
            for (int ty = 0; ty < kSize; ++ty) {
                for (int tx = 0; tx < kSize; ++tx) {
                    const std::uint32_t rgba = sprite.rgba[static_cast<std::size_t>(ty * kSize + tx)];
                    if ((rgba >> 24U) != 255U) {
                        continue;
                    }
                    const int x = expected[0] + ox + tx;
                    const int y = expected[1] + oy + ty;
                    for (UINT channel = 0; channel < 3U; ++channel) {
                        if (std::abs(pixel(output, x, y, channel) -
                                pixel(current, to[0] + tx, to[1] + ty, channel)) > 2) {
                            ++mismatches;
                            break;
                        }
                    }
                }
            }
            if (ox == 0 && oy == 0) {
                measure.cursor_mismatches = mismatches;
            }
            if (mismatches < best) {
                best = mismatches;
                measure.best_offset = {ox, oy};
            }
        }
    }
    double total = 0.0;
    std::size_t count = 0;
    std::size_t ghosts = 0;
    double rest_total = 0.0;
    std::size_t rest_count = 0;
    for (int y = 16; y + 16 < static_cast<int>(kCursorHeight); ++y) {
        for (int x = 16; x + 16 < static_cast<int>(kCursorWidth); ++x) {
            int distance = 0;
            for (UINT channel = 0; channel < 3U; ++channel) {
                distance = std::max(distance,
                    std::abs(pixel(output, x, y, channel) - pixel(background, x, y, channel)));
            }
            if (!covered(from, x, y, 8) && !covered(to, x, y, 8) && !covered(expected, x, y, 8)) {
                rest_total += distance;
                ++rest_count;
            }
            if (!(covered(from, x, y, 1) || covered(to, x, y, 1)) || covered(expected, x, y, 2)) {
                continue;
            }
            total += distance;
            ghosts += distance > 40 ? 1U : 0U;
            ++count;
        }
    }
    require(count > 0 && rest_count > 0, "cursor: no ghost region");
    measure.ghost_mean = total / static_cast<double>(count) / 255.0;
    measure.ghost_share = static_cast<double>(ghosts) / static_cast<double>(count);
    measure.rest_mean = rest_total / static_cast<double>(rest_count) / 255.0;
    return measure;
}

void test_smooth_cursor(
    D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx,
    xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options = {}) {
    const char* label = backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX";
    for (const int variant : {0, 1, 2, 3, 4, 5, 6, 7}) {
        // 2X, 3X, 2X while the head turns, the green marker in 2X, and the
        // arrow drawn a quarter larger and a fifth smaller than its image;
        // (0011) DCS's cockpit spot, twice its image in 2X and two and a half
        // times in 3X.
        const bool triple = variant == 1 || variant == 7;
        CursorScenario on{};
        on.triple = triple;
        on.yaw = variant == 2 ? 0.03F : 0.0F;
        on.marker = variant == 3;
        on.ray = variant >= 6;
        on.scale = variant == 4 ? 1.26F : variant == 5 ? 0.794F : variant == 6 ? 2.0F
            : variant == 7 ? 2.52F : 1.0F;
        if (on.ray) {
            on.previous = {CursorPosition{40, 50}, CursorPosition{28, 50}};
            on.motion = {70, 16};
        }
        const Sprite sprite = make_sprite(on.ray ? yellow_cross_template()
            : on.marker ? marker_template() : xrfg::built_in_arrow_template(), on.scale);
        CursorScenario off = on;
        off.feature = false;
        const CursorRun with = run_cursor_scenario(fixture, backend, nvidia_options, on);
        const CursorRun without = run_cursor_scenario(fixture, backend, nvidia_options, off);
        // DCS Control (0288): the same picture from a rebuilt synthesizer.
        if (variant == 0) {
            CursorScenario again = on;
            again.rebuilt = true;
            const CursorRun rebuilt = run_cursor_scenario(fixture, backend, nvidia_options, again);
            require(rebuilt.stats.drawn == with.stats.drawn && rebuilt.synthetic == with.synthetic &&
                    rebuilt.current_output == with.current_output,
                "cursor: a rebuilt synthesizer draws another picture");
        }
        // (0011) The NVIDIA path composes 3X's two synthetics in one pass:
        // the same frames as one pass per synthetic.
        if (triple && backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
            SetEnvironmentVariableW(L"XRFG_TRIPLE_TWO_PASSES", L"1");
            const CursorRun two_passes = run_cursor_scenario(fixture, backend, nvidia_options, on);
            SetEnvironmentVariableW(L"XRFG_TRIPLE_TWO_PASSES", nullptr);
            for (UINT output = 0; output < 2U; ++output) {
                std::size_t differing = 0;
                int largest = 0;
                for (UINT eye = 0; eye < kEyeCount; ++eye) {
                    for (std::size_t i = 0; i < with.synthetic[output][eye].size(); ++i) {
                        const int d = std::abs(static_cast<int>(with.synthetic[output][eye][i]) -
                            static_cast<int>(two_passes.synthetic[output][eye][i]));
                        differing += d != 0 ? 1U : 0U;
                        largest = std::max(largest, d);
                    }
                }
                std::cout << "3X single pass " << label << (on.ray ? " cockpit-spot" : "") << " output " << output
                          << ": differing bytes " << differing << ", largest " << largest << std::endl;
                require(differing == 0U,
                    "3X single pass: the synthetics differ from one pass per synthetic");
            }
        }
        // Real frames are never touched.
        require(with.current_output == with.current_frame && without.current_output == with.current_output,
            "cursor: the real frame changed");
        require(with.stats.pairs == 1 && with.stats.drawn == 1,
            std::string("cursor: the gate did not accept a clean moving cursor (") + label +
                ", pairs " + std::to_string(with.stats.pairs) + ", drawn " +
                std::to_string(with.stats.drawn) + ", not found " +
                std::to_string(with.stats.not_found) + ", score " +
                std::to_string(with.stats.low_score) + ", margin " +
                std::to_string(with.stats.ambiguous) + ", stereo " +
                std::to_string(with.stats.stereo) + ", jump " + std::to_string(with.stats.jump) +
                ", busy " + std::to_string(with.stats.busy) + ", last rejected 0x" +
                [&] { char text[16]{}; std::snprintf(text, sizeof(text), "%08x", with.stats.last_weak); return std::string(text); }() + ")");
        for (UINT output = 0; output < (triple ? 2U : 1U); ++output) {
            const float t = with.fractions[output];
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                const CursorPosition from = on.previous[eye];
                const CursorPosition to{from[0] + on.motion[0], from[1] + on.motion[1]};
                const CursorPosition expected{
                    to[0] + static_cast<int>(std::lround((from[0] - to[0]) * (1.0F - t))),
                    to[1] + static_cast<int>(std::lround((from[1] - to[1]) * (1.0F - t)))};
                const CursorMeasure good = measure_cursor(with.synthetic[output], with.background,
                    with.current_frame, eye, from, to, expected, sprite);
                const CursorMeasure bad = measure_cursor(without.synthetic[output], with.background,
                    with.current_frame, eye, from, to, expected, sprite);
                std::cout << "smooth cursor " << label << (triple ? " 3X" : " 2X")
                          << (on.yaw != 0.0F ? " turning" : "") << (on.marker ? " marker" : "")
                          << (on.ray ? " cockpit-spot" : "")
                          << (on.scale != 1.0F ? " scale=" + std::to_string(on.scale) : std::string())
                          << " t=" << t
                          << " eye=" << eye << ": on mismatches=" << good.cursor_mismatches
                          << " best_offset=(" << good.best_offset[0] << "," << good.best_offset[1]
                          << ") ghost_mean=" << good.ghost_mean << " ghost_share=" << good.ghost_share
                          << " rest_mean=" << good.rest_mean
                          << " | off mismatches=" << bad.cursor_mismatches
                          << " ghost_mean=" << bad.ghost_mean << " ghost_share=" << bad.ghost_share << '\n';
                require(good.cursor_mismatches == 0 && good.best_offset == CursorPosition{0, 0},
                    "cursor: not drawn exactly at its position for the generated instant");
                require(good.ghost_mean < good.rest_mean + 0.02 && good.ghost_share < 0.02,
                    "cursor: a stale copy is left in the generated frame");
                require(bad.ghost_share > 0.2 || bad.cursor_mismatches > 0,
                    "cursor: the scene does not show the problem without the feature");
            }
        }
    }

    // (0011) The diagnostic capture: the cockpit spot's pair writes both
    // crops, centred on each frame's detection, the overview and the figures.
    {
        const std::filesystem::path directory =
            std::filesystem::temp_directory_path() / ("xrfg-cursor-capture-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::remove_all(directory);
        std::filesystem::create_directories(directory);
        CursorScenario on{};
        on.ray = true;
        on.scale = 2.0F;
        on.previous = {CursorPosition{40, 50}, CursorPosition{28, 50}};
        on.motion = {70, 16};
        on.capture = directory;
        const CursorRun with = run_cursor_scenario(fixture, backend, nvidia_options, on);
        const std::wstring stem = L"cursor-capture-" + std::to_wstring(GetCurrentProcessId()) + L"-1";
        const auto read_file = [&](const wchar_t* suffix) {
            std::ifstream file(directory / (stem + suffix), std::ios::binary);
            return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        };
        // Written on a thread of their own, the figures last.
        for (int wait = 0; wait < 100; ++wait) {
            const std::vector<std::uint8_t> figures = read_file(L"-info.txt");
            if (std::string(figures.begin(), figures.end()).find("current:") != std::string::npos) {
                break;
            }
            Sleep(50);
        }
        const std::vector<std::uint8_t> current = read_file(L"-current.bmp");
        const std::vector<std::uint8_t> overview = read_file(L"-overview.bmp");
        const std::vector<std::uint8_t> info = read_file(L"-info.txt");
        require(with.stats.drawn == 1 && current.size() == 54U + 384U * 384U * 3U &&
                    read_file(L"-previous.bmp").size() == current.size() && !overview.empty() && !info.empty(),
            "cursor capture: the files were not written");
        // The crop is centred on the current detection: its centre pixel is
        // the cross's centre (the lit orange, not the panel).
        const std::size_t row = 384U * 3U;
        const std::size_t centre = 54U + (384U - 1U - 192U) * row + 192U * 3U;
        const int blue = current[centre], green = current[centre + 1U], red = current[centre + 2U];
        require(red > 200 && green > 100 && blue < 120,
            "cursor capture: the current crop is not centred on the cursor (" + std::to_string(red) + "," +
                std::to_string(green) + "," + std::to_string(blue) + ")");
        const std::string text(info.begin(), info.end());
        require(text.find("current: status 1") != std::string::npos, "cursor capture: the figures are missing");
        std::filesystem::remove_all(directory);
        std::cout << "smooth cursor " << label << ": diagnostic capture written and centred\n";
    }

    // A second identical arrow that stays still 34 px below: either could be
    // the cursor, so the gate must leave the frame exactly as without.
    {
        CursorScenario on{};
        on.distractor = CursorPosition{0, 34};
        CursorScenario off = on;
        off.feature = false;
        const CursorRun with = run_cursor_scenario(fixture, backend, nvidia_options, on);
        const CursorRun without = run_cursor_scenario(fixture, backend, nvidia_options, off);
        require(with.stats.pairs == 1 && with.stats.drawn == 0 &&
                    with.stats.ambiguous + with.stats.low_score + with.stats.jump > 0,
            "cursor: a look-alike next to the cursor was not rejected");
        require(with.synthetic[0] == without.synthetic[0],
            "cursor: a rejected pair changed the generated frame");
        std::cout << "smooth cursor " << label << ": look-alike rejected (ambiguous "
                  << with.stats.ambiguous << ", score " << with.stats.low_score << ", jump "
                  << with.stats.jump << "), output identical to off\n";
    }

    // DCS Control (0042): a match moving against the mouse (a HUD symbol
    // that looks like the cursor) is not the cursor: the gate refuses it and
    // the frame is left exactly as without.
    {
        CursorScenario against{};
        against.mouse = CursorPosition{-24, -10};
        CursorScenario against_off = against;
        against_off.feature = false;
        const CursorRun with = run_cursor_scenario(fixture, backend, nvidia_options, against);
        const CursorRun without = run_cursor_scenario(fixture, backend, nvidia_options, against_off);
        require(with.stats.pairs == 1 && with.stats.drawn == 0 && with.stats.jump == 1 &&
                    with.synthetic[0] == without.synthetic[0],
            "cursor: a match moving against the mouse was drawn (pairs " + std::to_string(with.stats.pairs) +
                ", drawn " + std::to_string(with.stats.drawn) + ", jump " + std::to_string(with.stats.jump) +
                ", not found " + std::to_string(with.stats.not_found) + ")");
        std::cout << "smooth cursor " << label << ": a match moving against the mouse rejected\n";
    }

    // No cursor in the frames, the mouse moving: nothing found, nothing
    // changed. The cursor moving, the mouse idle: nothing runs at all.
    {
        CursorScenario absent{};
        absent.draw = false;
        CursorScenario absent_off = absent;
        absent_off.feature = false;
        const CursorRun with = run_cursor_scenario(fixture, backend, nvidia_options, absent);
        const CursorRun without = run_cursor_scenario(fixture, backend, nvidia_options, absent_off);
        require(with.stats.pairs == 1 && with.stats.drawn == 0 && with.stats.not_found == 1 &&
                    with.synthetic[0] == without.synthetic[0],
            "cursor: frames without a cursor changed");
        CursorScenario idle{};
        idle.mouse_moves = false;
        CursorScenario idle_off = idle;
        idle_off.feature = false;
        const CursorRun idle_with = run_cursor_scenario(fixture, backend, nvidia_options, idle);
        const CursorRun idle_without = run_cursor_scenario(fixture, backend, nvidia_options, idle_off);
        require(idle_with.stats.idle_pairs == 1 && idle_with.stats.pairs == 0 &&
                    idle_with.synthetic[0] == idle_without.synthetic[0] &&
                    idle_with.current_output == idle_without.current_output,
            "cursor: an idle mouse changed the generated frame");
        std::cout << "smooth cursor " << label
                  << ": no cursor and idle mouse leave the output identical to off\n";
    }
}

// 3X composes both generated images of both eyes in one pass (NVIDIA). With an
// option that has a pipeline of its own on, the cursor's redraw after the first
// eye must not leave the plain one bound for the second: away from the cursor
// both eyes are, byte for byte, what they are without the cursor.
void test_triple_cursor_keeps_the_option(D3D12WarpFixture& fixture) {
    xrfg::D3D12NvidiaOpticalFlowOptions plain{};
    plain.foveated_layers = true;
    xrfg::D3D12NvidiaOpticalFlowOptions sharp = plain;
    sharp.fg_quality = xrfg::kFgQualitySharpComposition;
    CursorScenario with{};
    with.triple = true;
    with.yaw = 0.03F;
    CursorScenario without = with;
    without.feature = false;
    const auto run = [&](const xrfg::D3D12NvidiaOpticalFlowOptions& options, const CursorScenario& scenario) {
        return run_cursor_scenario(fixture, xrfg::D3D12OpticalFlowBackend::nvidia, options, scenario);
    };
    const CursorRun cursor = run(sharp, with);
    const CursorRun none = run(sharp, without);
    const CursorRun without_option = run(plain, without);
    require(cursor.stats.drawn == 1, "3X cursor with an option: the cursor was not redrawn");
    // Bytes that differ away from the cursor's places in the two frames.
    const auto differing = [&](const CursorRun& a, const CursorRun& b, UINT output, UINT eye) {
        constexpr int kReach = 48;
        const CursorPosition from = with.previous[eye];
        std::size_t count = 0;
        for (int y = 0; y < static_cast<int>(kCursorHeight); ++y)
            for (int x = 0; x < static_cast<int>(kCursorWidth); ++x) {
                if (x >= from[0] - kReach && x < from[0] + with.motion[0] + 32 + kReach &&
                    y >= from[1] - kReach && y < from[1] + with.motion[1] + 32 + kReach) continue;
                const std::size_t at = (static_cast<std::size_t>(y) * kCursorWidth + static_cast<std::size_t>(x)) *
                    kBytesPerPixel;
                for (std::size_t channel = 0; channel < kBytesPerPixel; ++channel)
                    count += a.synthetic[output][eye][at + channel] != b.synthetic[output][eye][at + channel];
            }
        return count;
    };
    std::array<std::array<std::size_t, kEyeCount>, 2> wrong{};
    for (UINT output = 0; output < 2U; ++output)
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            wrong[output][eye] = differing(cursor, none, output, eye);
            const std::size_t option = differing(none, without_option, output, eye);
            std::cout << "3X cursor with sharp_composition: output " << output << " eye " << eye << ": "
                      << wrong[output][eye] << " bytes away from the cursor not as without it (the option changes "
                      << option << ")\n";
            require(option > 100, "3X cursor with an option: the option changes nothing here, this proves nothing");
        }
    require(wrong == std::array<std::array<std::size_t, kEyeCount>, 2>{},
        "3X cursor with an option: an eye was composed without the option");
}

// DCS Control (0082): `[ofxr] cursor_follow_mouse`. A flight's case: the cursor
// leaves the tracking window in one frame (the mouse jumped) while something
// that looks like it stands still inside the window (there a HUD's symbols,
// here a second arrow). The tracker takes the look-alike, the gate refuses
// the pair (it moved against the mouse), and from then on:
//  - without the key the look-alike is tracked for good: it is found again
//    in every frame, the gate refuses every pair, and the cursor, moving
//    slowly 200 pixels away, is never searched for;
//  - with the key the frame after a refused pair is searched where
//    something moved: the cursor is found again, and after one more pair
//    (whose previous frame still holds the look-alike) every pair is drawn.
// Twelve frames, eleven pairs; the jump is between frames 2 and 3.
// Required: with the key at least 6 of the 9 pairs after the jump are drawn
// (measured: 7; the first two are the refused pair and the one whose
// previous frame still holds the look-alike) and accepted pairs are tracked
// from again; without it at most 1 (measured: 0, nine refused as jumps).
void test_cursor_reacquire(D3D12WarpFixture& fixture) {
    constexpr UINT kWidth = 640, kHeight = 480, kFrames = 12;
    const Sprite sprite = make_sprite(xrfg::built_in_arrow_template());
    StereoPattern background;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        background[eye].resize(static_cast<std::size_t>(kWidth) * kHeight * kBytesPerPixel);
        for (UINT y = 0; y < kHeight; ++y) {
            for (UINT x = 0; x < kWidth; ++x) {
                const RgbaBytes texel = cursor_background_texel(x % kCursorWidth, y % kCursorHeight, eye);
                std::copy(texel.begin(), texel.end(), background[eye].begin() +
                    static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * kWidth + x) * kBytesPerPixel));
            }
        }
    }
    // The look-alike, still, 40 pixels left of where the cursor starts.
    const CursorPosition look_alike{100, 200};
    std::array<CursorPosition, kFrames> positions{};
    for (UINT frame = 0; frame < kFrames; ++frame) {
        positions[frame] = frame < 3
            ? CursorPosition{140 + static_cast<int>(frame) * 6, 200 + static_cast<int>(frame) * 2}
            : CursorPosition{360 + static_cast<int>(frame) * 6, 150 + static_cast<int>(frame) * 4};
    }
    std::size_t last_wrong = 0;
    const auto run = [&](bool reacquire) {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources;
        std::array<ComPtr<ID3D12Resource>, 2> currents;
        std::array<ComPtr<ID3D12Resource>, 2> synthetics;
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT frame = 0; frame < kFrames; ++frame) {
            sources[frame] = create_source_texture(fixture, kWidth, kHeight);
            StereoPattern image = background;
            draw_cursor_into(&image, kWidth, kHeight, look_alike, sprite);
            draw_cursor_into(&image, kWidth, kHeight, positions[frame], sprite);
            upload_pattern(fixture, sources[frame].Get(), image);
            source_pointers[frame] = sources[frame].Get();
        }
        for (auto& texture : currents) texture = create_source_texture(fixture, kWidth, kHeight);
        for (auto& texture : synthetics) texture = create_source_texture(fixture, kWidth, kHeight);
        std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require_hresult(history->initialize(fixture.device(), fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor reacquire: history");
        xrfg::D3D12FrameSynthesizer synthesizer;
        require_hresult(synthesizer.initialize(fixture.device(), fixture.queue(), history,
            std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
            std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
            kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor reacquire: synthesizer");
        xrfg::D3D12SmoothCursorOptions options{};
        options.enabled = true;
        options.templates.push_back(xrfg::built_in_arrow_template());
        options.follow_mouse = reacquire;
        require(synthesizer.set_smooth_cursor(options) == S_OK, "cursor reacquire: set_smooth_cursor");
        ReprojectionViews views = make_reprojection_views();
        for (UINT eye = 0; eye < kEyeCount; ++eye)
            views[eye].image_rect = xrfg::D3D12ImageRect{0, 0, kWidth, kHeight};
        std::array<std::uint64_t, kFrames> drawn_after{};
        xrfg::D3D12SmoothCursorStats stats{};
        for (UINT frame = 0; frame < kFrames; ++frame) {
            // The mouse moves as the cursor does (a gain of 1).
            synthesizer.note_cursor_position(positions[frame][0], positions[frame][1],
                300'000U + static_cast<std::uint64_t>(frame) * 11U);
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require_hresult(history->capture(frame, &capture), "cursor reacquire: capture");
            require_hresult(history->commit(capture), "cursor reacquire: commit");
            require_hresult(frame == 0
                    ? synthesizer.submit_prime(capture, views, 0, &ticket)
                    : synthesizer.submit_pair(capture, views, views, 0, frame % 2U, &ticket),
                (std::string("cursor reacquire: submission of frame ") + std::to_string(frame)).c_str());
            // (The first pair on WARP: 1.4 s, the cursor pass's pixel shader at its first use.)
            // DCS Control (0233): kTestGateMs for every frame (500 ms after the
            // first expired under load).
            require_hresult(synthesizer.wait_for_previous_submission(kTestGateMs),
                "cursor reacquire: frame-start gate");
            // (As far as the GPU has got: a frame or two behind.)
            require_hresult(synthesizer.smooth_cursor_stats(&stats), "cursor reacquire: stats");
            drawn_after[frame] = stats.drawn;
        }
        require_hresult(synthesizer.wait_for_idle(), "cursor reacquire: idle");
        require_hresult(synthesizer.smooth_cursor_stats(&stats), "cursor reacquire: stats");
        // The last pair's synthetic against what it must show: the
        // background, the look-alike where it stands, the cursor once, half
        // way. Pixels more than 40 codes off, both eyes.
        {
            StereoPattern expected = background;
            draw_cursor_into(&expected, kWidth, kHeight, look_alike, sprite);
            draw_cursor_into(&expected, kWidth, kHeight,
                CursorPosition{(positions[kFrames - 2][0] + positions[kFrames - 1][0]) / 2,
                    (positions[kFrames - 2][1] + positions[kFrames - 1][1]) / 2}, sprite);
            const StereoPattern shown =
                readback_pattern(fixture, synthetics[0].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            last_wrong = 0;
            for (UINT eye = 0; eye < kEyeCount; ++eye)
                for (std::size_t at = 0; at < shown[eye].size(); at += kBytesPerPixel) {
                    bool differs = false;
                    for (UINT channel = 0; channel < 3; ++channel)
                        differs = differs || std::abs(static_cast<int>(shown[eye][at + channel]) -
                            static_cast<int>(expected[eye][at + channel])) > 40;
                    last_wrong += differs ? 1U : 0U;
                }
        }
        require_hresult(history->invalidate(), "cursor reacquire: history invalidate");
        std::cout << "cursor reacquire " << (reacquire ? "on" : "off") << ": pairs " << stats.pairs << " drawn "
                  << stats.drawn << " (drawn after each frame:";
        for (const std::uint64_t value : drawn_after) std::cout << ' ' << value;
        std::cout << "), not found " << stats.not_found << " low score " << stats.low_score << " ambiguous "
                  << stats.ambiguous << " stereo " << stats.stereo << " jump " << stats.jump << ", acquired "
                  << stats.acquired << " tracked " << stats.tracked << ", another candidate than the best score "
                  << stats.picked << "; last synthetic: " << last_wrong << " pixels wrong\n";
        return std::pair<xrfg::D3D12SmoothCursorStats, std::uint64_t>{stats, stats.drawn};
    };
    const auto with = run(true);
    const std::size_t wrong_with = last_wrong;
    const auto without = run(false);
    const std::size_t wrong_without = last_wrong;
    // (Measured: 10 pixels with the key, at the sprite's rim, and 339 without.)
    require(wrong_with <= 20, "cursor reacquire: with the key the last synthetic is not the cursor once, half way");
    require(wrong_without >= 60, "cursor reacquire: without the key the last synthetic is right too");
    require(with.first.pairs == kFrames - 1U && without.first.pairs == kFrames - 1U,
        "cursor reacquire: a pair was not judged");
    // (The two pairs before the jump are refused either way: the look-alike
    // is 40 pixels from the cursor, an identical sprite inside the window.)
    require(without.second <= 1U,
        "cursor reacquire: without the key the look-alike did not hold the tracker, so the case proves nothing");
    require(with.second >= 6U, "cursor reacquire: with the key the cursor was not found again after the jump");
    require(with.first.tracked > 0U, "cursor reacquire: accepted pairs are not tracked from");
    std::cout << "smooth cursor reacquire after a refused pair passed\n";
}

// With `cursor_follow_mouse`, a cursor whose believed place went out of date is
// found by the first pairs that hold it in both frames:
//  - after a gap: two pairs, then frames that are only primed while the mouse
//    carries the cursor 200 pixels away, then pairs again: the first is drawn;
//  - on images whose field of view follows the gaze: the view steps by 150
//    pixels at a frame that does not show the cursor. The pair into that frame
//    and the one out of it cannot be drawn, the next one is.
void test_cursor_belief_out_of_date(D3D12WarpFixture& fixture) {
    constexpr UINT kWidth = 640, kHeight = 480;
    struct Frame {
        CursorPosition mouse{}; // the cursor's place, in the first frame's image
        bool pair{true};
        bool shown{true};
        int view_shift{}; // the image's left edge, in pixels right of the first frame's
    };
    const Sprite sprite = make_sprite(xrfg::built_in_arrow_template());
    // The pairs drawn after each frame.
    const auto run = [&](const char* name, const std::vector<Frame>& frames, bool gaze) {
        std::vector<ComPtr<ID3D12Resource>> sources;
        std::vector<ID3D12Resource*> source_pointers;
        for (const Frame& frame : frames) {
            StereoPattern image;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                image[eye].resize(static_cast<std::size_t>(kWidth) * kHeight * kBytesPerPixel);
                for (UINT y = 0; y < kHeight; ++y)
                    for (UINT x = 0; x < kWidth; ++x) {
                        const RgbaBytes texel = cursor_background_texel(
                            (x + static_cast<UINT>(frame.view_shift)) % kCursorWidth, y % kCursorHeight, eye);
                        std::copy(texel.begin(), texel.end(), image[eye].begin() +
                            static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * kWidth + x) * kBytesPerPixel));
                    }
            }
            if (frame.shown)
                draw_cursor_into(&image, kWidth, kHeight,
                    CursorPosition{frame.mouse[0] - frame.view_shift, frame.mouse[1]}, sprite);
            sources.push_back(create_source_texture(fixture, kWidth, kHeight));
            upload_pattern(fixture, sources.back().Get(), image);
            source_pointers.push_back(sources.back().Get());
        }
        std::array<ComPtr<ID3D12Resource>, 2> currents;
        std::array<ComPtr<ID3D12Resource>, 2> synthetics;
        for (auto& texture : currents) texture = create_source_texture(fixture, kWidth, kHeight);
        for (auto& texture : synthetics) texture = create_source_texture(fixture, kWidth, kHeight);
        std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
        auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require_hresult(history->initialize(fixture.device(), fixture.queue(),
            std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
            D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor belief: history");
        xrfg::D3D12NvidiaOpticalFlowOptions flow{};
        flow.foveated_layers = gaze; // places by their tangents (kCursorFlagFoveatedFocus)
        xrfg::D3D12FrameSynthesizer synthesizer;
        require_hresult(synthesizer.initialize(fixture.device(), fixture.queue(), history,
            std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
            std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
            kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, flow),
            "cursor belief: synthesizer");
        xrfg::D3D12SmoothCursorOptions options{};
        options.enabled = true;
        options.templates.push_back(xrfg::built_in_arrow_template());
        options.follow_mouse = true;
        require(synthesizer.set_smooth_cursor(options) == S_OK, "cursor belief: set_smooth_cursor");
        const std::shared_ptr<xrfg::D3D12FoveatedLink> link =
            gaze ? std::make_shared<xrfg::D3D12FoveatedLink>() : nullptr;
        std::vector<std::uint64_t> drawn;
        xrfg::D3D12SmoothCursorStats stats{};
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const Frame& frame = frames[index];
            ReprojectionViews views = make_reprojection_views();
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                views[eye].image_rect = xrfg::D3D12ImageRect{0, 0, kWidth, kHeight};
                const float left = std::tan(views[eye].fov.angle_left);
                const float right = std::tan(views[eye].fov.angle_right);
                const float shift = (right - left) * static_cast<float>(frame.view_shift) / static_cast<float>(kWidth);
                if (frame.view_shift != 0) {
                    views[eye].fov.angle_left = std::atan(left + shift);
                    views[eye].fov.angle_right = std::atan(right + shift);
                }
            }
            if (gaze) synthesizer.set_foveated_link(link, true, 1000U * (index + 1U));
            synthesizer.note_cursor_position(frame.mouse[0], frame.mouse[1], 300'000U + index * 11U);
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require_hresult(history->capture(static_cast<std::uint32_t>(index), &capture), "cursor belief: capture");
            require_hresult(history->commit(capture), "cursor belief: commit");
            const UINT output = static_cast<UINT>(index % 2U);
            if (!frame.pair) // as the layer does before a frame that starts a new history
                require_hresult(synthesizer.retire_previous(), "cursor belief: retire");
            require_hresult(frame.pair ? synthesizer.submit_pair(capture, views, views, 0, output, &ticket)
                                       : synthesizer.submit_prime(capture, views, output, &ticket),
                (std::string("cursor belief: submission of frame ") + std::to_string(index)).c_str());
            require_hresult(synthesizer.wait_for_previous_submission(kTestGateMs), "cursor belief: frame-start gate");
            fixture.drain_queue(60'000);
            require_hresult(synthesizer.smooth_cursor_stats(&stats), "cursor belief: stats");
            drawn.push_back(stats.drawn);
        }
        require_hresult(synthesizer.wait_for_idle(), "cursor belief: idle");
        require_hresult(history->invalidate(), "cursor belief: history invalidate");
        std::cout << "cursor belief, " << name << ": pairs drawn after each frame:";
        for (const std::uint64_t value : drawn) std::cout << ' ' << value;
        std::cout << " (of " << stats.pairs << "; not found " << stats.not_found << ", jump " << stats.jump << ")\n";
        return drawn;
    };
    std::vector<Frame> gap;
    for (int frame = 0; frame < 9; ++frame) {
        const int primed = std::clamp(frame - 2, 0, 3); // of frames 3, 4 and 5
        gap.push_back({{140 + frame * 8 + primed * 64, 200 + frame * 4}, frame != 0 && (frame < 3 || frame > 5)});
    }
    const std::vector<std::uint64_t> after_gap = run("a gap", gap, false);
    std::vector<Frame> gaze;
    for (int frame = 0; frame < 8; ++frame)
        gaze.push_back({{240 + frame * 8, 200 + frame * 4}, frame != 0, frame != 3, frame < 3 ? 0 : 150});
    const std::vector<std::uint64_t> after_gaze = run("a gaze step", gaze, true);
    require(after_gap[2] == 2U && after_gaze[2] == 2U, "cursor belief: the first two pairs were not drawn");
    require(after_gap[6] == 3U, "cursor belief: the first pair after a gap was searched at the old place");
    require(after_gap.back() == 5U, "cursor belief: a later pair after the gap was not drawn");
    require(after_gaze[5] == 3U, "cursor belief: a gaze step left the search at the old image's place");
    require(after_gaze.back() == 5U, "cursor belief: a later pair after the gaze step was not drawn");
}

// DCS Control (0082): XRFG_TEST_CURSOR_REPLAY=<folder>, with
// XRFG_TEST_DCS_BIN (the game's cursor images): sequences of real captured
// frames through the detection, with the key off and on. The folder holds
// <name>.txt ("width height frames enlarge", then "mouse_x mouse_y cursor_x
// cursor_y" per frame) and <name>.rgba (per frame, view 0 then view 1, RGBA
// rows) for the names focus, periphery, composed; made by
// artifacts\foveated\rig\make_cursor_replay.py from the cursor rig's
// captures (too large for the repository: 30 to 220 MB each). Nothing is
// required: the counts are printed. `enlarge` (the periphery layer's
// detection, D3D12SmoothCursorOptions::small_sprite_enlarge).
void test_cursor_replay(D3D12WarpFixture& fixture) {
    std::array<wchar_t, 512> folder_text{};
    const DWORD folder_length = GetEnvironmentVariableW(L"XRFG_TEST_CURSOR_REPLAY", folder_text.data(),
        static_cast<DWORD>(folder_text.size()));
    std::array<wchar_t, 512> dcs_bin{};
    const DWORD bin_length = GetEnvironmentVariableW(L"XRFG_TEST_DCS_BIN", dcs_bin.data(),
        static_cast<DWORD>(dcs_bin.size()));
    if (folder_length == 0 || folder_length >= folder_text.size() || bin_length == 0 ||
        bin_length >= dcs_bin.size()) {
        return;
    }
    const xrfg::CursorTemplateSet dcs = xrfg::load_dcs_cursor_templates(std::filesystem::path(dcs_bin.data()));
    require(dcs.source == xrfg::CursorTemplateSource::dcs_file, "cursor replay: the game's cursor images");
    const std::filesystem::path folder(folder_text.data());
    for (const char* name : {"focus", "periphery", "composed"}) {
        std::ifstream list(folder / (std::string(name) + ".txt"));
        UINT width = 0, height = 0, frames = 0;
        float enlarge = 0.0F;
        // The header's fifth number: 1, the swapchain is sRGB (the detection
        // then reads linear values, as from the game's composed and periphery
        // swapchains); 0 or missing, the bytes as they are (the focus layer).
        int srgb = 0;
        std::string header;
        std::getline(list, header);
        std::istringstream header_fields(header);
        header_fields >> width >> height >> frames >> enlarge >> srgb;
        if (width == 0 || height == 0 || frames < 3) {
            std::cout << "cursor replay " << name << ": no fixture\n";
            continue;
        }
        std::vector<std::array<int, 2>> mouse(frames);
        for (UINT frame = 0; frame < frames; ++frame) {
            float cursor_x = 0.0F, cursor_y = 0.0F;
            list >> mouse[frame][0] >> mouse[frame][1] >> cursor_x >> cursor_y;
        }
        std::ifstream pixels(folder / (std::string(name) + ".rgba"), std::ios::binary);
        const std::size_t view_bytes = static_cast<std::size_t>(width) * height * kBytesPerPixel;
        std::vector<StereoPattern> images(frames);
        for (UINT frame = 0; frame < frames; ++frame) {
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                images[frame][eye].resize(view_bytes);
                pixels.read(reinterpret_cast<char*>(images[frame][eye].data()),
                    static_cast<std::streamsize>(view_bytes));
            }
        }
        require(static_cast<bool>(pixels), std::string("cursor replay ") + name + ": the pixel file is short");
        // Typeless textures, so that an sRGB view of them can be asked for.
        const auto create_replay_texture = [&]() {
            const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
            D3D12_RESOURCE_DESC description = stereo_texture_description(width, height);
            description.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            ComPtr<ID3D12Resource> texture;
            require_hresult(fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE,
                &description, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                IID_PPV_ARGS(texture.GetAddressOf())), "cursor replay: texture");
            return texture;
        };
        const DXGI_FORMAT view_format = srgb != 0 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : kFormat;
        for (const bool reacquire : {false, true}) {
            std::vector<ComPtr<ID3D12Resource>> sources(frames);
            std::vector<ID3D12Resource*> source_pointers(frames);
            for (UINT frame = 0; frame < frames; ++frame) {
                sources[frame] = create_replay_texture();
                upload_pattern(fixture, sources[frame].Get(), images[frame]);
                source_pointers[frame] = sources[frame].Get();
            }
            std::array<ComPtr<ID3D12Resource>, 2> currents{create_replay_texture(), create_replay_texture()};
            std::array<ComPtr<ID3D12Resource>, 2> synthetics{create_replay_texture(), create_replay_texture()};
            std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
            std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
            auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
            require_hresult(history->initialize(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor replay: history");
            xrfg::D3D12FrameSynthesizer synthesizer;
            require_hresult(synthesizer.initialize(fixture.device(), fixture.queue(), history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                view_format, D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor replay: synthesizer");
            xrfg::D3D12SmoothCursorOptions options{};
            options.enabled = true;
            options.templates = dcs.templates;
            options.follow_mouse = reacquire;
            // Foveated layers, round 8: the periphery layer's detection.
            options.small_sprite = enlarge > 1.0F;
            options.small_sprite_enlarge = enlarge;
            require(synthesizer.set_smooth_cursor(options) == S_OK, "cursor replay: set_smooth_cursor");
            ReprojectionViews views = make_reprojection_views();
            for (UINT eye = 0; eye < kEyeCount; ++eye)
                views[eye].image_rect = xrfg::D3D12ImageRect{0, 0, width, height};
            for (UINT frame = 0; frame < frames; ++frame) {
                synthesizer.note_cursor_position(mouse[frame][0], mouse[frame][1],
                    400'000U + static_cast<std::uint64_t>(frame) * 22U);
                xrfg::D3D12HistoryCaptureTicket capture{};
                xrfg::D3D12FrameSynthesisTicket ticket{};
                require_hresult(history->capture(frame, &capture), "cursor replay: capture");
                require_hresult(history->commit(capture), "cursor replay: commit");
                require_hresult(frame == 0
                        ? synthesizer.submit_prime(capture, views, 0, &ticket)
                        : synthesizer.submit_pair(capture, views, views, 0, frame % 2U, &ticket),
                    "cursor replay: submission");
                require_frame_start_gate(synthesizer, "cursor replay: frame-start gate");
            }
            require_hresult(synthesizer.wait_for_idle(), "cursor replay: idle");
            xrfg::D3D12SmoothCursorStats stats{};
            require_hresult(synthesizer.smooth_cursor_stats(&stats), "cursor replay: stats");
            require_hresult(history->invalidate(), "cursor replay: history invalidate");
            std::cout << "cursor replay " << name << " " << width << " x " << height << (srgb != 0 ? " sRGB" : "")
                      << " (enlarge " << enlarge
                      << "), cursor_follow_mouse " << (reacquire ? "on" : "off") << ": pairs " << stats.pairs
                      << " drawn " << stats.drawn << ", not found " << stats.not_found << " low score "
                      << stats.low_score << " ambiguous " << stats.ambiguous << " stereo " << stats.stereo
                      << " jump " << stats.jump << " busy " << stats.busy << ", acquired " << stats.acquired
                      << " tracked " << stats.tracked << "; last weak: template " << (stats.last_weak & 0xffU)
                      << " scale step " << ((stats.last_weak >> 8U) & 0xffU) << " score "
                      << static_cast<float>((stats.last_weak >> 16U) & 0xffU) / 255.0F << " look-alike "
                      << static_cast<float>(stats.last_weak >> 24U) / 255.0F << '\n';
        }
    }
}

// >>> cursor replay full
#define XRFG_CURSOR_REPLAY_TWO_LAYERS // this tree has the two layers
// DCS Control (0082): XRFG_TEST_CURSOR_REPLAY_FULL=<folder> (with
// XRFG_TEST_DCS_BIN), NVIDIA hardware: real captured frame crops through the
// detection as the flight ran it. Each crop sits at its origin inside an
// image of the swapchain's real size (the gate's rules scale with it); one
// swapchain, one view and one detection per eye, as DCS submits; the real
// mouse positions; a warm-up before the judged pairs (the file's `order` and
// `judge`). Two layers: the periphery and the focus swapchain of an eye are
// linked as the layer links them (periphery first). The folder is made by
// artifacts\foveated\notes-r4\cursor-fix-tools\make_replay_full.py. Nothing
// is required: one line per pair and unit is printed (what the gate did and
// what each frame's detection held), and with XRFG_TEST_CURSOR_REPLAY_OUT
// the judged pairs' synthetics around the cursor are written there.
// XRFG_TEST_CURSOR_REPLAY_KEYS: "0", "1" or "01" (default) = follow_mouse.
struct ReplayUnit {
    std::string layer;
    int eye{};
    UINT full_width{}, full_height{}, crop_width{}, crop_height{}, origin_x{}, origin_y{};
    int srgb{};
    std::array<float, 4> tangents{};
    std::array<int, 3> fill{};
    std::string file;
    std::string backdrop; // "-" or a file of two whole frames, alternated under the crop
    std::vector<std::uint8_t> pixels;
    std::map<UINT, std::array<UINT, 4>> windows;
};

struct ReplayPipeline {
    std::array<ComPtr<ID3D12Resource>, 3> sources;
    std::array<ComPtr<ID3D12Resource>, 2> backdrops;
    std::array<ComPtr<ID3D12Resource>, 2> currents;
    std::array<ComPtr<ID3D12Resource>, 2> synthetics;
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
    std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    xrfg::D3D12SmoothCursorStats last{};
    std::filesystem::path captures;
    UINT capture_index{};
    std::uint64_t judged{}, drawn{};
    // The composition's GPU time of every pair (it holds the cursor's redraw), and whether the pair was redrawn.
    std::vector<std::uint64_t> composition;
    std::vector<bool> redrawn;
    void take_timings() {
        xrfg::D3D12NvidiaGpuTiming timing{};
        while (synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK)
            if (timing.previous_serial != 0) composition.push_back(timing.composition_microseconds);
    }
};

void replay_copy_in(D3D12WarpFixture& fixture, ID3D12Resource* texture, const std::uint8_t* pixels, UINT width,
    UINT height, UINT at_x, UINT at_y) {
    const UINT pitch = (width * kBytesPerPixel + 255U) & ~255U;
    ComPtr<ID3D12Resource> upload = create_buffer(fixture, D3D12_HEAP_TYPE_UPLOAD,
        static_cast<UINT64>(pitch) * height, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    const D3D12_RANGE no_read{0, 0};
    require_hresult(upload->Map(0, &no_read, &mapped), "cursor replay full: Map(upload)");
    for (UINT y = 0; y < height; ++y)
        std::memcpy(static_cast<std::byte*>(mapped) + static_cast<std::size_t>(y) * pitch,
            pixels + static_cast<std::size_t>(y) * width * kBytesPerPixel,
            static_cast<std::size_t>(width) * kBytesPerPixel);
    upload->Unmap(0, nullptr);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
        const D3D12_RESOURCE_BARRIER in = transition_barrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(1, &in);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = upload.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_TYPELESS, width, height, 1, pitch};
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = texture;
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&destination, at_x, at_y, 0, &source, nullptr);
        const D3D12_RESOURCE_BARRIER out = transition_barrier(texture, D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &out);
    });
}

std::vector<std::uint8_t> replay_copy_out(D3D12WarpFixture& fixture, ID3D12Resource* texture, UINT at_x, UINT at_y,
    UINT width, UINT height) {
    const UINT pitch = (width * kBytesPerPixel + 255U) & ~255U;
    ComPtr<ID3D12Resource> readback = create_buffer(fixture, D3D12_HEAP_TYPE_READBACK,
        static_cast<UINT64>(pitch) * height, D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
        const D3D12_RESOURCE_BARRIER in = transition_barrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &in);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_TYPELESS, width, height, 1, pitch};
        const D3D12_BOX box{at_x, at_y, 0, at_x + width, at_y + height, 1};
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, &box);
        const D3D12_RESOURCE_BARRIER out = transition_barrier(texture, D3D12_RESOURCE_STATE_COPY_SOURCE,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &out);
    });
    std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * height * kBytesPerPixel);
    void* mapped = nullptr;
    require_hresult(readback->Map(0, nullptr, &mapped), "cursor replay full: Map(readback)");
    for (UINT y = 0; y < height; ++y)
        std::memcpy(result.data() + static_cast<std::size_t>(y) * width * kBytesPerPixel,
            static_cast<const std::byte*>(mapped) + static_cast<std::size_t>(y) * pitch,
            static_cast<std::size_t>(width) * kBytesPerPixel);
    const D3D12_RANGE no_write{0, 0};
    readback->Unmap(0, &no_write);
    return result;
}

void test_cursor_replay_full(D3D12WarpFixture& fixture) {
    std::array<wchar_t, 512> folder_text{}, dcs_bin{}, out_text{};
    std::array<char, 8> keys_text{};
    const DWORD folder_length = GetEnvironmentVariableW(L"XRFG_TEST_CURSOR_REPLAY_FULL", folder_text.data(),
        static_cast<DWORD>(folder_text.size()));
    const DWORD bin_length = GetEnvironmentVariableW(L"XRFG_TEST_DCS_BIN", dcs_bin.data(),
        static_cast<DWORD>(dcs_bin.size()));
    const DWORD out_length = GetEnvironmentVariableW(L"XRFG_TEST_CURSOR_REPLAY_OUT", out_text.data(),
        static_cast<DWORD>(out_text.size()));
    const DWORD keys_length = GetEnvironmentVariableA("XRFG_TEST_CURSOR_REPLAY_KEYS", keys_text.data(),
        static_cast<DWORD>(keys_text.size()));
    require(folder_length != 0 && folder_length < folder_text.size() && bin_length != 0 &&
        bin_length < dcs_bin.size(), "cursor replay full: XRFG_TEST_CURSOR_REPLAY_FULL and XRFG_TEST_DCS_BIN");
    const std::string keys = keys_length != 0 && keys_length < keys_text.size() ? keys_text.data() : "01";
    const xrfg::CursorTemplateSet dcs = xrfg::load_dcs_cursor_templates(std::filesystem::path(dcs_bin.data()));
    require(dcs.source == xrfg::CursorTemplateSource::dcs_file, "cursor replay full: the game's cursor images");
    const std::filesystem::path folder(folder_text.data());
    const std::filesystem::path out_folder(out_length != 0 && out_length < out_text.size() ? out_text.data() : L"");
    const std::string stretch = folder.filename().string();
    std::ifstream list(folder / "replay.txt");
    UINT frames = 0, judge = 1;
    std::vector<UINT> order;
    std::string mode;
    std::vector<ReplayUnit> units;
    std::map<UINT, std::array<int, 2>> mouse;
    for (std::string line; std::getline(list, line);) {
        std::istringstream fields(line);
        std::string word;
        fields >> word;
        if (word == "frames") {
            fields >> frames;
        } else if (word == "judge") {
            fields >> judge;
        } else if (word == "mode") {
            fields >> mode;
        } else if (word == "order") {
            for (UINT value = 0; fields >> value;) order.push_back(value);
        } else if (word == "mouse") {
            UINT index = 0;
            int x = 0, y = 0;
            fields >> index >> x >> y;
            mouse[index] = {x, y};
        } else if (word == "unit") {
            ReplayUnit unit;
            fields >> unit.layer >> unit.eye >> unit.full_width >> unit.full_height >> unit.crop_width >>
                unit.crop_height >> unit.origin_x >> unit.origin_y >> unit.srgb >> unit.tangents[0] >>
                unit.tangents[1] >> unit.tangents[2] >> unit.tangents[3] >> unit.fill[0] >> unit.fill[1] >>
                unit.fill[2] >> unit.file >> unit.backdrop;
            units.push_back(std::move(unit));
        } else if (word == "win") {
            UINT unit = 0, position = 0;
            std::array<UINT, 4> window{};
            fields >> unit >> position >> window[0] >> window[1] >> window[2] >> window[3];
            if (unit < units.size()) units[unit].windows[position] = window;
        }
    }
    require(frames >= 3 && !order.empty() && !units.empty(), "cursor replay full: replay.txt");
    const bool two_layers = mode == "two-layers";
    for (ReplayUnit& unit : units) {
        std::ifstream pixels(folder / unit.file, std::ios::binary);
        unit.pixels.resize(static_cast<std::size_t>(unit.crop_width) * unit.crop_height * kBytesPerPixel * frames);
        pixels.read(reinterpret_cast<char*>(unit.pixels.data()), static_cast<std::streamsize>(unit.pixels.size()));
        require(static_cast<bool>(pixels), "cursor replay full: the pixel file is short: " + unit.file);
    }
    for (const char key : keys) {
        const bool follow = key == '1';
        std::vector<ReplayPipeline> pipelines(units.size());
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
        std::array<std::shared_ptr<xrfg::D3D12FoveatedLink>, 2> links{};
#else
        require(!two_layers, "cursor replay full: the two-layer mode is not in this tree");
#endif
        for (std::size_t index = 0; index < units.size(); ++index) {
            const ReplayUnit& unit = units[index];
            ReplayPipeline& pipeline = pipelines[index];
            D3D12_RESOURCE_DESC description = stereo_texture_description(unit.full_width, unit.full_height);
            description.DepthOrArraySize = 1;
            description.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
            const auto texture = [&]() {
                ComPtr<ID3D12Resource> created;
                require_hresult(fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE,
                    &description, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                    IID_PPV_ARGS(created.GetAddressOf())), "cursor replay full: texture");
                return created;
            };
            std::vector<std::uint8_t> neutral(static_cast<std::size_t>(unit.full_width) * unit.full_height *
                kBytesPerPixel);
            for (std::size_t at = 0; at < neutral.size(); at += kBytesPerPixel) {
                neutral[at] = static_cast<std::uint8_t>(unit.fill[0]);
                neutral[at + 1] = static_cast<std::uint8_t>(unit.fill[1]);
                neutral[at + 2] = static_cast<std::uint8_t>(unit.fill[2]);
                neutral[at + 3] = 255U;
            }
            for (auto& source : pipeline.sources) {
                source = texture();
                replay_copy_in(fixture, source.Get(), neutral.data(), unit.full_width, unit.full_height, 0, 0);
            }
            if (!unit.backdrop.empty() && unit.backdrop != "-") {
                std::ifstream whole(folder / unit.backdrop, std::ios::binary);
                for (auto& backdrop : pipeline.backdrops) {
                    whole.read(reinterpret_cast<char*>(neutral.data()), static_cast<std::streamsize>(neutral.size()));
                    require(static_cast<bool>(whole), "cursor replay full: the backdrop file is short: " + unit.backdrop);
                    backdrop = texture();
                    replay_copy_in(fixture, backdrop.Get(), neutral.data(), unit.full_width, unit.full_height, 0, 0);
                }
            }
            for (auto& current : pipeline.currents) current = texture();
            for (auto& synthetic : pipeline.synthetics) synthetic = texture();
            std::array<ID3D12Resource*, 3> source_pointers{
                pipeline.sources[0].Get(), pipeline.sources[1].Get(), pipeline.sources[2].Get()};
            std::array<ID3D12Resource*, 2> current_pointers{pipeline.currents[0].Get(), pipeline.currents[1].Get()};
            std::array<ID3D12Resource*, 2> synthetic_pointers{
                pipeline.synthetics[0].Get(), pipeline.synthetics[1].Get()};
            pipeline.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
            require_hresult(pipeline.history->initialize(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET), "cursor replay full: history");
            xrfg::D3D12NvidiaOpticalFlowOptions options{};
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
            options.foveated_layers = two_layers;
#endif
            pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
            require_hresult(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(), pipeline.history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                unit.srgb != 0 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                xrfg::D3D12OpticalFlowBackend::nvidia, options, true), "cursor replay full: synthesizer");
            xrfg::D3D12SmoothCursorOptions cursor{};
            cursor.enabled = true;
            cursor.templates = dcs.templates;
            cursor.follow_mouse = follow;
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
            cursor.small_sprite = two_layers && unit.layer == "periphery";
#endif
            pipeline.captures = std::filesystem::temp_directory_path() /
                ("xrfg-replay-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(index) +
                    (follow ? "-on" : "-off"));
            std::filesystem::create_directories(pipeline.captures);
            cursor.capture_directory = pipeline.captures;
            cursor.capture_limit = 100000;
            cursor.capture_interval_ms = 0;
            require(pipeline.synthesizer->set_smooth_cursor(cursor) == S_OK, "cursor replay full: set_smooth_cursor");
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
            if (two_layers && unit.eye >= 0 && unit.eye < 2 && links[static_cast<std::size_t>(unit.eye)] == nullptr)
                links[static_cast<std::size_t>(unit.eye)] = std::make_shared<xrfg::D3D12FoveatedLink>();
#endif
        }
        for (UINT position = 0; position < order.size(); ++position) {
            const UINT frame = order[position];
            const std::array<int, 2> pointer = mouse[frame];
            for (std::size_t index = 0; index < units.size(); ++index) {
                const ReplayUnit& unit = units[index];
                ReplayPipeline& pipeline = pipelines[index];
                const std::size_t frame_bytes =
                    static_cast<std::size_t>(unit.crop_width) * unit.crop_height * kBytesPerPixel;
                if (pipeline.backdrops[0] != nullptr) {
                    // The whole view under the crop: two real consecutive frames, alternately.
                    ID3D12Resource* const from = pipeline.backdrops[position % 2U].Get();
                    ID3D12Resource* const to = pipeline.sources[position % 3U].Get();
                    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* commands) {
                        const std::array<D3D12_RESOURCE_BARRIER, 2> in{
                            transition_barrier(from, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                            transition_barrier(to, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST)};
                        commands->ResourceBarrier(2, in.data());
                        commands->CopyResource(to, from);
                        const std::array<D3D12_RESOURCE_BARRIER, 2> out{
                            transition_barrier(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                            transition_barrier(to, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET)};
                        commands->ResourceBarrier(2, out.data());
                    });
                }
                replay_copy_in(fixture, pipeline.sources[position % 3U].Get(),
                    unit.pixels.data() + frame_bytes * frame, unit.crop_width, unit.crop_height, unit.origin_x,
                    unit.origin_y);
                xrfg::D3D12ReprojectionView view{};
                view.pose.orientation.w = 1.0F;
                view.pose.position.x = unit.eye == 0 ? -0.03275F : 0.03275F;
                view.fov.angle_left = std::atan(unit.tangents[0]);
                view.fov.angle_right = std::atan(unit.tangents[1]);
                view.fov.angle_up = std::atan(unit.tangents[2]);
                view.fov.angle_down = std::atan(unit.tangents[3]);
                view.image_rect = xrfg::D3D12ImageRect{0, 0, unit.full_width, unit.full_height};
                const std::span<const xrfg::D3D12ReprojectionView> views(&view, 1);
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
                if (two_layers) {
                    pipeline.synthesizer->set_foveated_focus(unit.layer == "focus");
                    pipeline.synthesizer->set_foveated_link(links[static_cast<std::size_t>(unit.eye)], true,
                        1000U * (position + 1U));
                }
#endif
                pipeline.synthesizer->note_cursor_position(pointer[0], pointer[1],
                    500'000U + static_cast<std::uint64_t>(position) * 22U);
                xrfg::D3D12HistoryCaptureTicket capture{};
                xrfg::D3D12FrameSynthesisTicket ticket{};
                require_hresult(pipeline.history->capture(position % 3U, &capture), "cursor replay full: capture");
                require_hresult(pipeline.history->commit(capture), "cursor replay full: commit");
                require_hresult(position == 0
                        ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                        : pipeline.synthesizer->submit_pair(capture, views, views, 0, position % 2U, &ticket),
                    ("cursor replay full: submission at position " + std::to_string(position) + " unit " +
                        std::to_string(index)).c_str());
            }
            for (std::size_t index = 0; index < units.size(); ++index) {
                const ReplayUnit& unit = units[index];
                ReplayPipeline& pipeline = pipelines[index];
                // (wait_for_idle would retire the previous frame: the next pair needs it.)
                require_hresult(pipeline.synthesizer->wait_for_previous_submission(5000),
                    "cursor replay full: frame-start gate");
                xrfg::D3D12SmoothCursorStats stats{};
                require_hresult(pipeline.synthesizer->smooth_cursor_stats(&stats), "cursor replay full: stats");
                if (position == 0) continue;
                // The detection's own record of this pair (its capture file).
                std::string detail;
                const bool enlarged = two_layers && unit.layer == "periphery"; // (no capture of an enlarged detection)
                if (stats.pairs != pipeline.last.pairs && !enlarged) {
                    const std::filesystem::path info = pipeline.captures /
                        ("cursor-capture-" + std::to_string(GetCurrentProcessId()) + "-" +
                            std::to_string(pipeline.capture_index + 1U) + "-info.txt");
                    for (int wait = 0; wait < 400 && !std::filesystem::exists(info); ++wait) {
                        Sleep(5);
                        static_cast<void>(pipeline.synthesizer->smooth_cursor_stats(&stats));
                    }
                    if (std::filesystem::exists(info)) {
                        Sleep(3);
                        ++pipeline.capture_index;
                        std::ifstream text(info);
                        for (std::string row; std::getline(text, row);)
                            if (row.rfind("previous:", 0) == 0 || row.rfind("current:", 0) == 0 ||
                                row.rfind("mouse", 0) == 0 || row.rfind("record:", 0) == 0)
                                detail += " | " + row;
                    } else {
                        detail = " | no capture";
                    }
                }
                const char* verdict = "idle";
                if (stats.drawn != pipeline.last.drawn) verdict = "drawn";
                else if (stats.not_found != pipeline.last.not_found) verdict = "not-found";
                else if (stats.low_score != pipeline.last.low_score) verdict = "low-score";
                else if (stats.ambiguous != pipeline.last.ambiguous) verdict = "ambiguous";
                else if (stats.stereo != pipeline.last.stereo) verdict = "stereo";
                else if (stats.jump != pipeline.last.jump) verdict = "jump";
                else if (stats.busy != pipeline.last.busy) verdict = "busy";
                const bool judged = position >= judge;
                std::cout << "RP " << stretch << " key " << (follow ? 1 : 0) << " unit " << unit.layer << "_eye"
                          << unit.eye << " pos " << position << " frame " << order[position - 1U] << ">" << frame
                          << (judged ? " J " : " W ") << verdict << " own "
#ifdef XRFG_CURSOR_REPLAY_TWO_LAYERS
                          << (stats.follow_own - pipeline.last.follow_own) << " in "
                          << (stats.follow_inside - pipeline.last.follow_inside) << " cut "
                          << (stats.follow_cut - pipeline.last.follow_cut) << " out "
                          << (stats.follow_outside - pipeline.last.follow_outside) << " picked "
#else
                          << 0 << " in " << 0 << " cut " << 0 << " out " << 0 << " picked "
#endif
                          << (stats.picked - pipeline.last.picked) << detail << '\n';
                if (judged && stats.pairs != pipeline.last.pairs) {
                    ++pipeline.judged;
                    pipeline.drawn += stats.drawn - pipeline.last.drawn;
                }
                if (stats.pairs != pipeline.last.pairs) pipeline.redrawn.push_back(stats.drawn != pipeline.last.drawn);
                pipeline.take_timings();
                pipeline.last = stats;
                const auto window = unit.windows.find(position);
                if (judged && !out_folder.empty() && window != unit.windows.end()) {
                    const std::array<UINT, 4>& w = window->second;
                    const std::vector<std::uint8_t> bytes = replay_copy_out(fixture,
                        pipeline.synthetics[0].Get(), w[0], w[1], w[2], w[3]);
                    std::filesystem::create_directories(out_folder / stretch);
                    std::ofstream file(out_folder / stretch / (unit.layer + "_eye" + std::to_string(unit.eye) +
                        "_key" + (follow ? "1" : "0") + "_pos" + std::to_string(position) + ".rgba"),
                        std::ios::binary);
                    file.write(reinterpret_cast<const char*>(bytes.data()),
                        static_cast<std::streamsize>(bytes.size()));
                }
            }
        }
        for (std::size_t index = 0; index < units.size(); ++index) {
            ReplayPipeline& pipeline = pipelines[index];
            require_hresult(pipeline.synthesizer->wait_for_idle(), "cursor replay full: idle");
            xrfg::D3D12SmoothCursorStats stats{};
            require_hresult(pipeline.synthesizer->smooth_cursor_stats(&stats), "cursor replay full: stats");
            std::cout << "RS " << stretch << " key " << (follow ? 1 : 0) << " unit " << units[index].layer << "_eye"
                      << units[index].eye << " judged " << pipeline.judged << " drawn " << pipeline.drawn
                      << " | all pairs " << stats.pairs << " drawn " << stats.drawn << " not found "
                      << stats.not_found << " low score " << stats.low_score << " ambiguous " << stats.ambiguous
                      << " stereo " << stats.stereo << " jump " << stats.jump << " busy " << stats.busy
                      << " acquired " << stats.acquired << " tracked " << stats.tracked << " timed "
                      << stats.timed_pairs << " us " << stats.detection_microseconds;
            pipeline.take_timings();
            {
                // Composition time (it holds the redraw), pairs redrawn against the others; the first 24 pairs left out.
                std::vector<std::uint64_t> with, without;
                const std::size_t count = std::min(pipeline.composition.size(), pipeline.redrawn.size());
                for (std::size_t pair = 24; pair < count; ++pair)
                    (pipeline.redrawn[pair] ? with : without).push_back(pipeline.composition[pair]);
                const auto median = [](std::vector<std::uint64_t>& values) -> std::uint64_t {
                    if (values.empty()) return 0;
                    std::sort(values.begin(), values.end());
                    return values[values.size() / 2];
                };
                std::cout << " | composition median us redrawn " << median(with) << " (" << with.size() << ") other "
                          << median(without) << " (" << without.size() << ") timings " << pipeline.composition.size()
                          << " pairs " << pipeline.redrawn.size();
            }
            std::cout << '\n';
            require_hresult(pipeline.history->invalidate(), "cursor replay full: history invalidate");
            pipeline.synthesizer.reset();
            std::error_code ignored;
            std::filesystem::remove_all(pipeline.captures, ignored);
        }
    }
}

// <<< cursor replay full
void test_cursor_template_decoding() {
    // A 32-bit cursor resource as Windows stores it: hotspot, header,
    // bottom-up BGRA rows, then the AND mask.
    constexpr std::size_t kSize = xrfg::kD3D12CursorTemplateSize;
    std::vector<std::uint8_t> bits(4U + 40U + kSize * kSize * 4U + kSize * 4U, 0U);
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (std::size_t i = 0; i < 4U; ++i) {
            bits[at + i] = static_cast<std::uint8_t>(value >> (8U * i));
        }
    };
    put32(4, 40);
    put32(8, 32);
    put32(12, 64);
    bits[4 + 12] = 1;
    bits[4 + 14] = 32;
    // Texel (3, 5): opaque blue-ish; everything else transparent.
    const std::size_t row = 4U + 40U + (kSize - 1U - 5U) * kSize * 4U;
    bits[row + 3U * 4U + 0U] = 200; // B
    bits[row + 3U * 4U + 1U] = 100; // G
    bits[row + 3U * 4U + 2U] = 50;  // R
    bits[row + 3U * 4U + 3U] = 255; // A
    xrfg::D3D12CursorTemplate decoded{};
    require(xrfg::decode_cursor_resource(bits, &decoded), "cursor template: 32-bit decode");
    require(decoded.rgba[5 * kSize + 3] == (50U | (100U << 8U) | (200U << 16U) | (255U << 24U)) &&
                decoded.rgba[0] == 0U,
        "cursor template: 32-bit texels");
    bits[4 + 14] = 16;
    require(!xrfg::decode_cursor_resource(bits, &decoded), "cursor template: 16-bit refused");
    const xrfg::D3D12CursorTemplate arrow = xrfg::built_in_arrow_template();
    std::size_t opaque = 0;
    for (const std::uint32_t rgba : arrow.rgba) {
        opaque += (rgba >> 24U) == 255U ? 1U : 0U;
    }
    require(opaque > 100U && opaque < 400U, "cursor template: built-in arrow");
    // With a directory that holds no Visualizer.dll (and none loaded in this
    // process) the built-in arrow stands in.
    const xrfg::CursorTemplateSet fallback =
        xrfg::load_dcs_cursor_templates(std::filesystem::temp_directory_path());
    require(fallback.source == xrfg::CursorTemplateSource::built_in && fallback.templates.size() == 1,
        "cursor template: fallback");
    // XRFG_TEST_DCS_BIN: a DCS bin directory, read for the game's cursors.
    std::array<wchar_t, 512> dcs_bin{};
    const DWORD length = GetEnvironmentVariableW(L"XRFG_TEST_DCS_BIN", dcs_bin.data(),
        static_cast<DWORD>(dcs_bin.size()));
    if (length > 0 && length < dcs_bin.size()) {
        const xrfg::CursorTemplateSet dcs =
            xrfg::load_dcs_cursor_templates(std::filesystem::path(dcs_bin.data()));
        require(dcs.source == xrfg::CursorTemplateSource::dcs_file && !dcs.templates.empty(),
            "cursor template: DCS's Visualizer.dll");
        std::cout << "cursor templates from DCS: " << dcs.templates.size() << " (ids";
        for (const auto& item : dcs.templates) {
            std::cout << ' ' << item.source_id;
        }
        std::cout << ")\n";
    }
    std::cout << "cursor template decoding and fallback passed\n";
}

// DCS VR Control (0012): one eye per swapchain, as DCS's Quad Views stereo
// images are. DCS Control (0235): two eyes to an image go the same way now,
// without a list between the flows. Every 2X and 3X pair
// must still yield a complete, ordered GPU timing.
void test_single_eye_nvidia_timing(D3D12WarpFixture& fixture) {
    constexpr UINT kSide = 512;
    D3D12_RESOURCE_DESC description = stereo_texture_description(kSide, kSide);
    description.DepthOrArraySize = 1;
    const D3D12_HEAP_PROPERTIES properties = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    const auto texture = [&]() {
        ComPtr<ID3D12Resource> created;
        require_hresult(fixture.device()->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(created.GetAddressOf())), "single eye: texture");
        return created;
    };
    std::array<ComPtr<ID3D12Resource>, 3> sources{texture(), texture(), texture()};
    std::array<ComPtr<ID3D12Resource>, 2> currents{texture(), texture()};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{texture(), texture()};
    std::array<ID3D12Resource*, 3> source_pointers{sources[0].Get(), sources[1].Get(), sources[2].Get()};
    std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
    std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET)), "single eye: history");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(fixture.device(), fixture.queue(), history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                xrfg::D3D12OpticalFlowBackend::nvidia, {}, true)), "single eye: synthesizer");
    const ReprojectionViews stereo = make_reprojection_views();
    const std::span<const xrfg::D3D12ReprojectionView> one_view(stereo.data(), 1);
    std::size_t timings = 0;
    for (int frame = 0; frame <= 24; ++frame) {
        xrfg::D3D12HistoryCaptureTicket capture{};
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require(operation_succeeded(history->capture(static_cast<UINT>(frame) % 3U, &capture)) &&
                    operation_succeeded(history->commit(capture)), "single eye: capture");
        const bool triple = frame > 12;
        const HRESULT submitted = frame == 0
            ? synthesizer.submit_prime(capture, one_view, 0, &ticket)
            : synthesizer.submit_pair(capture, one_view, one_view, 0, 1, &ticket, std::nullopt, {}, false,
                  triple ? 1.0F / 3.0F : 0.5F,
                  triple ? std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
                         : std::nullopt);
        require(operation_succeeded(submitted), "single eye: submission");
        require_frame_start_gate(synthesizer, "single eye: frame-start gate");
        xrfg::D3D12NvidiaGpuTiming timing{};
        while (synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK) {
            if (timing.previous_serial == 0) continue;
            require(timing.eye_count == 1 && timing.optical_flow_microseconds != 0 &&
                        timing.total_microseconds >= timing.pack_microseconds +
                            timing.optical_flow_microseconds + timing.composition_microseconds - 3U,
                "single eye: incomplete or disordered GPU timing");
            ++timings;
        }
    }
    require(operation_succeeded(synthesizer.wait_for_idle()), "single eye: idle");
    xrfg::D3D12NvidiaGpuTiming timing{};
    while (synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK) {
        if (timing.previous_serial != 0) ++timings;
    }
    require(timings >= 18U, "single eye: the NVIDIA pairs produced no GPU timing (" + std::to_string(timings) + ")");
    std::cout << "single-eye NVIDIA timing: " << timings << " timed pairs, 2X and 3X" << std::endl;
}

// DCS VR Control (0011): XRFG_TEST_TRIPLE_BENCH=1 on NVIDIA hardware: 3X's
// composition GPU time per pair, both synthetics in one pass against one
// pass per synthetic (XRFG_TRIPLE_TWO_PASSES), alternately on the same clocks.
void bench_triple_composition(D3D12WarpFixture& fixture, UINT width, UINT height) {
    constexpr UINT kFrames = 3;
    constexpr int kPairs = 240;
    struct Pipeline {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint64_t> composition;
        std::vector<std::uint64_t> total;
    };
    std::array<Pipeline, 2> pipelines{};
    StereoPattern background;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        background[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const RgbaBytes texel = cursor_background_texel((x + 7U * y / 5U) % kCursorWidth, y % kCursorHeight, eye);
                std::copy(texel.begin(), texel.end(), background[eye].begin() +
                    static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * width + x) * kBytesPerPixel));
            }
        }
    }
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            StereoPattern image = background;
            // A scene that moves a little every frame, so the flow is not zero.
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                std::rotate(image[eye].begin(), image[eye].begin() + frame * 12U * kBytesPerPixel, image[eye].end());
            }
            upload_pattern(fixture, pipeline.sources[frame].Get(), image);
        }
        for (auto& c : pipeline.currents) c = create_source_texture(fixture, width, height);
        for (auto& t : pipeline.synthetics) t = create_source_texture(fixture, width, height);
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = pipeline.sources[i].Get();
        std::array<ID3D12Resource*, 2> current_pointers{pipeline.currents[0].Get(), pipeline.currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{pipeline.synthetics[0].Get(), pipeline.synthetics[1].Get()};
        pipeline.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(pipeline.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "triple bench: history");
        if (index == 1) SetEnvironmentVariableW(L"XRFG_TRIPLE_TWO_PASSES", L"1");
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, {}, true)), "triple bench: synthesizer");
        if (index == 1) SetEnvironmentVariableW(L"XRFG_TRIPLE_TWO_PASSES", nullptr);
    }
    const ReprojectionViews views = make_reprojection_views();
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (Pipeline& pipeline : pipelines) {
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "triple bench: capture");
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                : pipeline.synthesizer->submit_pair(capture, views, views, 0, 1, &ticket, std::nullopt, {}, false,
                      1.0F / 3.0F, xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F});
            require(operation_succeeded(submitted), "triple bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "triple bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) continue;
                pipeline.composition.push_back(timing.composition_microseconds);
                pipeline.total.push_back(timing.total_microseconds);
            }
        }
    }
    require(operation_succeeded(pipelines[0].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[1].synthesizer->wait_for_idle()), "triple bench: idle");
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    std::cout << "triple bench " << width << "x" << height << " x2 eyes: composition median one pass "
              << median(pipelines[0].composition) << " us, two passes " << median(pipelines[1].composition)
              << " us (" << pipelines[0].composition.size() << " pairs); whole pair median one pass "
              << median(pipelines[0].total) << " us, two passes " << median(pipelines[1].total) << " us" << std::endl;
}

// DCS Control (0059): XRFG_TEST_WARM_ONE_BENCH=1 on NVIDIA hardware: what
// adaptive cadence's 1X costs the GPU to keep synthesis warm. Every 1X frame
// is captured into the history (what the first pair after an exit pairs
// with) and primed - the copy into the private current image the presenter
// shows, which re-primes the synthesizer with that frame - while the optical
// flow and the synthesis do not run. Timed on the queue per frame, capture
// and prime apart, against a 2X frame's capture and pair; both eyes in one
// image.
void bench_warm_one(D3D12WarpFixture& fixture, UINT width, UINT height) {
    constexpr UINT kFrames = 3;
    constexpr int kTimed = 200;
    std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
    std::array<ComPtr<ID3D12Resource>, 2> currents{};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
    for (UINT frame = 0; frame < kFrames; ++frame) {
        sources[frame] = create_source_texture(fixture, width, height);
        StereoPattern image;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            image[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (std::size_t index = 0; index < image[eye].size(); ++index) {
                // A texture that moves a little every frame.
                image[eye][index] = static_cast<std::uint8_t>(
                    (index / kBytesPerPixel + frame * 9U + eye * 31U) * 2654435761U >> 24);
            }
        }
        upload_pattern(fixture, sources[frame].Get(), image);
    }
    for (auto& current : currents) current = create_source_texture(fixture, width, height);
    for (auto& synthetic : synthetics) synthetic = create_source_texture(fixture, width, height);
    std::array<ID3D12Resource*, kFrames> source_pointers{};
    for (UINT index = 0; index < kFrames; ++index) source_pointers[index] = sources[index].Get();
    std::array<ID3D12Resource*, 2> current_pointers{currents[0].Get(), currents[1].Get()};
    std::array<ID3D12Resource*, 2> synthetic_pointers{synthetics[0].Get(), synthetics[1].Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(fixture.device(), fixture.queue(),
                std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                D3D12_RESOURCE_STATE_RENDER_TARGET)), "warm 1X bench: history");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(fixture.device(), fixture.queue(), history,
                std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                xrfg::D3D12OpticalFlowBackend::nvidia, {}, true)), "warm 1X bench: synthesizer");
    // Three timestamps per frame - before the capture, between it and the
    // prime or pair, after - each in a list of its own on the same queue,
    // which waits on a gate until the whole frame is queued.
    ID3D12Device* device = fixture.device();
    ID3D12CommandQueue* queue = fixture.queue();
    D3D12_QUERY_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    heap_description.Count = 3;
    ComPtr<ID3D12QueryHeap> heap;
    require_hresult(device->CreateQueryHeap(&heap_description, IID_PPV_ARGS(heap.GetAddressOf())),
        "warm 1X bench: query heap");
    D3D12_HEAP_PROPERTIES readback_heap = heap_properties(D3D12_HEAP_TYPE_READBACK);
    D3D12_RESOURCE_DESC readback_description{};
    readback_description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readback_description.Width = 3 * sizeof(std::uint64_t);
    readback_description.Height = 1;
    readback_description.DepthOrArraySize = 1;
    readback_description.MipLevels = 1;
    readback_description.SampleDesc.Count = 1;
    readback_description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    require_hresult(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE,
                        &readback_description, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                        IID_PPV_ARGS(readback.GetAddressOf())), "warm 1X bench: readback");
    std::array<ComPtr<ID3D12CommandAllocator>, 3> allocators{};
    std::array<ComPtr<ID3D12GraphicsCommandList>, 3> lists{};
    for (UINT index = 0; index < 3; ++index) {
        require_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                            IID_PPV_ARGS(allocators[index].GetAddressOf())), "warm 1X bench: allocator");
        require_hresult(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                            allocators[index].Get(), nullptr, IID_PPV_ARGS(lists[index].GetAddressOf())),
            "warm 1X bench: list");
        require_hresult(lists[index]->Close(), "warm 1X bench: close");
    }
    ComPtr<ID3D12Fence> gate;
    ComPtr<ID3D12Fence> done;
    require_hresult(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gate.GetAddressOf())),
        "warm 1X bench: gate");
    require_hresult(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(done.GetAddressOf())),
        "warm 1X bench: done");
    std::uint64_t fence_value = 0;
    std::uint64_t frequency = 0;
    require_hresult(queue->GetTimestampFrequency(&frequency), "warm 1X bench: frequency");
    const auto stamp = [&](UINT index, bool resolve) {
        require_hresult(allocators[index]->Reset(), "warm 1X bench: reset");
        require_hresult(lists[index]->Reset(allocators[index].Get(), nullptr), "warm 1X bench: reset list");
        lists[index]->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index);
        if (resolve) {
            lists[index]->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 3,
                readback.Get(), 0);
        }
        require_hresult(lists[index]->Close(), "warm 1X bench: close");
        ID3D12CommandList* executed[] = {lists[index].Get()};
        queue->ExecuteCommandLists(1, executed);
    };
    const ReprojectionViews views = make_reprojection_views();
    std::vector<double> one_capture, one_prime, two_capture, two_pair;
    for (int frame = 0; frame < 2 * kTimed + 1; ++frame) {
        // The first kTimed frames at 1X: each primes (the continuity is
        // cleared first, as the layer's 1X frames are); then one prime and
        // kTimed pairs at 2X.
        const bool one = frame < kTimed;
        const bool pair = frame > kTimed;
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        ++fence_value;
        require_hresult(queue->Wait(gate.Get(), fence_value), "warm 1X bench: gate wait");
        stamp(0, false);
        xrfg::D3D12HistoryCaptureTicket capture{};
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require(operation_succeeded(history->capture(slot, &capture)) &&
                    operation_succeeded(history->commit(capture)), "warm 1X bench: capture");
        stamp(1, false);
        if (!pair) {
            static_cast<void>(synthesizer.retire_previous());
        }
        const HRESULT submitted = pair
            ? synthesizer.submit_pair(capture, views, views, 0, static_cast<UINT>(frame) % 2U,
                  &ticket, std::nullopt, {}, false, 0.5F, std::nullopt)
            : synthesizer.submit_prime(capture, views, static_cast<UINT>(frame) % 2U, &ticket);
        require(operation_succeeded(submitted), "warm 1X bench: submission");
        stamp(2, true);
        require_hresult(queue->Signal(done.Get(), fence_value), "warm 1X bench: signal");
        require_hresult(gate->Signal(fence_value), "warm 1X bench: open the gate");
        fixture.wait_for_fence(done.Get(), fence_value);
        require_frame_start_gate(synthesizer, "warm 1X bench: frame-start gate");
        std::uint64_t* mapped = nullptr;
        const D3D12_RANGE read{0, 3 * sizeof(std::uint64_t)};
        require_hresult(readback->Map(0, &read, reinterpret_cast<void**>(&mapped)), "warm 1X bench: map");
        const auto us = [&](std::uint64_t from, std::uint64_t to) {
            return static_cast<double>(to - from) * 1e6 / static_cast<double>(frequency);
        };
        const double capture_us = us(mapped[0], mapped[1]);
        const double submission_us = us(mapped[1], mapped[2]);
        const D3D12_RANGE written{0, 0};
        readback->Unmap(0, &written);
        // The first frames of each warm up.
        if (one && frame >= 8) {
            one_capture.push_back(capture_us);
            one_prime.push_back(submission_us);
        } else if (pair && frame >= kTimed + 9) {
            two_capture.push_back(capture_us);
            two_pair.push_back(submission_us);
        }
        xrfg::D3D12NvidiaGpuTiming timing{};
        while (synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK) {
        }
    }
    require(operation_succeeded(synthesizer.wait_for_idle()), "warm 1X bench: idle");
    const auto median = [](std::vector<double> values) {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    std::cout << "warm 1X bench " << width << "x" << height << " x2 eyes, median per frame: 1X capture "
              << median(one_capture) << " us + prime " << median(one_prime) << " us; 2X capture "
              << median(two_capture) << " us + pair " << median(two_pair) << " us ("
              << one_prime.size() << "/" << two_pair.size() << " frames)" << std::endl;
}

// XRFG_TEST_CURSOR_BENCH=1 on NVIDIA hardware: the detection's and the
// composition's GPU time at a headset's resolution, the cursor moving every
// frame (one acquisition, then tracking), against the feature off.
void bench_smooth_cursor(D3D12WarpFixture& fixture, UINT width, UINT height) {
    // Two identical pipelines, one with the feature and one without, driven
    // alternately so both see the same clocks. Three frames cycle with the
    // cursor 30 px apart in each (and the mouse moving with it), so after
    // the first pair every detection tracks.
    const xrfg::D3D12CursorTemplate arrow = xrfg::built_in_arrow_template();
    const Sprite sprite = make_sprite(arrow);
    constexpr UINT kFrames = 3;
    constexpr int kPairs = 240;
    const std::array<CursorPosition, kFrames> positions{
        CursorPosition{static_cast<int>(width / 2), static_cast<int>(height / 2)},
        CursorPosition{static_cast<int>(width / 2) + 30, static_cast<int>(height / 2)},
        CursorPosition{static_cast<int>(width / 2) + 15, static_cast<int>(height / 2) + 26}};
    struct Pipeline {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint64_t> composition;
        std::vector<std::uint64_t> total;
        std::vector<std::uint64_t> detection;
        std::uint64_t first_detection{};
    };
    std::array<Pipeline, 2> pipelines{};
    StereoPattern background;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        background[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const RgbaBytes texel = cursor_background_texel(x % kCursorWidth, y % kCursorHeight, eye);
                std::copy(texel.begin(), texel.end(), background[eye].begin() +
                    static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * width + x) * kBytesPerPixel));
            }
        }
    }
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            StereoPattern image = background;
            draw_cursor_into(&image, width, height, positions[frame], sprite);
            upload_pattern(fixture, pipeline.sources[frame].Get(), image);
        }
        for (auto& c : pipeline.currents) c = create_source_texture(fixture, width, height);
        for (auto& s : pipeline.synthetics) s = create_source_texture(fixture, width, height);
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = pipeline.sources[i].Get();
        std::array<ID3D12Resource*, 2> current_pointers{pipeline.currents[0].Get(), pipeline.currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{pipeline.synthetics[0].Get(), pipeline.synthetics[1].Get()};
        pipeline.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(pipeline.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "bench: history");
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, {}, true)), "bench: synthesizer");
        if (index == 1) {
            xrfg::D3D12SmoothCursorOptions options{};
            options.enabled = true;
            options.follow_mouse = GetEnvironmentVariableA("XRFG_TEST_CURSOR_FOLLOW", nullptr, 0) != 0; // (0082)
            // The full cockpit set's worth of templates: the built-in arrow
            // and fifteen shifted copies, so the cost is the real one.
            for (UINT i = 0; i < xrfg::kD3D12MaxCursorTemplates; ++i) {
                xrfg::D3D12CursorTemplate copy{};
                for (UINT t = 0; t < copy.rgba.size(); ++t) {
                    const UINT x = t % 32U;
                    const UINT y = t / 32U;
                    copy.rgba[t] = x >= i % 4U && y >= i / 4U
                        ? arrow.rgba[(y - i / 4U) * 32U + (x - i % 4U)] : 0U;
                }
                options.templates.push_back(copy);
            }
            require(pipeline.synthesizer->set_smooth_cursor(options) == S_OK, "bench: set_smooth_cursor");
        }
    }
    const ReprojectionViews views = make_reprojection_views();
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (Pipeline& pipeline : pipelines) {
            pipeline.synthesizer->note_cursor_position(positions[slot][0], positions[slot][1],
                200'000U + static_cast<std::uint64_t>(frame) * 11U);
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "bench: capture");
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                : pipeline.synthesizer->submit_pair(capture, views, views, 0,
                      static_cast<std::uint32_t>(frame % 2), &ticket, std::nullopt, {}, false, 0.5F);
            require(operation_succeeded(submitted), "bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) {
                    continue;
                }
                pipeline.composition.push_back(timing.composition_microseconds);
                pipeline.total.push_back(timing.total_microseconds);
                if (timing.cursor_microseconds != 0) {
                    if (pipeline.first_detection == 0) {
                        pipeline.first_detection = timing.cursor_microseconds;
                    } else {
                        pipeline.detection.push_back(timing.cursor_microseconds);
                    }
                }
            }
        }
    }
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    xrfg::D3D12SmoothCursorStats stats{};
    require(operation_succeeded(pipelines[1].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[0].synthesizer->wait_for_idle()), "bench: idle");
    static_cast<void>(pipelines[1].synthesizer->smooth_cursor_stats(&stats));
    std::cout << "cursor bench " << width << "x" << height << " x2: composition median off "
              << median(pipelines[0].composition) << " us, on " << median(pipelines[1].composition)
              << " us (" << pipelines[1].composition.size() << " pairs); whole pair median off "
              << median(pipelines[0].total) << " us, on " << median(pipelines[1].total)
              << " us; detection: acquisition "
              << pipelines[1].first_detection << " us, tracking median " << median(pipelines[1].detection)
              << " us (" << pipelines[1].detection.size() << "); gate pairs " << stats.pairs << " drawn "
              << stats.drawn << " acquired " << stats.acquired << " tracked " << stats.tracked
              << " not_found " << stats.not_found << " margin " << stats.ambiguous << " jump "
              << stats.jump << " busy " << stats.busy << '\n';
}

// DCS Control (0038): `[ofxr] parallel_eye_synthesis`. Two application
// swapchains, one per eye, each with its own history and synthesizer - DCS's
// shape - submitted the way the layer submits a frame (both captures, then
// eye 0's pair, then eye 1's). Mode 0, shared: both synthesizers on one
// synthesis queue, as before. 1, parallel: a queue each (the key's values;
// DCS Control (0057): 0038's 2, chained, is gone). A pair is "written" when
// the later eye's synthetic
// is (its gpu_end_qpc, before the current copy), measured from the earlier
// eye's pack.
struct EyeSwapchain {
    std::array<ComPtr<ID3D12Resource>, 3> sources{};
    std::array<ComPtr<ID3D12Resource>, 2> currents{};
    std::array<ComPtr<ID3D12Resource>, 2> synthetics{};
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
    std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
    ComPtr<ID3D12Fence> completion;
};

struct EyeSwapchainRun {
    // Per pair: both eyes' synthetics, then (3X) their second synthetics,
    // then both current copies.
    std::vector<std::vector<std::uint8_t>> outputs;
    std::vector<double> written_us; // per pair, both eyes
    std::vector<double> eye0_written_us;
};

[[nodiscard]] ComPtr<ID3D12CommandQueue> synthesis_queue(D3D12WarpFixture& fixture) {
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    description.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; // as the layer's
    ComPtr<ID3D12CommandQueue> queue;
    require_hresult(fixture.device()->CreateCommandQueue(&description,
        IID_PPV_ARGS(queue.GetAddressOf())), "parallel eyes: synthesis queue");
    return queue;
}

EyeSwapchainRun run_eye_swapchains(D3D12WarpFixture& fixture, UINT width, UINT height, int pairs,
    int mode, bool triple, bool read_outputs, bool paced,
    const xrfg::D3D12NvidiaOpticalFlowOptions& options = {}) {
    constexpr UINT kFrames = 3;
    std::array<EyeSwapchain, kEyeCount> eyes{};
    // Three frames of a textured scene moving 12 px a frame, different per eye.
    StereoPattern background;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        background[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const RgbaBytes texel =
                    cursor_background_texel((x + 7U * y / 5U) % kCursorWidth, y % kCursorHeight, eye);
                std::copy(texel.begin(), texel.end(), background[eye].begin() +
                    static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * width + x) * kBytesPerPixel));
            }
        }
    }
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (auto& source : eyes[eye].sources) source = create_single_slice_texture(fixture, width, height);
    }
    for (UINT frame = 0; frame < kFrames; ++frame) {
        StereoPattern image = background;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            std::rotate(image[eye].begin(), image[eye].begin() + frame * 12U * kBytesPerPixel, image[eye].end());
        }
        // Uploaded as a two-slice texture, each slice copied into its eye's own.
        const ComPtr<ID3D12Resource> staging = create_source_texture(fixture, width, height);
        upload_pattern(fixture, staging.Get(), image);
        fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
            const D3D12_RESOURCE_BARRIER to_source = transition_barrier(
                staging.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->ResourceBarrier(1, &to_source);
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                ID3D12Resource* const target = eyes[eye].sources[frame].Get();
                const D3D12_RESOURCE_BARRIER to_dest = transition_barrier(
                    target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
                list->ResourceBarrier(1, &to_dest);
                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = staging.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = eye;
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = target;
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = 0;
                list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                const D3D12_RESOURCE_BARRIER back = transition_barrier(
                    target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
                list->ResourceBarrier(1, &back);
            }
            const D3D12_RESOURCE_BARRIER restore = transition_barrier(
                staging.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->ResourceBarrier(1, &restore);
        });
    }
    // The layer's queues: one shared, or one per swapchain.
    const ComPtr<ID3D12CommandQueue> shared = synthesis_queue(fixture);
    std::array<ComPtr<ID3D12CommandQueue>, kEyeCount> queues{};
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        EyeSwapchain& swapchain = eyes[eye];
        queues[eye] = mode != 0 ? synthesis_queue(fixture) : shared;
        // Private swapchains rest in COMMON on a synthesis queue of their own.
        for (auto& c : swapchain.currents) c = create_single_slice_texture(fixture, width, height);
        for (auto& s : swapchain.synthetics) s = create_single_slice_texture(fixture, width, height);
        fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
            for (auto* set : {&swapchain.currents, &swapchain.synthetics}) {
                for (auto& texture : *set) {
                    const D3D12_RESOURCE_BARRIER to_common = transition_barrier(
                        texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
                    list->ResourceBarrier(1, &to_common);
                }
            }
        });
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = swapchain.sources[i].Get();
        std::array<ID3D12Resource*, 2> current_pointers{swapchain.currents[0].Get(), swapchain.currents[1].Get()};
        std::array<ID3D12Resource*, 2> synthetic_pointers{
            swapchain.synthetics[0].Get(), swapchain.synthetics[1].Get()};
        swapchain.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(swapchain.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "parallel eyes: history");
        swapchain.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(swapchain.synthesizer->initialize(fixture.device(), queues[eye].Get(),
                    swapchain.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_COMMON,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "parallel eyes: synthesizer");
        require_hresult(swapchain.synthesizer->completion_fence(swapchain.completion.GetAddressOf()),
            "parallel eyes: completion fence");
    }
    const ReprojectionViews stereo = make_reprojection_views();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    EyeSwapchainRun run;
    for (int frame = 0; frame <= pairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        std::array<xrfg::D3D12HistoryCaptureTicket, kEyeCount> captures{};
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            HRESULT captured = E_FAIL;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            do {
                captured = eyes[eye].history->capture(slot, &captures[eye]);
                if (captured == HRESULT_FROM_WIN32(ERROR_BUSY)) Sleep(0);
            } while (captured == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                     std::chrono::steady_clock::now() < deadline);
            require(operation_succeeded(captured) &&
                        operation_succeeded(eyes[eye].history->commit(captures[eye])), "parallel eyes: capture");
        }
        std::array<xrfg::D3D12FrameSynthesisTicket, kEyeCount> tickets{};
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            const std::span<const xrfg::D3D12ReprojectionView> view(stereo.data() + eye, 1);
            HRESULT submitted = E_FAIL;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            do {
                submitted = frame == 0
                    ? eyes[eye].synthesizer->submit_prime(captures[eye], view, 0, &tickets[eye])
                    : eyes[eye].synthesizer->submit_pair(captures[eye], view, view, 0, 0, &tickets[eye],
                          std::nullopt, {}, false, triple ? 1.0F / 3.0F : 0.5F,
                          triple ? std::optional<xrfg::D3D12ExtraSynthetic>(
                                       xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
                                 : std::nullopt);
                if (submitted == HRESULT_FROM_WIN32(ERROR_BUSY)) Sleep(0);
            } while (submitted == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                     std::chrono::steady_clock::now() < deadline);
            require(operation_succeeded(submitted), "parallel eyes: submission at frame " +
                std::to_string(frame) + " HRESULT " + std::to_string(static_cast<std::int32_t>(submitted)));
        }
        if (!paced && !read_outputs) {
            continue; // back to back: the queues under load
        }
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            ID3D12Fence* const fence = eyes[eye].completion.Get();
            if (fence->GetCompletedValue() < tickets[eye].fence_value) {
                require_hresult(fence->SetEventOnCompletion(tickets[eye].fence_value, event),
                    "parallel eyes: completion event");
                require(WaitForSingleObject(event, 5000) == WAIT_OBJECT_0, "parallel eyes: pair never completed");
            }
        }
        if (frame > 0) {
            std::array<xrfg::D3D12NvidiaGpuTiming, kEyeCount> timings{};
            bool timed = true;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                xrfg::D3D12NvidiaGpuTiming timing{};
                bool found = false;
                while (eyes[eye].synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                    if (timing.current_serial == captures[eye].serial) {
                        timings[eye] = timing;
                        found = true;
                    }
                }
                timed = timed && found && timings[eye].gpu_begin_qpc != 0 && timings[eye].gpu_end_qpc != 0;
            }
            if (timed) {
                const std::uint64_t begin = std::min(timings[0].gpu_begin_qpc, timings[1].gpu_begin_qpc);
                const std::uint64_t end = std::max(timings[0].gpu_end_qpc, timings[1].gpu_end_qpc);
                const auto us = [&](std::uint64_t ticks) {
                    return static_cast<double>(ticks) * 1.0e6 / static_cast<double>(frequency.QuadPart);
                };
                run.written_us.push_back(us(end - begin));
                run.eye0_written_us.push_back(us(timings[0].gpu_end_qpc - begin));
            }
        }
        if (read_outputs && frame > 0) {
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                run.outputs.push_back(readback_single_slice(fixture, eyes[eye].synthetics[0].Get(),
                    D3D12_RESOURCE_STATE_COMMON));
            }
            for (UINT eye = 0; triple && eye < kEyeCount; ++eye) {
                run.outputs.push_back(readback_single_slice(fixture, eyes[eye].synthetics[1].Get(),
                    D3D12_RESOURCE_STATE_COMMON));
            }
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                run.outputs.push_back(readback_single_slice(fixture, eyes[eye].currents[0].Get(),
                    D3D12_RESOURCE_STATE_COMMON));
            }
        }
        if (paced) Sleep(4); // an idle GPU before each pair, as between DCS frames
    }
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        require(operation_succeeded(eyes[eye].synthesizer->wait_for_idle()), "parallel eyes: idle");
    }
    CloseHandle(event);
    fixture.require_no_debug_errors();
    return run;
}

// Every channel of every pixel of every output, shared against parallel, at
// 2X, 3X and with bidirectional flow and the moving-edge handling; then back
// to back (no CPU wait between pairs) for a while: two optical-flow jobs in
// flight at once on the engine (parallel). DCS Control (0057): without
// 0038's chained mode.
void run_parallel_eye_synthesis_equivalence() {
    D3D12WarpFixture fixture(true);
    constexpr UINT kSide = 1024;
    xrfg::D3D12NvidiaOpticalFlowOptions bidirectional{};
    bidirectional.bidirectional = true;
    bidirectional.occlusion_aware = 1; // DCS Control (0057): levels 2 and 3 are gone
    struct Case {
        bool triple;
        xrfg::D3D12NvidiaOpticalFlowOptions options;
        const char* name;
    };
    const std::array<Case, 3> cases{
        Case{false, {}, "2X"}, Case{true, {}, "3X"}, Case{false, bidirectional, "2X bidirectional"}};
    for (const Case& c : cases) {
        const EyeSwapchainRun shared = run_eye_swapchains(fixture, kSide, kSide, 6, 0, c.triple, true, false,
            c.options);
        print_output_hash(std::string("parallel eyes ") + c.name, shared.outputs); // DCS Control (0057)
        std::size_t bytes = 0;
        for (int mode : {1}) { // DCS Control (0057): 2 is gone
            const EyeSwapchainRun other = run_eye_swapchains(fixture, kSide, kSide, 6, mode, c.triple, true, false,
                c.options);
            require(!shared.outputs.empty() && shared.outputs.size() == other.outputs.size(),
                std::string("parallel eyes ") + c.name + ": outputs missing");
            for (std::size_t i = 0; i < shared.outputs.size(); ++i) {
                require(shared.outputs[i] == other.outputs[i],
                    std::string("parallel eyes ") + c.name + " mode " + std::to_string(mode) + ": output " +
                        std::to_string(i) + " differs");
                bytes += shared.outputs[i].size();
            }
        }
        // Not trivially equal: a synthetic is not its current frame.
        require(shared.outputs[0] != shared.outputs[c.triple ? 4U : 2U],
            std::string("parallel eyes ") + c.name + ": synthetic equals the current frame");
        std::cout << "parallel eye synthesis " << c.name << ": " << shared.outputs.size()
                  << " outputs, " << bytes << " bytes (parallel) identical to the shared queue"
                  << std::endl;
    }
    const auto started = std::chrono::steady_clock::now();
    for (int mode : {1}) { // DCS Control (0057): 2 is gone
        static_cast<void>(run_eye_swapchains(fixture, kSide, kSide, 400, mode, false, false, false));
        static_cast<void>(run_eye_swapchains(fixture, kSide, kSide, 200, mode, true, false, false));
    }
    std::cout << "parallel eye synthesis: 600 pairs back to back in "
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started).count()
              << " ms, no stall" << std::endl;
}

// XRFG_TEST_PARALLEL_EYES_BENCH=1 on NVIDIA hardware: GPU time from the first
// eye's pack to both synthetics written, per pair, shared against parallel,
// alternately on the same clocks, at 2X and 3X. XRFG_PARALLEL_EYES_SIZE=<n>
// for an n x n eye image (default 4800: a flow input of 2400 at
// nvidia_input_scale=50, about the 2.9 ms flow of a live Pimax flight).
void bench_parallel_eye_synthesis() {
    D3D12WarpFixture fixture(true);
    UINT side = 4800;
    char text[16]{};
    if (GetEnvironmentVariableA("XRFG_PARALLEL_EYES_SIZE", text, sizeof(text)) > 0) {
        side = static_cast<UINT>(std::strtoul(text, nullptr, 10));
    }
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.input_scale = xrfg::D3D12NvidiaInputScale::half;
    const auto percentile = [](std::vector<double> values, double p) {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[static_cast<std::size_t>(p * static_cast<double>(values.size() - 1))];
    };
    for (bool triple : {false, true}) {
        std::array<std::vector<double>, 2> total, eye0; // DCS Control (0057): without chained
        for (int round = 0; round < 4; ++round) {
            for (int mode : {0, 1}) {
                const EyeSwapchainRun run = run_eye_swapchains(fixture, side, side, 40, mode, triple, false, true,
                    options);
                // The first pairs warm up.
                if (run.written_us.size() > 4) {
                    total[mode].insert(total[mode].end(), run.written_us.begin() + 4, run.written_us.end());
                    eye0[mode].insert(eye0[mode].end(), run.eye0_written_us.begin() + 4, run.eye0_written_us.end());
                }
            }
        }
        std::cout << "parallel eyes bench " << side << "x" << side << " x2 swapchains " << (triple ? "3X" : "2X")
                  << ": written (both eyes) p10/p50/p90 us";
        const char* const names[] = {"shared", "parallel"};
        for (int mode : {0, 1}) {
            std::cout << " " << names[mode] << " " << percentile(total[mode], 0.1) << "/"
                      << percentile(total[mode], 0.5) << "/" << percentile(total[mode], 0.9);
        }
        std::cout << "; eye 0 written p50 us";
        for (int mode : {0, 1}) {
            std::cout << " " << names[mode] << " " << percentile(eye0[mode], 0.5);
        }
        std::cout << " (" << total[0].size() << " pairs each)" << std::endl;
    }
    fixture.require_no_debug_errors();
}

// Foveated layers: run_eye_swapchains for any number of projection layers.
// Each layer is two application swapchains of one size (left eye, right eye;
// one slice each, DCS's shape), each with its own history and synthesizer,
// all on ONE shared synthesis queue, submitted the way the layer submits a
// frame: every capture first, then each swapchain's pair in order (layer 0's
// eyes, then layer 1's). Paced: every pair is waited for, then the GPU idles
// 4 ms, as between DCS frames.
struct LayerShape {
    UINT width{};
    UINT height{};
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
};

struct LayerSwapchainRun {
    // Per timed pair. written: from the first swapchain's pack to the last
    // swapchain's synthetics written (QPC, as run_eye_swapchains). The others
    // are the synthesizers' own GPU intervals summed over every swapchain.
    std::vector<double> written_us;
    std::vector<double> composition_us;
    std::vector<double> pack_us;
    std::vector<double> flow_us;
    std::vector<double> gpu_total_us;
};

LayerSwapchainRun run_layer_swapchains(D3D12WarpFixture& fixture, std::span<const LayerShape> layers,
    int pairs, bool triple) {
    constexpr UINT kFrames = 3;
    std::vector<EyeSwapchain> swapchains(layers.size() * kEyeCount);
    const ComPtr<ID3D12CommandQueue> shared = synthesis_queue(fixture);
    for (std::size_t layer = 0; layer < layers.size(); ++layer) {
        const UINT width = layers[layer].width;
        const UINT height = layers[layer].height;
        // The same scene in every layer, moving the same angle a frame: 12 px
        // of a 5424 px image.
        const UINT step = std::max(1U, (width * 12U + 2712U) / 5424U);
        StereoPattern background;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            background[eye].resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const RgbaBytes texel =
                        cursor_background_texel((x + 7U * y / 5U) % kCursorWidth, y % kCursorHeight, eye);
                    std::copy(texel.begin(), texel.end(), background[eye].begin() +
                        static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y) * width + x) * kBytesPerPixel));
                }
            }
        }
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            for (auto& source : swapchains[layer * kEyeCount + eye].sources) {
                source = create_single_slice_texture(fixture, width, height);
            }
        }
        for (UINT frame = 0; frame < kFrames; ++frame) {
            StereoPattern image = background;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                std::rotate(image[eye].begin(), image[eye].begin() + frame * step * kBytesPerPixel,
                    image[eye].end());
            }
            // Uploaded as a two-slice texture, each slice copied into its eye's own.
            const ComPtr<ID3D12Resource> staging = create_source_texture(fixture, width, height);
            upload_pattern(fixture, staging.Get(), image);
            fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
                const D3D12_RESOURCE_BARRIER to_source = transition_barrier(
                    staging.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->ResourceBarrier(1, &to_source);
                for (UINT eye = 0; eye < kEyeCount; ++eye) {
                    ID3D12Resource* const target = swapchains[layer * kEyeCount + eye].sources[frame].Get();
                    const D3D12_RESOURCE_BARRIER to_dest = transition_barrier(
                        target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
                    list->ResourceBarrier(1, &to_dest);
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = staging.Get();
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    source.SubresourceIndex = eye;
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = target;
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    destination.SubresourceIndex = 0;
                    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                    const D3D12_RESOURCE_BARRIER back = transition_barrier(
                        target, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    list->ResourceBarrier(1, &back);
                }
                const D3D12_RESOURCE_BARRIER restore = transition_barrier(
                    staging.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                list->ResourceBarrier(1, &restore);
            });
        }
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            EyeSwapchain& swapchain = swapchains[layer * kEyeCount + eye];
            // Private swapchains rest in COMMON on the synthesis queue.
            for (auto& c : swapchain.currents) c = create_single_slice_texture(fixture, width, height);
            for (auto& s : swapchain.synthetics) s = create_single_slice_texture(fixture, width, height);
            fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
                for (auto* set : {&swapchain.currents, &swapchain.synthetics}) {
                    for (auto& texture : *set) {
                        const D3D12_RESOURCE_BARRIER to_common = transition_barrier(
                            texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
                        list->ResourceBarrier(1, &to_common);
                    }
                }
            });
            std::array<ID3D12Resource*, kFrames> source_pointers{};
            for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = swapchain.sources[i].Get();
            std::array<ID3D12Resource*, 2> current_pointers{
                swapchain.currents[0].Get(), swapchain.currents[1].Get()};
            std::array<ID3D12Resource*, 2> synthetic_pointers{
                swapchain.synthetics[0].Get(), swapchain.synthetics[1].Get()};
            swapchain.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
            require(operation_succeeded(swapchain.history->initialize(fixture.device(), fixture.queue(),
                        std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                        D3D12_RESOURCE_STATE_RENDER_TARGET)), "foveated bench: history");
            swapchain.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
            require(operation_succeeded(swapchain.synthesizer->initialize(fixture.device(), shared.Get(),
                        swapchain.history,
                        std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                        std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                        kFormat, D3D12_RESOURCE_STATE_COMMON,
                        xrfg::D3D12OpticalFlowBackend::nvidia, layers[layer].options, true)),
                "foveated bench: synthesizer " + std::to_string(width) + "x" + std::to_string(height));
            // Every layer after the first is a focus layer to the synthesizer
            // (read only with options.foveated_layers).
            swapchain.synthesizer->set_foveated_focus(layer != 0);
            require_hresult(swapchain.synthesizer->completion_fence(swapchain.completion.GetAddressOf()),
                "foveated bench: completion fence");
        }
    }
    const ReprojectionViews stereo = make_reprojection_views();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    LayerSwapchainRun run;
    const std::size_t count = swapchains.size();
    for (int frame = 0; frame <= pairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        std::vector<xrfg::D3D12HistoryCaptureTicket> captures(count);
        for (std::size_t index = 0; index < count; ++index) {
            HRESULT captured = E_FAIL;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            do {
                captured = swapchains[index].history->capture(slot, &captures[index]);
                if (captured == HRESULT_FROM_WIN32(ERROR_BUSY)) Sleep(0);
            } while (captured == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                     std::chrono::steady_clock::now() < deadline);
            require(operation_succeeded(captured) &&
                        operation_succeeded(swapchains[index].history->commit(captures[index])),
                "foveated bench: capture");
        }
        std::vector<xrfg::D3D12FrameSynthesisTicket> tickets(count);
        for (std::size_t index = 0; index < count; ++index) {
            const std::span<const xrfg::D3D12ReprojectionView> view(stereo.data() + index % kEyeCount, 1);
            HRESULT submitted = E_FAIL;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            do {
                submitted = frame == 0
                    ? swapchains[index].synthesizer->submit_prime(captures[index], view, 0, &tickets[index])
                    : swapchains[index].synthesizer->submit_pair(captures[index], view, view, 0, 0,
                          &tickets[index], std::nullopt, {}, false, triple ? 1.0F / 3.0F : 0.5F,
                          triple ? std::optional<xrfg::D3D12ExtraSynthetic>(
                                       xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
                                 : std::nullopt);
                if (submitted == HRESULT_FROM_WIN32(ERROR_BUSY)) Sleep(0);
            } while (submitted == HRESULT_FROM_WIN32(ERROR_BUSY) &&
                     std::chrono::steady_clock::now() < deadline);
            require(operation_succeeded(submitted), "foveated bench: submission at frame " +
                std::to_string(frame) + " swapchain " + std::to_string(index) + " HRESULT " +
                std::to_string(static_cast<std::int32_t>(submitted)));
        }
        for (std::size_t index = 0; index < count; ++index) {
            ID3D12Fence* const fence = swapchains[index].completion.Get();
            if (fence->GetCompletedValue() < tickets[index].fence_value) {
                require_hresult(fence->SetEventOnCompletion(tickets[index].fence_value, event),
                    "foveated bench: completion event");
                require(WaitForSingleObject(event, 10000) == WAIT_OBJECT_0, "foveated bench: pair never completed");
            }
        }
        if (frame > 0) {
            bool timed = true;
            std::uint64_t begin = std::numeric_limits<std::uint64_t>::max();
            std::uint64_t end = 0;
            std::uint64_t composition = 0, pack = 0, flow = 0, total = 0;
            for (std::size_t index = 0; index < count; ++index) {
                xrfg::D3D12NvidiaGpuTiming timing{};
                xrfg::D3D12NvidiaGpuTiming matched{};
                bool found = false;
                // The record trails the completion fence: give it a moment.
                for (int attempt = 0; attempt < 50 && !found; ++attempt) {
                    while (swapchains[index].synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                        if (timing.current_serial == captures[index].serial) {
                            matched = timing;
                            found = true;
                        }
                    }
                    if (!found) Sleep(1);
                }
                timed = timed && found && matched.gpu_begin_qpc != 0 && matched.gpu_end_qpc != 0;
                begin = std::min(begin, matched.gpu_begin_qpc);
                end = std::max(end, matched.gpu_end_qpc);
                composition += matched.composition_microseconds;
                pack += matched.pack_microseconds;
                flow += matched.optical_flow_microseconds;
                total += matched.total_microseconds;
            }
            if (timed && end >= begin) {
                run.written_us.push_back(static_cast<double>(end - begin) * 1.0e6 /
                    static_cast<double>(frequency.QuadPart));
                run.composition_us.push_back(static_cast<double>(composition));
                run.pack_us.push_back(static_cast<double>(pack));
                run.flow_us.push_back(static_cast<double>(flow));
                run.gpu_total_us.push_back(static_cast<double>(total));
            }
        }
        Sleep(4); // an idle GPU before each pair, as between DCS frames
    }
    for (EyeSwapchain& swapchain : swapchains) {
        require(operation_succeeded(swapchain.synthesizer->wait_for_idle()), "foveated bench: idle");
    }
    CloseHandle(event);
    fixture.require_no_debug_errors();
    return run;
}

// XRFG_TEST_FOVEATED_BENCH=1 on NVIDIA hardware: what a frame's generation
// costs as one composed image per eye against two projection layers per eye,
// on one shared synthesis queue, flow input at 50 %, at 2X and 3X, the
// configurations alternated on the same clocks:
//   composed        two 5424x5356 swapchains (today)
//   layers          two 1040x1028 (periphery) + two 2028x2004 (focus)
//   layers, P 100%  the same with the periphery's flow input at 100 %
// The two-layer configurations run with foveated_layers on (the alpha read).
// Sizes: XRFG_FOVEATED_BENCH_COMPOSED / _PERIPHERY / _FOCUS = <width>x<height>.
// XRFG_FOVEATED_BENCH_ROUNDS (default 3), XRFG_FOVEATED_BENCH_PAIRS (40 a
// round; the first 4 of each warm up).
void bench_foveated_layers() {
    D3D12WarpFixture fixture(true);
    const auto size_from = [](const char* name, UINT default_width, UINT default_height) {
        std::pair<UINT, UINT> size{default_width, default_height};
        char text[32]{};
        const DWORD length = GetEnvironmentVariableA(name, text, sizeof(text));
        if (length > 0 && length < sizeof(text)) {
            char* rest = nullptr;
            const unsigned long width = std::strtoul(text, &rest, 10);
            const unsigned long height = rest != nullptr && (*rest == 'x' || *rest == 'X')
                ? std::strtoul(rest + 1, nullptr, 10) : 0UL;
            require(width >= 64UL && height >= 64UL && width <= 16384UL && height <= 16384UL,
                std::string(name) + " must be <width>x<height>, 64..16384");
            size = {static_cast<UINT>(width), static_cast<UINT>(height)};
        }
        return size;
    };
    const auto count_from = [](const char* name, int fallback) {
        char text[16]{};
        const DWORD length = GetEnvironmentVariableA(name, text, sizeof(text));
        const int value = length > 0 && length < sizeof(text) ? std::atoi(text) : fallback;
        return value > 0 ? value : fallback;
    };
    const auto composed = size_from("XRFG_FOVEATED_BENCH_COMPOSED", 5424, 5356);
    const auto periphery = size_from("XRFG_FOVEATED_BENCH_PERIPHERY", 1040, 1028);
    const auto focus = size_from("XRFG_FOVEATED_BENCH_FOCUS", 2028, 2004);
    const int rounds = count_from("XRFG_FOVEATED_BENCH_ROUNDS", 3);
    const int pairs = std::max(count_from("XRFG_FOVEATED_BENCH_PAIRS", 40), 8);
    xrfg::D3D12NvidiaOpticalFlowOptions half{};
    half.input_scale = xrfg::D3D12NvidiaInputScale::half;
    xrfg::D3D12NvidiaOpticalFlowOptions layer_half = half;
    layer_half.foveated_layers = true;
    xrfg::D3D12NvidiaOpticalFlowOptions layer_full = layer_half;
    layer_full.input_scale = xrfg::D3D12NvidiaInputScale::full;
    struct Configuration {
        const char* name;
        std::vector<LayerShape> layers;
    };
    const std::array<Configuration, 3> configurations{
        Configuration{"composed", {LayerShape{composed.first, composed.second, half}}},
        Configuration{"layers", {LayerShape{periphery.first, periphery.second, layer_half},
                                    LayerShape{focus.first, focus.second, layer_half}}},
        Configuration{"layers, P 100%", {LayerShape{periphery.first, periphery.second, layer_full},
                                            LayerShape{focus.first, focus.second, layer_half}}}};
    const auto percentile = [](std::vector<double> values, double p) {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[static_cast<std::size_t>(p * static_cast<double>(values.size() - 1))];
    };
    for (bool triple : {false, true}) {
        std::array<LayerSwapchainRun, 3> totals{};
        for (int round = 0; round < rounds; ++round) {
            for (std::size_t c = 0; c < configurations.size(); ++c) {
                const LayerSwapchainRun run = run_layer_swapchains(fixture, configurations[c].layers, pairs, triple);
                if (run.written_us.size() <= 4) continue; // the first pairs warm up
                const auto append = [](std::vector<double>& to, const std::vector<double>& from) {
                    to.insert(to.end(), from.begin() + 4, from.end());
                };
                append(totals[c].written_us, run.written_us);
                append(totals[c].composition_us, run.composition_us);
                append(totals[c].pack_us, run.pack_us);
                append(totals[c].flow_us, run.flow_us);
                append(totals[c].gpu_total_us, run.gpu_total_us);
            }
        }
        for (std::size_t c = 0; c < configurations.size(); ++c) {
            std::cout << "foveated bench " << (triple ? "3X " : "2X ") << configurations[c].name << " [";
            for (std::size_t layer = 0; layer < configurations[c].layers.size(); ++layer) {
                const LayerShape& shape = configurations[c].layers[layer];
                std::cout << (layer != 0 ? " + " : "") << "2x " << shape.width << "x" << shape.height << " flow "
                          << (shape.options.input_scale == xrfg::D3D12NvidiaInputScale::full ? "100%" : "50%");
            }
            const LayerSwapchainRun& t = totals[c];
            std::cout << "], shared queue: written p10/p50/p90 us " << percentile(t.written_us, 0.1) << "/"
                      << percentile(t.written_us, 0.5) << "/" << percentile(t.written_us, 0.9)
                      << "; composition GPU (all swapchains) p10/p50/p90 us " << percentile(t.composition_us, 0.1)
                      << "/" << percentile(t.composition_us, 0.5) << "/" << percentile(t.composition_us, 0.9)
                      << "; p50 us pack " << percentile(t.pack_us, 0.5) << " flow "
                      << percentile(t.flow_us, 0.5) << " synthesizer total " << percentile(t.gpu_total_us, 0.5)
                      << " (" << t.written_us.size() << " pairs)" << std::endl;
        }
    }
    fixture.require_no_debug_errors();
}

// DCS Control (0235): the two layers as stereo images (XRFG_TEST_STEREO_LAYERS_BENCH=1).
#include "stereo_layers_bench.inc"

// Foveated layers: the quality of generated frames per view against composed,
// each against the true frame between (XRFG_TEST_FOVEATED_QUALITY=1).
#include "foveated_quality.inc"

// DCS Control (0033): whether a hardware NVIDIA adapter is present (the
// NVIDIA-only tests need the optical-flow engine).
bool nvidia_hardware_present() {
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf())))) {
        return false;
    }
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> candidate;
        if (FAILED(factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(candidate.GetAddressOf())))) {
            return false;
        }
        DXGI_ADAPTER_DESC1 description{};
        if (SUCCEEDED(candidate->GetDesc1(&description)) && description.VendorId == 0x10deU &&
            (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            return true;
        }
    }
}

int main() {
    const bool trace_test = std::getenv("XRFG_TEST_GPU_TRACE") != nullptr;
    const auto trace_dir = std::filesystem::temp_directory_path() /
        ("xrfg-v073-gpu-" + std::to_string(GetCurrentProcessId()));
    if (trace_test) {
        std::filesystem::create_directories(trace_dir);
        std::ofstream(trace_dir / "ofxr_bridge.ini") <<
            "[diagnostics]\nlogging_enabled=1\nmax_file_mb=32\nflush_each_event=0\n";
        xrfg::bridge_flight_logger().initialize(trace_dir);
    }
    try {
        // DCS Control (0057): 0033's XRFG_TEST_FAST_COMPOSITION (and its
        // bench) are gone with [ofxr] fast_composition. The NVIDIA-only tests
        // below return kSkipped without NVIDIA hardware (ctest:
        // SKIP_RETURN_CODE, shown as skipped).
        constexpr int kSkipped = 77;
        // The benches (ctest label bench) run on the optical-flow engine.
        for (const char* bench : {"XRFG_TEST_PARALLEL_EYES_BENCH", "XRFG_TEST_DCS_MOTION_BENCH",
                 "XRFG_TEST_COCKPIT_DEPTH_BENCH", "XRFG_TEST_OCCLUSION_BENCH", "XRFG_TEST_TRIPLE_BENCH",
                 "XRFG_TEST_CURSOR_BENCH", "XRFG_TEST_WARM_ONE_BENCH", // 0059
                 "XRFG_TEST_FOVEATED_BENCH", "XRFG_TEST_FOVEATED_QUALITY", "XRFG_TEST_FG_TRIPLE_BENCH", // 0123
                 "XRFG_TEST_FG_EXTRAS_ASYNC", // 0125
                 "XRFG_TEST_STEREO_LAYERS_BENCH"}) { // 0235
            if (GetEnvironmentVariableA(bench, nullptr, 0) && !nvidia_hardware_present()) {
                std::cout << bench << " skipped: no NVIDIA hardware adapter\n";
                return kSkipped;
            }
        }
        // DCS Control (0038): [ofxr] parallel_eye_synthesis against the shared
        // synthesis queue, every byte, and its time to written.
        if (GetEnvironmentVariableA("XRFG_TEST_PARALLEL_EYES", nullptr, 0)) {
            if (!nvidia_hardware_present()) {
                std::cout << "D3D12 parallel eye synthesis tests skipped: no NVIDIA hardware adapter\n";
                return kSkipped;
            }
            run_parallel_eye_synthesis_equivalence();
            std::cout << "D3D12 parallel eye synthesis tests passed\n";
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_PARALLEL_EYES_BENCH", nullptr, 0)) {
            bench_parallel_eye_synthesis();
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_STEREO_LAYERS_BENCH", nullptr, 0)) { // DCS Control (0235)
            bench_stereo_layers();
            return 0;
        }
        // Foveated layers: one composed image per eye against two layers.
        if (GetEnvironmentVariableA("XRFG_TEST_FOVEATED_BENCH", nullptr, 0)) {
            bench_foveated_layers();
            return 0;
        }
        // Foveated layers: the generated frames' quality, both ways, against
        // the true frame between (tests/foveated_quality.inc).
        if (GetEnvironmentVariableA("XRFG_TEST_FOVEATED_QUALITY", nullptr, 0)) {
            bench_foveated_quality();
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_NVIDIA_QUALITY", nullptr, 0)) {
            run_nvidia_fast_controls();
            return 0;
        }
        // DCS Control (0030): the occlusion handling against the true
        // in-between frame, and its GPU cost at a headset's resolution.
        if (GetEnvironmentVariableA("XRFG_TEST_NVIDIA_OCCLUSION_QUALITY", nullptr, 0)) {
            run_nvidia_occlusion_controls();
            std::cout << "D3D12 NVIDIA occlusion quality tests passed\n";
            return 0;
        }
        // DCS Control (0036): DCS's motion vectors against the true middle
        // frame on the optical-flow engine (passes as skipped without one),
        // and their GPU cost at a headset's resolution.
        if (GetEnvironmentVariableA("XRFG_TEST_DCS_MOTION", nullptr, 0)) {
            if (!nvidia_hardware_present()) {
                std::cout << "D3D12 DCS motion tests skipped: no NVIDIA hardware adapter\n";
                return kSkipped; // DCS Control (0057)
            }
            run_dcs_motion_fixtures();
            std::cout << "D3D12 DCS motion tests passed\n";
            return 0;
        }
        // DCS Control (0128): [ofxr] dcs_motion_focus's fixtures (tests/fg_focus_motion.inc).
        if (GetEnvironmentVariableA("XRFG_TEST_FG_FOCUS_MOTION", nullptr, 0)) {
            if (!nvidia_hardware_present()) {
                std::cout << "D3D12 FG focus motion tests skipped: no NVIDIA hardware adapter\n";
                return kSkipped;
            }
            run_fg_focus_motion_fixtures();
            std::cout << "D3D12 FG focus motion tests passed\n";
            return 0;
        }
        // DCS Control (0130): [ofxr] dcs_motion_cover's fixtures (tests/fg_cover.inc).
        if (GetEnvironmentVariableA("XRFG_TEST_FG_COVER", nullptr, 0)) {
            if (!nvidia_hardware_present()) {
                std::cout << "D3D12 FG cover tests skipped: no NVIDIA hardware adapter\n";
                return kSkipped;
            }
            // DCS Control (0130, live round 2): XRFG_TEST_FG_COVER_LIVE=<dir>: the exported live pairs.
            char live_dir[512]{};
            if (GetEnvironmentVariableA("XRFG_TEST_FG_COVER_LIVE", live_dir, sizeof(live_dir)) != 0) {
                run_fg_cover_live(live_dir);
                std::cout << "D3D12 FG cover live pairs done\n";
                return 0;
            }
            run_fg_cover_fixtures();
            std::cout << "D3D12 FG cover tests passed\n";
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_dcs_motion_composition(bench_fixture, 5424, 5356);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        // DCS Control (0035): the cockpit depth's GPU cost.
        if (GetEnvironmentVariableA("XRFG_TEST_COCKPIT_DEPTH_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_cockpit_depth_composition(bench_fixture, 5424, 5356);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_OCCLUSION_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            // DCS Control (0031): and the cockpit mask's own cost (without
            // and with a mask). DCS Control (0057): level 1 only.
            bench_occlusion_composition(bench_fixture, 5424, 5356, 0, 1);
            bench_occlusion_composition(bench_fixture, 5424, 5356, 1, 1);
            // At a headset's eye image as well (the resample's grid is the
            // same size at both: it is bounded to 512 texels across).
            bench_occlusion_composition(bench_fixture, 5424, 5356, 0, 1, true);
            bench_occlusion_composition(bench_fixture, 5424, 5356, 1, 1, true);
            bench_occlusion_composition(bench_fixture, 2712, 2678, 0, 1, true);
            bench_occlusion_composition(bench_fixture, 2712, 2678, 1, 1, true);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        // DCS VR Control (0010): the smooth cursor on the optical-flow engine
        // alone, and its GPU cost on hardware.
        if (GetEnvironmentVariableA("XRFG_TEST_NVIDIA_CURSOR", nullptr, 0)) {
            D3D12WarpFixture nvidia_fixture(true);
            test_triple_cursor_keeps_the_option(nvidia_fixture);
            test_smooth_cursor(nvidia_fixture, xrfg::D3D12OpticalFlowBackend::nvidia);
            test_single_eye_nvidia_timing(nvidia_fixture); // DCS VR Control (0012)
            xrfg::D3D12NvidiaOpticalFlowOptions full_bidirectional{};
            full_bidirectional.input_scale = xrfg::D3D12NvidiaInputScale::full;
            full_bidirectional.bidirectional = true;
            test_smooth_cursor(nvidia_fixture, xrfg::D3D12OpticalFlowBackend::nvidia,
                full_bidirectional);
            nvidia_fixture.require_no_debug_errors();
            std::cout << "D3D12 NVIDIA smooth cursor tests passed\n";
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_CURSOR_REPLAY_FULL", nullptr, 0)) {
            D3D12WarpFixture replay_fixture(true);
            test_cursor_replay_full(replay_fixture);
            replay_fixture.require_no_debug_errors();
            return 0;
        }
        // DCS Control (0125): a key turned on right after the start waits for no _extras pipeline
        // (tests/fg_extras_async.inc).
        if (GetEnvironmentVariableA("XRFG_TEST_FG_EXTRAS_ASYNC", nullptr, 0)) {
            D3D12WarpFixture async_fixture(true);
            run_fg_extras_async(async_fixture);
            async_fixture.require_no_debug_errors();
            std::cout << "D3D12 FG extras async tests passed\n";
            return 0;
        }
        // DCS Control (0123): the composition with DCS's mask and MVs in 2X and 3X (tests/fg_triple_bench.inc).
        if (GetEnvironmentVariableA("XRFG_TEST_FG_TRIPLE_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_fg_motion_triple(bench_fixture, 5424, 5356);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_TRIPLE_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_triple_composition(bench_fixture, 2712, 2678);
            bench_triple_composition(bench_fixture, 5424, 5356);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        // DCS Control (0059): adaptive cadence's warm 1X.
        if (GetEnvironmentVariableA("XRFG_TEST_WARM_ONE_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_warm_one(bench_fixture, 2712, 2678);
            bench_warm_one(bench_fixture, 3200, 3200);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        if (GetEnvironmentVariableA("XRFG_TEST_CURSOR_BENCH", nullptr, 0)) {
            D3D12WarpFixture bench_fixture(true);
            bench_smooth_cursor(bench_fixture, 2560, 2560);
            bench_smooth_cursor(bench_fixture, 3200, 3200);
            bench_fixture.require_no_debug_errors();
            return 0;
        }
        D3D12WarpFixture fixture;
        // DCS Control (0288): the live rebuild alone.
        if (GetEnvironmentVariableA("XRFG_TEST_RECONFIGURE", nullptr, 0)) {
            test_reconfigure_keeps_fence_values_in_flight(fixture);
            test_smooth_cursor(fixture);
            fixture.require_no_debug_errors();
            std::cout << "D3D12 live rebuild tests passed\n";
            return 0;
        }
        // The history read in place alone.
        if (GetEnvironmentVariableA("XRFG_TEST_IN_PLACE", nullptr, 0)) {
            test_in_place_history_matches_copies(fixture);
            test_in_place_read_behind_an_unfinished_one(fixture);
            test_in_place_history_on_a_slow_queue(fixture);
            test_current_in_place(fixture);
            fixture.require_no_debug_errors();
            std::cout << "D3D12 in-place history tests passed\n";
            return 0;
        }
        // The smooth cursor's detection alone.
        if (GetEnvironmentVariableA("XRFG_TEST_CURSOR_DETECTION", nullptr, 0)) {
            test_cursor_reacquire(fixture);
            test_cursor_belief_out_of_date(fixture);
            fixture.require_no_debug_errors();
            std::cout << "D3D12 cursor detection tests passed\n";
            return 0;
        }
        test_stereo_capture_ring(fixture);
        test_capture_is_async_and_consumer_fence_blocks_reuse(fixture);
        test_pending_consumer(fixture); // DCS Control (0264)
        test_depth_capture_path(fixture);
        test_depth_private_history_allows_shader_resource_views(fixture);
        test_rolling_frame_synthesizer(fixture);
        test_in_place_history_matches_copies(fixture); // DCS VR Control (0008)
        test_in_place_read_behind_an_unfinished_one(fixture);
        test_in_place_history_on_a_slow_queue(fixture);
        test_current_in_place(fixture); // DCS Control (0278)
        test_visibility_mask_draws_only_the_visible_area(fixture); // 0008
        test_cockpit_mask_composition(fixture); // DCS Control (0031)
        test_cockpit_mask_pupil_relabel(fixture); // DCS Control (0132)
        test_cockpit_depth_composition(fixture); // DCS Control (0035)
        test_focus_edge_band(fixture); // DCS Control (0034)
        test_bare_views(fixture);
        test_synthesis_on_a_dedicated_queue(fixture);
        test_reconfigure_keeps_fence_values_in_flight(fixture); // DCS Control (0288)
        test_double_wide_single_slice_views(fixture);
        test_stereo_motion_synthesis_beats_same_pixel_blend(fixture);
        test_dlss_motion_vector_stereo_stream_pairing(fixture);
        test_dlss_motion_vector_gpu_ingress(fixture);
        test_dlss_motion_vector_strafe_rejects_double_edges(fixture);
        test_rotation_aware_synthesis_beats_uncompensated_flow(fixture);
        test_cursor_template_decoding(); // DCS VR Control (0010)
        test_smooth_cursor(fixture); // 0010
        test_cursor_reacquire(fixture); // DCS Control (0082)
        test_cursor_belief_out_of_date(fixture);
        test_cursor_replay(fixture); // optional: XRFG_TEST_CURSOR_REPLAY
        test_submission_backpressure_and_recovery(
            fixture,
            xrfg::D3D12OpticalFlowBackend::fidelity_fx);
        fixture.require_no_debug_errors();
        std::array<char, 8> nvidia_test{};
        const DWORD nvidia_test_length = GetEnvironmentVariableA(
            "XRFG_TEST_NVIDIA",
            nvidia_test.data(),
            static_cast<DWORD>(nvidia_test.size()));
        if (nvidia_test_length == 1 && nvidia_test[0] == '1') {
            xrfg::D3D12NvidiaOpticalFlowOptions nvidia_options;
            std::array<char, 16> preset{};
            const DWORD preset_length = GetEnvironmentVariableA(
                "XRFG_TEST_NVIDIA_PRESET",
                preset.data(),
                static_cast<DWORD>(preset.size()));
            if (preset_length == 4 && _stricmp(preset.data(), "slow") == 0) {
                nvidia_options.preset =
                    xrfg::D3D12NvidiaPerformancePreset::slow;
            } else if (preset_length == 4 && _stricmp(preset.data(), "fast") == 0) {
                nvidia_options.preset =
                    xrfg::D3D12NvidiaPerformancePreset::fast;
            }
            std::array<char, 8> input_scale{};
            const DWORD input_scale_length = GetEnvironmentVariableA(
                "XRFG_TEST_NVIDIA_INPUT_SCALE",
                input_scale.data(),
                static_cast<DWORD>(input_scale.size()));
            if (input_scale_length == 3 &&
                std::string_view(input_scale.data(), input_scale_length) == "100") {
                nvidia_options.input_scale = xrfg::D3D12NvidiaInputScale::full;
            } else if (input_scale_length == 2 &&
                std::string_view(input_scale.data(), input_scale_length) ==
                    "75") {
                nvidia_options.input_scale =
                    xrfg::D3D12NvidiaInputScale::three_quarter;
            } else if (input_scale_length == 2 &&
                       std::string_view(
                           input_scale.data(), input_scale_length) == "50") {
                nvidia_options.input_scale =
                    xrfg::D3D12NvidiaInputScale::half;
            }
            std::array<char, 8> bidirectional{};
            const DWORD bidirectional_length = GetEnvironmentVariableA(
                "XRFG_TEST_NVIDIA_BIDIRECTIONAL",
                bidirectional.data(),
                static_cast<DWORD>(bidirectional.size()));
            nvidia_options.bidirectional = bidirectional_length == 1 &&
                bidirectional[0] == '1';
            // DCS Control (0030): XRFG_TEST_NVIDIA_OCCLUSION=1 runs this suite
            // at that nvidia_occlusion_aware level (0057: 2 and 3 are gone).
            std::array<char, 8> occlusion{};
            const DWORD occlusion_length = GetEnvironmentVariableA(
                "XRFG_TEST_NVIDIA_OCCLUSION",
                occlusion.data(),
                static_cast<DWORD>(occlusion.size()));
            nvidia_options.occlusion_aware = occlusion_length == 1 && occlusion[0] >= '0' &&
                    occlusion[0] <= '1' ? static_cast<std::uint32_t>(occlusion[0] - '0') : 0U;
            D3D12WarpFixture nvidia_fixture(true);
            // DCS VR Control (0008): the in-place history on the optical-flow
            // engine too (first: nothing below depends on it).
            test_in_place_history_matches_copies(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_in_place_history_on_a_slow_queue(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_visibility_mask_draws_only_the_visible_area(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_cockpit_mask_composition( // DCS Control (0031)
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_cockpit_mask_pupil_relabel( // DCS Control (0132)
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_cockpit_depth_composition( // DCS Control (0035)
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_focus_edge_band( // DCS Control (0034)
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_bare_views(nvidia_fixture, xrfg::D3D12OpticalFlowBackend::nvidia);
            test_stereo_motion_synthesis_beats_same_pixel_blend(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia,
                true,
                nvidia_options);
            test_double_wide_single_slice_views(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia,
                nvidia_options);
            test_rotation_aware_synthesis_beats_uncompensated_flow(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia,
                nvidia_options);
            test_dlss_motion_vector_gpu_ingress(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            test_smooth_cursor( // DCS VR Control (0010)
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia,
                nvidia_options);
            test_triple_cursor_keeps_the_option(nvidia_fixture);
            test_submission_backpressure_and_recovery(
                nvidia_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia,
                nvidia_options);
            if (GetEnvironmentVariableA(
                    "XRFG_TEST_NVIDIA_CONTEXT_STRESS", nullptr, 0)) {
                test_nvidia_serialized_eye_context_stress(
                    nvidia_fixture,
                    nvidia_options);
            }
            nvidia_fixture.require_no_debug_errors();
            std::cout << "D3D12 NVIDIA OFA synthesis test passed\n";
        }
        std::array<char, 8> nvidia_cropped_test{};
        const DWORD nvidia_cropped_test_length = GetEnvironmentVariableA(
            "XRFG_TEST_NVIDIA_CROPPED",
            nvidia_cropped_test.data(),
            static_cast<DWORD>(nvidia_cropped_test.size()));
        if (nvidia_cropped_test_length == 1 &&
            nvidia_cropped_test[0] == '1') {
            D3D12WarpFixture nvidia_cropped_fixture(true);
            test_rotation_aware_synthesis_beats_uncompensated_flow(
                nvidia_cropped_fixture,
                xrfg::D3D12OpticalFlowBackend::nvidia);
            nvidia_cropped_fixture.require_no_debug_errors();
            std::cout << "D3D12 NVIDIA OFA cropped synthesis test passed\n";
        }
        std::array<char, 8> hardware_repeat_test{};
        const DWORD hardware_repeat_test_length = GetEnvironmentVariableA(
            "XRFG_TEST_HARDWARE_REPEAT",
            hardware_repeat_test.data(),
            static_cast<DWORD>(hardware_repeat_test.size()));
        if (hardware_repeat_test_length == 1 &&
            hardware_repeat_test[0] == '1') {
            D3D12WarpFixture hardware_repeat_fixture(true);
            test_stereo_motion_synthesis_beats_same_pixel_blend(
                hardware_repeat_fixture,
                xrfg::D3D12OpticalFlowBackend::fidelity_fx,
                true);
            hardware_repeat_fixture.require_no_debug_errors();
            std::cout << "D3D12 hardware repeated-capture test passed\n";
        }
        std::cout << "D3D12 WARP asynchronous history/synthesis tests passed\n";
        if (trace_test) {
            const auto path = xrfg::bridge_flight_logger().log_path();
            std::ifstream input(path);
            const std::string contents{std::istreambuf_iterator<char>(input), {}};
            require(
                contents.find(
                    "op=synthesis_frame_start_wait result=-2147024726") !=
                    std::string::npos,
                "transient frame-start synthesis wait breadcrumb missing");
            xrfg::bridge_flight_logger().shutdown();
            input.close();
            std::filesystem::remove_all(trace_dir);
        }
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "D3D12 WARP asynchronous history/synthesis test failed: "
                  << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
