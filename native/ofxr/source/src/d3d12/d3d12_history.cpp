#include "xrfg/d3d12_history.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace xrfg {
namespace {

using Microsoft::WRL::ComPtr;

void dred_marker(ID3D12GraphicsCommandList* command_list, const char* label) noexcept {
    if (command_list != nullptr && label != nullptr &&
        bridge_flight_logger().enabled()) {
        command_list->SetMarker(1U, label, static_cast<UINT>(std::strlen(label)));
    }
}

[[nodiscard]] bool matching_description(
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

[[nodiscard]] bool same_device(
    ID3D12Device* expected,
    ID3D12DeviceChild* object) noexcept {
    if (expected == nullptr || object == nullptr) {
        return false;
    }

    ComPtr<ID3D12Device> actual;
    if (FAILED(object->GetDevice(IID_PPV_ARGS(actual.GetAddressOf())))) {
        return false;
    }

    ComPtr<IUnknown> expected_identity;
    ComPtr<IUnknown> actual_identity;
    return SUCCEEDED(expected->QueryInterface(IID_PPV_ARGS(expected_identity.GetAddressOf()))) &&
           SUCCEEDED(actual->QueryInterface(IID_PPV_ARGS(actual_identity.GetAddressOf()))) &&
           expected_identity.Get() == actual_identity.Get();
}

[[nodiscard]] bool same_adapter(
    ID3D12Device* expected,
    ID3D12DeviceChild* object) noexcept {
    if (expected == nullptr || object == nullptr) {
        return false;
    }
    ComPtr<ID3D12Device> actual;
    if (FAILED(object->GetDevice(IID_PPV_ARGS(actual.GetAddressOf())))) {
        return false;
    }
    const LUID expected_luid = expected->GetAdapterLuid();
    const LUID actual_luid = actual->GetAdapterLuid();
    return expected_luid.HighPart == actual_luid.HighPart &&
           expected_luid.LowPart == actual_luid.LowPart;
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

}  // namespace

struct D3D12SwapchainHistory::Impl {
    struct HistorySlot {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12CommandAllocator> capture_allocator;
        ComPtr<ID3D12GraphicsCommandList> capture_list;
        D3D12HistoryCaptureTicket ticket{};
        std::uint64_t capture_fence_value{};
        std::uint64_t active_lease_serial{};
        ComPtr<ID3D12Fence> consumer_fence;
        std::uint64_t consumer_fence_value{};
        bool valid{};
        // DCS Control (0278): holds of the epoch, those being read, the fence
        // of the last read that ended.
        std::uint32_t holds{};
        std::uint32_t hold_readers{};
        std::uint64_t hold_epoch{1};
        ComPtr<ID3D12Fence> hold_fence;
        std::uint64_t hold_fence_value{};
    };

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    std::vector<ComPtr<ID3D12Resource>> source_images;
    ComPtr<ID3D12Fence> producer_fence;
    HANDLE fence_event{};
    // DCS Control (0029): a bounded fence wait ran out (logged once).
    bool fence_wait_timeout_logged{};
    // kSlotCount slots of their own, or (in place) one per source.
    std::vector<HistorySlot> slots;
    D3D12_RESOURCE_STATES release_state{};
    // DCS VR Control (0008): see initialize_in_place.
    bool in_place{};
    D3D12SwapchainHistory::ReadRetiredHook read_retired_hook;
    // Of this window (synthesis_busy result=4, bridge_flight_logger.hpp): the reads in place, those of them queued
    // behind an unfinished one, and when it began.
    std::uint64_t window_reads{};
    std::uint64_t window_reads_behind{};
    std::uint64_t window_began_ms{};
    bool reads_behind_said{};
    std::uint64_t next_serial{1};
    std::uint64_t next_fence_value{1};
    std::uint64_t next_lease_serial{1};
    std::uint64_t last_submitted_fence_value{};
    std::uint32_t next_slot{};
    D3D12HistoryCaptureTicket pending_ticket{};
    bool has_pending_capture{};
    bool capture_enabled{};
    bool completion_unknown{};
    // DCS Control (0156): the capture copies' GPU timer (copy_timers only;
    // never made in place, where nothing is copied).
    std::unique_ptr<CopyGpuTimer> copy_timer;

    ~Impl() {
        if (fence_event != nullptr) {
            CloseHandle(fence_event);
        }
    }

    [[nodiscard]] static bool matching_ticket(
        const D3D12HistoryCaptureTicket& left,
        const D3D12HistoryCaptureTicket& right) noexcept {
        return left.serial == right.serial &&
               left.fence_value == right.fence_value &&
               left.slot == right.slot &&
               left.source_index == right.source_index;
    }

    [[nodiscard]] static bool matching_lease(
        const D3D12HistoryConsumerLease& lease,
        const HistorySlot& slot,
        std::uint32_t slot_index) noexcept {
        return lease.capture_serial != 0 &&
               lease.lease_serial != 0 &&
               lease.slot == slot_index &&
               slot.valid &&
               slot.ticket.serial == lease.capture_serial &&
               slot.active_lease_serial == lease.lease_serial;
    }

    [[nodiscard]] HRESULT create_closed_command_list(
        UINT node_mask,
        HistorySlot& slot,
        D3D12HistoryInitializationStage* failure_stage) noexcept {
        HRESULT result = device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(slot.capture_allocator.GetAddressOf()));
        if (FAILED(result)) {
            if (failure_stage != nullptr) {
                *failure_stage =
                    D3D12HistoryInitializationStage::create_slot_allocator;
            }
            return result;
        }
        result = device->CreateCommandList(
            node_mask,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            slot.capture_allocator.Get(),
            nullptr,
            IID_PPV_ARGS(slot.capture_list.GetAddressOf()));
        if (FAILED(result)) {
            if (failure_stage != nullptr) {
                *failure_stage =
                    D3D12HistoryInitializationStage::create_slot_command_list;
            }
            return result;
        }
        // DRED reports this stable name if a device removal stops inside the bridge's
        // history copy, distinguishing it from game, NGX and synthesis work.
        slot.capture_list->SetName(L"OFXR History Capture");
        result = slot.capture_list->Close();
        if (FAILED(result) && failure_stage != nullptr) {
            *failure_stage =
                D3D12HistoryInitializationStage::close_slot_command_list;
        }
        return result;
    }

    [[nodiscard]] HRESULT initialize(
        ID3D12Device* input_device,
        ID3D12CommandQueue* input_queue,
        std::span<ID3D12Resource* const> inputs,
        D3D12_RESOURCE_STATES input_release_state,
        D3D12HistoryInitializationStage* failure_stage,
        bool input_in_place = false,
        bool simultaneous_slots = false) {
        if (failure_stage != nullptr) {
            *failure_stage = D3D12HistoryInitializationStage::complete;
        }
        if (input_device == nullptr || input_queue == nullptr || inputs.empty() ||
            (input_release_state != D3D12_RESOURCE_STATE_RENDER_TARGET &&
             input_release_state != D3D12_RESOURCE_STATE_DEPTH_WRITE &&
             input_release_state != D3D12_RESOURCE_STATE_COMMON) ||
            input_queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            !same_device(input_device, input_queue)) {
            if (failure_stage != nullptr) {
                *failure_stage = D3D12HistoryInitializationStage::arguments;
            }
            return E_INVALIDARG;
        }

        ID3D12Resource* const first_source = inputs.front();
        if (first_source == nullptr || !same_adapter(input_device, first_source)) {
            if (failure_stage != nullptr) {
                *failure_stage = D3D12HistoryInitializationStage::first_source;
            }
            return E_INVALIDARG;
        }

        const D3D12_RESOURCE_DESC source_description = first_source->GetDesc();
        if (source_description.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            source_description.Width == 0 || source_description.Height == 0 ||
            source_description.DepthOrArraySize == 0 || source_description.MipLevels == 0 ||
            source_description.SampleDesc.Count == 0) {
            if (failure_stage != nullptr) {
                *failure_stage =
                    D3D12HistoryInitializationStage::source_description;
            }
            return E_INVALIDARG;
        }

        source_images.reserve(inputs.size());
        for (ID3D12Resource* source : inputs) {
            if (source == nullptr || !same_adapter(input_device, source) ||
                !matching_description(source_description, source->GetDesc())) {
                if (failure_stage != nullptr) {
                    *failure_stage =
                        D3D12HistoryInitializationStage::source_validation;
                }
                return E_INVALIDARG;
            }
            ComPtr<ID3D12Resource> retained_source = source;
            source_images.push_back(std::move(retained_source));
        }

        device = input_device;
        queue = input_queue;
        release_state = input_release_state;
        if (!input_in_place && copy_gpu_timing()) { // DCS Control (0156)
            copy_timer = std::make_unique<CopyGpuTimer>();
            if (!copy_timer->initialize(device.Get(), queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 8)) {
                copy_timer.reset();
            }
        }

        const D3D12_COMMAND_QUEUE_DESC queue_description = queue->GetDesc();
        D3D12_HEAP_PROPERTIES heap_properties{};
        heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap_properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heap_properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        heap_properties.CreationNodeMask =
            queue_description.NodeMask == 0 ? 1U : queue_description.NodeMask;
        heap_properties.VisibleNodeMask = heap_properties.CreationNodeMask;

        D3D12_RESOURCE_DESC history_description = source_description;
        history_description.Flags = static_cast<D3D12_RESOURCE_FLAGS>(
            history_description.Flags & ~D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
        if (simultaneous_slots) { // DCS Control (0278)
            history_description.Flags |= D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        }
        in_place = input_in_place;
        if (in_place) {
            // DCS VR Control (0008): the sources are the slots; a consumer
            // reads them, so they must allow it.
            slots.resize(source_images.size());
            for (std::size_t index = 0; index < source_images.size(); ++index) {
                if ((source_images[index]->GetDesc().Flags &
                     D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
                    if (failure_stage != nullptr) {
                        *failure_stage =
                            D3D12HistoryInitializationStage::source_validation;
                    }
                    return E_INVALIDARG;
                }
                slots[index].resource = source_images[index];
            }
        } else {
            slots.resize(D3D12SwapchainHistory::kSlotCount);
        }
        if (!in_place) {
            for (HistorySlot& slot : slots) {
                HRESULT result = device->CreateCommittedResource(
                    &heap_properties,
                    D3D12_HEAP_FLAG_NONE,
                    &history_description,
                    D3D12_RESOURCE_STATE_COMMON,
                    nullptr,
                    IID_PPV_ARGS(slot.resource.GetAddressOf()));
                if (FAILED(result)) {
                    if (failure_stage != nullptr) {
                        *failure_stage =
                            D3D12HistoryInitializationStage::create_slot_resource;
                    }
                    return result;
                }
                result = create_closed_command_list(
                    queue_description.NodeMask, slot, failure_stage);
                if (FAILED(result)) {
                    return result;
                }
            }
        }

        HRESULT result = device->CreateFence(
            0,
            D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(producer_fence.GetAddressOf()));
        if (FAILED(result)) {
            if (failure_stage != nullptr) {
                *failure_stage = D3D12HistoryInitializationStage::create_fence;
            }
            return result;
        }

        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (fence_event == nullptr) {
            if (failure_stage != nullptr) {
                *failure_stage = D3D12HistoryInitializationStage::create_event;
            }
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_NOT_ENOUGH_MEMORY : error);
        }

        capture_enabled = true;
        return S_OK;
    }

    [[nodiscard]] static HRESULT fence_status(
        ID3D12Fence* fence,
        std::uint64_t value) noexcept {
        if (value == 0) {
            return S_OK;
        }
        if (fence == nullptr) {
            return E_UNEXPECTED;
        }
        const std::uint64_t completed = fence->GetCompletedValue();
        if (completed == std::numeric_limits<std::uint64_t>::max()) {
            return E_FAIL;
        }
        return completed >= value ? S_OK : S_FALSE;
    }

    // DCS Control (0029): bounded, as the synthesizer's: past
    // kFenceWaitBoundMs this fails with ERROR_TIMEOUT and wait_for_idle turns
    // capture off, as for any fence failure. The event can carry a wake from
    // an earlier wait that ran out, so a wake re-checks the fence and waits
    // again within the same bound. Logged once per history:
    // presenter_transition result=953, a= the value waited for, b= the
    // fence's completed value, c= the bound in ms.
    static constexpr DWORD kFenceWaitBoundMs = 2000;

    [[nodiscard]] HRESULT wait_for_fence(
        ID3D12Fence* fence,
        std::uint64_t value) noexcept {
        const HRESULT status = fence_status(fence, value);
        if (status != S_FALSE) {
            return status;
        }
        if (fence_event == nullptr) {
            return E_UNEXPECTED;
        }
        xrfg::FrameHoldFenceWait frame_hold_fence; // DCS Control (0048)
        const ULONGLONG deadline = GetTickCount64() + kFenceWaitBoundMs;
        for (;;) {
            const HRESULT event_result = fence->SetEventOnCompletion(value, fence_event);
            if (FAILED(event_result)) {
                return event_result;
            }
            const ULONGLONG now = GetTickCount64();
            const DWORD wait_result = now >= deadline
                ? WAIT_TIMEOUT
                : WaitForSingleObject(fence_event, static_cast<DWORD>(deadline - now));
            if (wait_result != WAIT_OBJECT_0 && wait_result != WAIT_TIMEOUT) {
                const DWORD error = GetLastError();
                return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
            }
            const HRESULT now_status = fence_status(fence, value);
            if (now_status != S_FALSE) {
                return now_status == S_OK ? S_OK : E_FAIL;
            }
            if (wait_result == WAIT_TIMEOUT) {
                if (!fence_wait_timeout_logged) {
                    fence_wait_timeout_logged = true;
                    bridge_flight_logger().event(
                        BridgeFlightOperation::presenter_transition,
                        953,
                        value,
                        fence->GetCompletedValue(),
                        kFenceWaitBoundMs);
                }
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
        }
    }

    [[nodiscard]] HRESULT prepare_slot_for_capture(HistorySlot& slot) noexcept {
        if (slot.active_lease_serial != 0 || slot.holds != 0 || slot.hold_readers != 0) { // 0278
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        if (slot.hold_fence_value != 0) { // DCS Control (0278)
            const HRESULT held = fence_status(slot.hold_fence.Get(), slot.hold_fence_value);
            if (held != S_OK) {
                return held == S_FALSE ? HRESULT_FROM_WIN32(ERROR_BUSY) : held;
            }
            slot.hold_fence.Reset();
            slot.hold_fence_value = 0;
        }
        if (slot.consumer_fence_value != 0) {
            const HRESULT consumer_status =
                fence_status(slot.consumer_fence.Get(), slot.consumer_fence_value);
            if (consumer_status == S_FALSE) {
                return HRESULT_FROM_WIN32(ERROR_BUSY);
            }
            if (FAILED(consumer_status)) {
                return consumer_status;
            }
            slot.consumer_fence.Reset();
            slot.consumer_fence_value = 0;
        }
        const HRESULT producer_status = fence_status(producer_fence.Get(), slot.capture_fence_value);
        if (producer_status == S_FALSE) {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        return producer_status;
    }

    [[nodiscard]] HRESULT execute_and_signal(
        ID3D12GraphicsCommandList* command_list,
        std::uint64_t* output_value) noexcept {
        if (command_list == nullptr || output_value == nullptr ||
            next_fence_value == 0 ||
            next_fence_value == std::numeric_limits<std::uint64_t>::max()) {
            capture_enabled = false;
            return E_FAIL;
        }

        ID3D12CommandList* command_lists[] = {command_list};
        queue->ExecuteCommandLists(1, command_lists);
        completion_unknown = true;

        const std::uint64_t value = next_fence_value;
        const HRESULT result = queue->Signal(producer_fence.Get(), value);
        if (FAILED(result)) {
            capture_enabled = false;
            return result;
        }

        completion_unknown = false;
        last_submitted_fence_value = value;
        ++next_fence_value;
        *output_value = value;
        return S_OK;
    }

    [[nodiscard]] HRESULT capture(
        std::uint32_t source_index,
        D3D12HistoryCaptureTicket* output_ticket) noexcept {
        if (output_ticket == nullptr) {
            return E_POINTER;
        }
        *output_ticket = {};

        if (!capture_enabled || has_pending_capture) {
            return E_UNEXPECTED;
        }
        if (source_index >= source_images.size()) {
            return E_INVALIDARG;
        }
        if (next_serial == 0 || next_serial == std::numeric_limits<std::uint64_t>::max()) {
            capture_enabled = false;
            return E_FAIL;
        }
        if (in_place) {
            return capture_in_place(source_index, output_ticket);
        }

        HistorySlot& slot = slots[next_slot];
        HRESULT result = prepare_slot_for_capture(slot);
        if (FAILED(result)) {
            return result;
        }

        slot.valid = false;
        slot.ticket = {};
        result = slot.capture_allocator->Reset();
        if (FAILED(result)) {
            capture_enabled = false;
            return result;
        }
        result = slot.capture_list->Reset(slot.capture_allocator.Get(), nullptr);
        if (FAILED(result)) {
            capture_enabled = false;
            return result;
        }

        dred_marker(slot.capture_list.Get(), "OFXR history begin");
        // DCS Control (0156): the copy and its barriers, timed.
        std::uint32_t copy_token = CopyGpuTimer::kNone;
        if (copy_timer) {
            copy_timer->harvest();
            copy_token = copy_timer->begin(slot.capture_list.Get());
        }

        ID3D12Resource* const source = source_images[source_index].Get();
        const std::array<D3D12_RESOURCE_BARRIER, 2> before_copy{
            transition_barrier(source, release_state, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_barrier(
                slot.resource.Get(),
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_STATE_COPY_DEST),
        };
        slot.capture_list->ResourceBarrier(
            static_cast<UINT>(before_copy.size()),
            before_copy.data());
        dred_marker(slot.capture_list.Get(), "OFXR history copy");
        slot.capture_list->CopyResource(slot.resource.Get(), source);

        const std::array<D3D12_RESOURCE_BARRIER, 2> after_copy{
            transition_barrier(source, D3D12_RESOURCE_STATE_COPY_SOURCE, release_state),
            transition_barrier(
                slot.resource.Get(),
                D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_COMMON),
        };
        slot.capture_list->ResourceBarrier(
            static_cast<UINT>(after_copy.size()),
            after_copy.data());
        dred_marker(slot.capture_list.Get(), "OFXR history complete");
        if (copy_timer) {
            copy_timer->end(slot.capture_list.Get(), copy_token);
        }

        result = slot.capture_list->Close();
        if (FAILED(result)) {
            if (copy_timer) {
                copy_timer->cancel(copy_token);
            }
            capture_enabled = false;
            return result;
        }

        std::uint64_t fence_value = 0;
        result = execute_and_signal(slot.capture_list.Get(), &fence_value);
        if (FAILED(result)) {
            if (copy_timer) {
                copy_timer->cancel(copy_token);
            }
            return result;
        }
        if (copy_timer) {
            copy_timer->arm(copy_token, CopyGpuKind::history,
                copy_gpu_bytes(device.Get(), source), producer_fence.Get(), fence_value);
        }
        slot.capture_fence_value = fence_value;

        D3D12HistoryCaptureTicket submitted_ticket{};
        submitted_ticket.serial = next_serial;
        submitted_ticket.fence_value = fence_value;
        submitted_ticket.slot = next_slot;
        submitted_ticket.source_index = source_index;
        pending_ticket = submitted_ticket;
        has_pending_capture = true;
        *output_ticket = submitted_ticket;
        return S_OK;
    }

    [[nodiscard]] HRESULT commit(
        const D3D12HistoryCaptureTicket& requested_ticket) noexcept {
        if (!has_pending_capture || !matching_ticket(pending_ticket, requested_ticket) ||
            requested_ticket.slot >= slots.size()) {
            return E_INVALIDARG;
        }

        HistorySlot& slot = slots[requested_ticket.slot];
        slot.ticket = requested_ticket;
        slot.valid = true;
        pending_ticket = {};
        has_pending_capture = false;
        ++next_serial;
        if (!in_place) {
            next_slot = (next_slot + 1U) % D3D12SwapchainHistory::kSlotCount;
        }
        return S_OK;
    }

    void discard(const D3D12HistoryCaptureTicket& requested_ticket) noexcept {
        if (!has_pending_capture || !matching_ticket(pending_ticket, requested_ticket) ||
            requested_ticket.slot >= slots.size()) {
            return;
        }
        HistorySlot& slot = slots[requested_ticket.slot];
        slot.ticket = {};
        slot.valid = false;
        pending_ticket = {};
        has_pending_capture = false;
    }

    // Said at once the first time, then every 10 s while it happens.
    void count_in_place_read(bool behind) noexcept {
        if (!bridge_flight_logger().enabled()) {
            return;
        }
        const std::uint64_t now = GetTickCount64();
        if (window_reads == 0) {
            window_began_ms = now;
        }
        ++window_reads;
        window_reads_behind += behind ? 1U : 0U;
        const std::uint64_t window_ms = now - window_began_ms;
        if (window_ms < 10000U && (reads_behind_said || !behind)) {
            return;
        }
        if (window_reads_behind != 0) {
            reads_behind_said = true;
            bridge_flight_logger().event(BridgeFlightOperation::synthesis_busy, 4,
                window_reads_behind, window_reads, window_ms);
        }
        window_reads = 0;
        window_reads_behind = 0;
    }

    [[nodiscard]] HRESULT acquire_consumer(
        const D3D12HistoryCaptureTicket& requested_ticket,
        D3D12HistoryConsumerLease* output_lease,
        ID3D12Resource** output_resource,
        ID3D12Fence** output_producer_fence) noexcept {
        if (output_lease != nullptr) {
            *output_lease = {};
        }
        if (output_resource != nullptr) {
            *output_resource = nullptr;
        }
        if (output_producer_fence != nullptr) {
            *output_producer_fence = nullptr;
        }
        if (output_lease == nullptr || output_resource == nullptr ||
            output_producer_fence == nullptr) {
            return E_POINTER;
        }
        if (requested_ticket.slot >= slots.size() || requested_ticket.serial == 0 ||
            requested_ticket.fence_value == 0 ||
            next_lease_serial == 0 ||
            next_lease_serial == std::numeric_limits<std::uint64_t>::max()) {
            return E_INVALIDARG;
        }

        HistorySlot& slot = slots[requested_ticket.slot];
        if (!slot.valid || !matching_ticket(slot.ticket, requested_ticket) ||
            slot.active_lease_serial != 0 || slot.resource == nullptr || producer_fence == nullptr) {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        bool unfinished = false;
        if (slot.consumer_fence_value != 0) {
            const HRESULT consumer_status =
                fence_status(slot.consumer_fence.Get(), slot.consumer_fence_value);
            if (FAILED(consumer_status)) {
                return consumer_status;
            }
            unfinished = consumer_status == S_FALSE;
            // In place the GPU orders the two reads: the application's write between them waited for the first, and
            // the new read waits for that write. The first stays known until the new one is retired.
            if (unfinished && !in_place) {
                return HRESULT_FROM_WIN32(ERROR_BUSY);
            }
            if (!unfinished) {
                slot.consumer_fence.Reset();
                slot.consumer_fence_value = 0;
            }
        }
        if (in_place) {
            count_in_place_read(unfinished);
        }

        const std::uint64_t lease_serial = next_lease_serial++;
        slot.active_lease_serial = lease_serial;
        slot.resource->AddRef();
        producer_fence->AddRef();
        *output_resource = slot.resource.Get();
        *output_producer_fence = producer_fence.Get();
        output_lease->capture_serial = requested_ticket.serial;
        output_lease->lease_serial = lease_serial;
        output_lease->slot = requested_ticket.slot;
        return S_OK;
    }

    // DCS Control (0264): see D3D12SwapchainHistory::pending_consumer.
    // acquire_consumer's checks, in its order, with nothing cleared.
    [[nodiscard]] HRESULT pending_consumer(
        const D3D12HistoryCaptureTicket& requested_ticket,
        ID3D12Fence** output_fence,
        std::uint64_t* output_value) const noexcept {
        if (requested_ticket.slot >= slots.size()) {
            return S_OK;
        }
        const HistorySlot& slot = slots[requested_ticket.slot];
        if (!slot.valid || !matching_ticket(slot.ticket, requested_ticket) ||
            slot.active_lease_serial != 0 || in_place ||
            fence_status(slot.consumer_fence.Get(), slot.consumer_fence_value) != S_FALSE) {
            return S_OK;
        }
        *output_fence = slot.consumer_fence.Get();
        (*output_fence)->AddRef();
        *output_value = slot.consumer_fence_value;
        return S_FALSE;
    }

    [[nodiscard]] HRESULT retire_consumer(
        const D3D12HistoryConsumerLease& lease,
        ID3D12Fence* completion_fence,
        std::uint64_t completion_value) noexcept {
        if (lease.slot >= slots.size() || completion_fence == nullptr || completion_value == 0 ||
            !same_adapter(device.Get(), completion_fence)) {
            return E_INVALIDARG;
        }
        HistorySlot& slot = slots[lease.slot];
        if (!matching_lease(lease, slot, lease.slot)) {
            return E_INVALIDARG;
        }
        slot.consumer_fence = completion_fence;
        slot.consumer_fence_value = completion_value;
        slot.active_lease_serial = 0;
        // DCS VR Control (0008): every read of this source is queued now.
        if (in_place && read_retired_hook) {
            try {
                read_retired_hook(lease.slot, completion_fence, completion_value);
            } catch (...) {
            }
        }
        return S_OK;
    }

    // DCS VR Control (0008): see D3D12SwapchainHistory::initialize_in_place.
    // A source a consumer still holds is not captured over (the owner should
    // never have let it be written); one whose last consumer is still on the
    // GPU is, because the owner's write already waited for that read.
    [[nodiscard]] HRESULT capture_in_place(
        std::uint32_t source_index,
        D3D12HistoryCaptureTicket* output_ticket) noexcept {
        HistorySlot& slot = slots[source_index];
        if (slot.active_lease_serial != 0 || slot.holds != 0 || slot.hold_readers != 0) { // 0278
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        slot.valid = false;
        slot.ticket = {};
        if (next_fence_value == 0 ||
            next_fence_value == std::numeric_limits<std::uint64_t>::max()) {
            capture_enabled = false;
            return E_FAIL;
        }
        completion_unknown = true;
        const std::uint64_t value = next_fence_value;
        const HRESULT result = queue->Signal(producer_fence.Get(), value);
        if (FAILED(result)) {
            capture_enabled = false;
            return result;
        }
        completion_unknown = false;
        last_submitted_fence_value = value;
        ++next_fence_value;
        slot.capture_fence_value = value;
        D3D12HistoryCaptureTicket submitted_ticket{};
        submitted_ticket.serial = next_serial;
        submitted_ticket.fence_value = value;
        submitted_ticket.slot = source_index;
        submitted_ticket.source_index = source_index;
        pending_ticket = submitted_ticket;
        has_pending_capture = true;
        *output_ticket = submitted_ticket;
        return S_OK;
    }

    void cancel_consumer(const D3D12HistoryConsumerLease& lease) noexcept {
        if (lease.slot >= slots.size()) {
            return;
        }
        HistorySlot& slot = slots[lease.slot];
        if (matching_lease(lease, slot, lease.slot)) {
            slot.active_lease_serial = 0;
        }
    }

    // DCS Control (0232): keep_on_timeout (wait_for_idle_for_retry): a plain
    // time-out leaves capture on; any other failure turns it off, as always.
    [[nodiscard]] HRESULT wait_for_idle(bool keep_on_timeout = false) noexcept {
        if (completion_unknown) {
            capture_enabled = false;
            return HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE);
        }
        for (const HistorySlot& slot : slots) {
            if (slot.active_lease_serial != 0) {
                return HRESULT_FROM_WIN32(ERROR_BUSY);
            }
        }

        const auto disable = [&](HRESULT failure) noexcept {
            if (!keep_on_timeout || failure != HRESULT_FROM_WIN32(ERROR_TIMEOUT)) capture_enabled = false;
        };
        HRESULT result = wait_for_fence(producer_fence.Get(), last_submitted_fence_value);
        if (FAILED(result)) {
            disable(result);
            return result;
        }
        for (const HistorySlot& slot : slots) {
            result = wait_for_fence(slot.consumer_fence.Get(), slot.consumer_fence_value);
            if (SUCCEEDED(result)) { // DCS Control (0278)
                result = wait_for_fence(slot.hold_fence.Get(), slot.hold_fence_value);
            }
            if (FAILED(result)) {
                disable(result);
                return result;
            }
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT invalidate() noexcept {
        const HRESULT result = wait_for_idle();
        if (FAILED(result)) {
            return result;
        }
        for (HistorySlot& slot : slots) {
            slot.ticket = {};
            slot.valid = false;
            slot.capture_fence_value = 0;
            slot.active_lease_serial = 0;
            slot.consumer_fence.Reset();
            slot.consumer_fence_value = 0;
        }
        pending_ticket = {};
        has_pending_capture = false;
        next_slot = 0;
        return S_OK;
    }
};

D3D12SwapchainHistory::D3D12SwapchainHistory() noexcept = default;

D3D12SwapchainHistory::~D3D12SwapchainHistory() {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr && FAILED(impl_->wait_for_idle())) {
            // A producer command or consumer lease whose completion cannot be
            // proven must retain the entire COM graph. Releasing the private
            // slot or its allocator here could race the GPU.
            static_cast<void>(impl_.release());
        }
    } catch (...) {
        // Destruction must not let synchronization failures escape.
    }
}

HRESULT D3D12SwapchainHistory::initialize(
    ID3D12Device* device,
    ID3D12CommandQueue* queue,
    std::span<ID3D12Resource* const> source_images,
    D3D12_RESOURCE_STATES release_state,
    D3D12HistoryInitializationStage* failure_stage,
    bool simultaneous_slots) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        }
        auto candidate = std::make_unique<Impl>();
        const HRESULT result = candidate->initialize(
            device, queue, source_images, release_state, failure_stage, false, simultaneous_slots);
        if (FAILED(result)) {
            return result;
        }
        impl_ = std::move(candidate);
        return S_OK;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::initialize_in_place(
    ID3D12Device* device,
    ID3D12CommandQueue* queue,
    std::span<ID3D12Resource* const> source_images,
    D3D12_RESOURCE_STATES release_state,
    D3D12HistoryInitializationStage* failure_stage) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        }
        auto candidate = std::make_unique<Impl>();
        const HRESULT result = candidate->initialize(
            device, queue, source_images, release_state, failure_stage, true);
        if (FAILED(result)) {
            return result;
        }
        impl_ = std::move(candidate);
        return S_OK;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    } catch (...) {
        return E_FAIL;
    }
}

bool D3D12SwapchainHistory::in_place() const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->in_place;
    } catch (...) {
        return false;
    }
}

bool D3D12SwapchainHistory::source_leased(std::uint32_t source_index) const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->in_place &&
            source_index < impl_->slots.size() &&
            (impl_->slots[source_index].active_lease_serial != 0 ||
             impl_->slots[source_index].holds != 0 || impl_->slots[source_index].hold_readers != 0); // 0278
    } catch (...) {
        return true;
    }
}

// DCS Control (0278): see the header.
std::uint64_t D3D12SwapchainHistory::hold(const D3D12HistoryCaptureTicket& ticket) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr || ticket.serial == 0 || ticket.slot >= impl_->slots.size()) {
            return 0;
        }
        auto& slot = impl_->slots[ticket.slot];
        if (!slot.valid || !Impl::matching_ticket(slot.ticket, ticket)) {
            return 0;
        }
        ++slot.holds;
        return slot.hold_epoch;
    } catch (...) {
        return 0;
    }
}

bool D3D12SwapchainHistory::begin_hold_read(std::uint32_t index, std::uint64_t hold) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr || index >= impl_->slots.size() || hold == 0 ||
            impl_->slots[index].hold_epoch != hold) {
            return false;
        }
        ++impl_->slots[index].hold_readers;
        return true;
    } catch (...) {
        return false;
    }
}

void D3D12SwapchainHistory::end_hold(std::uint32_t index, std::uint64_t hold, bool reading,
    ID3D12Fence* completion_fence, std::uint64_t completion_value) noexcept {
    try {
        {
            std::scoped_lock lock(mutex_);
            if (impl_ == nullptr || index >= impl_->slots.size() || hold == 0) {
                return;
            }
            auto& slot = impl_->slots[index];
            if (reading) {
                if (completion_fence != nullptr && completion_value != 0) {
                    slot.hold_fence = completion_fence;
                    slot.hold_fence_value = completion_value;
                    if (impl_->in_place && impl_->read_retired_hook) {
                        try {
                            impl_->read_retired_hook(index, completion_fence, completion_value);
                        } catch (...) {
                        }
                    }
                }
                if (slot.hold_readers != 0) {
                    --slot.hold_readers;
                }
            }
            if (slot.hold_epoch == hold && slot.holds != 0) {
                --slot.holds;
            }
        }
        holds_changed_.notify_all();
    } catch (...) {
    }
}

bool D3D12SwapchainHistory::source_only_held(std::uint32_t source_index) const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && source_index < impl_->slots.size() &&
            impl_->slots[source_index].active_lease_serial == 0 &&
            (impl_->slots[source_index].holds != 0 || impl_->slots[source_index].hold_readers != 0);
    } catch (...) {
        return false;
    }
}

bool D3D12SwapchainHistory::wait_or_revoke_holds(
    std::uint32_t index, std::uint32_t timeout_ms, bool* revoked) noexcept {
    try {
        if (revoked != nullptr) {
            *revoked = false;
        }
        std::unique_lock lock(mutex_);
        if (impl_ == nullptr || index >= impl_->slots.size()) {
            return false;
        }
        const auto over = [&] { return impl_->slots[index].holds == 0 && impl_->slots[index].hold_readers == 0; };
        if (holds_changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), over)) {
            return true;
        }
        auto& slot = impl_->slots[index];
        if (slot.hold_readers != 0) {
            return false;
        }
        slot.holds = 0;
        ++slot.hold_epoch;
        if (revoked != nullptr) {
            *revoked = true;
        }
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<ID3D12Resource*> D3D12SwapchainHistory::slot_resources() const {
    std::scoped_lock lock(mutex_);
    std::vector<ID3D12Resource*> resources;
    if (impl_ != nullptr) {
        for (const auto& slot : impl_->slots) {
            resources.push_back(slot.resource.Get());
        }
    }
    return resources;
}

void D3D12SwapchainHistory::set_read_retired_hook(ReadRetiredHook hook) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->read_retired_hook = std::move(hook);
        }
    } catch (...) {
    }
}

HRESULT D3D12SwapchainHistory::capture(
    std::uint32_t source_index,
    D3D12HistoryCaptureTicket* ticket) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            if (ticket != nullptr) {
                *ticket = {};
            }
            return E_UNEXPECTED;
        }
        return impl_->capture(source_index, ticket);
    } catch (const std::bad_alloc&) {
        if (ticket != nullptr) {
            *ticket = {};
        }
        return E_OUTOFMEMORY;
    } catch (...) {
        if (ticket != nullptr) {
            *ticket = {};
        }
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::commit(
    const D3D12HistoryCaptureTicket& ticket) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? E_UNEXPECTED : impl_->commit(ticket);
    } catch (...) {
        return E_FAIL;
    }
}

void D3D12SwapchainHistory::discard(
    const D3D12HistoryCaptureTicket& ticket) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->discard(ticket);
        }
    } catch (...) {
        // Discard is a fail-safe cleanup path.
    }
}

HRESULT D3D12SwapchainHistory::acquire_consumer(
    const D3D12HistoryCaptureTicket& ticket,
    D3D12HistoryConsumerLease* lease,
    ID3D12Resource** resource,
    ID3D12Fence** producer_fence) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ == nullptr) {
            if (lease != nullptr) {
                *lease = {};
            }
            if (resource != nullptr) {
                *resource = nullptr;
            }
            if (producer_fence != nullptr) {
                *producer_fence = nullptr;
            }
            return E_UNEXPECTED;
        }
        return impl_->acquire_consumer(ticket, lease, resource, producer_fence);
    } catch (...) {
        if (lease != nullptr) {
            *lease = {};
        }
        if (resource != nullptr) {
            *resource = nullptr;
        }
        if (producer_fence != nullptr) {
            *producer_fence = nullptr;
        }
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::pending_consumer( // DCS Control (0264)
    const D3D12HistoryCaptureTicket& ticket,
    ID3D12Fence** fence,
    std::uint64_t* value) const noexcept {
    if (fence == nullptr || value == nullptr) {
        return E_POINTER;
    }
    *fence = nullptr;
    *value = 0;
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->pending_consumer(ticket, fence, value);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::retire_consumer(
    const D3D12HistoryConsumerLease& lease,
    ID3D12Fence* completion_fence,
    std::uint64_t completion_value) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr
                   ? E_UNEXPECTED
                   : impl_->retire_consumer(lease, completion_fence, completion_value);
    } catch (...) {
        return E_FAIL;
    }
}

void D3D12SwapchainHistory::cancel_consumer(
    const D3D12HistoryConsumerLease& lease) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        if (impl_ != nullptr) {
            impl_->cancel_consumer(lease);
        }
    } catch (...) {
        // Cancellation is valid only before GPU submission and must not throw.
    }
}

HRESULT D3D12SwapchainHistory::wait_for_idle() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->wait_for_idle();
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::wait_for_idle_for_retry() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->wait_for_idle(true);
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT D3D12SwapchainHistory::invalidate() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ == nullptr ? S_OK : impl_->invalidate();
    } catch (...) {
        return E_FAIL;
    }
}

bool D3D12SwapchainHistory::initialized() const noexcept {
    try {
        std::scoped_lock lock(mutex_);
        return impl_ != nullptr && impl_->capture_enabled;
    } catch (...) {
        return false;
    }
}

}  // namespace xrfg
