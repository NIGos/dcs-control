// DCS Control (0156): the copy GPU timers (copy_gpu_timer.hpp) on a WARP
// D3D12 device: a timed copy lands in the ledger once its fence passed (time,
// count, bytes), not before; take empties the kind; a refused bracket counts
// as missed only while timing is on; a cancelled bracket frees its pair;
// pairs run out and come back; byte sizes of whole resources and boxes.
// Review fixes: a recorded pair is never taken back for being old (L1); pairs
// armed on a dropped list's value are freed unread (L2); a take never mixes
// two adds (L3); a bracket armed without its end is freed unread.

#include "xrfg/copy_gpu_timer.hpp"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <atomic>

using Microsoft::WRL::ComPtr;

namespace {

int g_failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

void require(HRESULT result, const char* what) {
    if (FAILED(result)) {
        std::fprintf(stderr, "FATAL: %s (0x%08lx)\n", what, static_cast<unsigned long>(result));
        std::exit(2);
    }
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> source;
    ComPtr<ID3D12Resource> destination;
    std::uint64_t value = 0;
    HANDLE event = nullptr;
};

ComPtr<ID3D12Resource> make_texture(ID3D12Device* device, UINT width, UINT height) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = width;
    description.Height = height;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    ComPtr<ID3D12Resource> texture;
    require(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())),
        "CreateCommittedResource");
    return texture;
}

Gpu make_gpu() {
    Gpu gpu;
    ComPtr<IDXGIFactory4> factory;
    require(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())), "CreateDXGIFactory1");
    ComPtr<IDXGIAdapter> adapter;
    require(factory->EnumWarpAdapter(IID_PPV_ARGS(adapter.GetAddressOf())), "EnumWarpAdapter");
    require(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                IID_PPV_ARGS(gpu.device.GetAddressOf())),
        "D3D12CreateDevice(WARP)");
    D3D12_COMMAND_QUEUE_DESC queue{};
    queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    require(gpu.device->CreateCommandQueue(&queue, IID_PPV_ARGS(gpu.queue.GetAddressOf())),
        "CreateCommandQueue");
    require(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(gpu.allocator.GetAddressOf())),
        "CreateCommandAllocator");
    require(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                gpu.allocator.Get(), nullptr, IID_PPV_ARGS(gpu.list.GetAddressOf())),
        "CreateCommandList");
    require(gpu.list->Close(), "Close");
    require(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                IID_PPV_ARGS(gpu.fence.GetAddressOf())),
        "CreateFence");
    gpu.source = make_texture(gpu.device.Get(), 1024, 512);
    gpu.destination = make_texture(gpu.device.Get(), 1024, 512);
    gpu.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return gpu;
}

// Records one copy of `gpu.source`, bracketed when `timer` gives a pair,
// submits it unless `submit` is false, and returns the bracket's token.
std::uint32_t record_copy(Gpu& gpu, xrfg::CopyGpuTimer& timer, bool submit = true) {
    require(gpu.allocator->Reset(), "allocator Reset");
    require(gpu.list->Reset(gpu.allocator.Get(), nullptr), "list Reset");
    const std::uint32_t token = timer.begin(gpu.list.Get());
    gpu.list->CopyResource(gpu.destination.Get(), gpu.source.Get());
    timer.end(gpu.list.Get(), token);
    require(gpu.list->Close(), "Close");
    if (submit) {
        ID3D12CommandList* lists[] = {gpu.list.Get()};
        gpu.queue->ExecuteCommandLists(1, lists);
        require(gpu.queue->Signal(gpu.fence.Get(), ++gpu.value), "Signal");
    }
    return token;
}

void wait_idle(Gpu& gpu) {
    require(gpu.fence->SetEventOnCompletion(gpu.value, gpu.event), "SetEventOnCompletion");
    WaitForSingleObject(gpu.event, 10000);
}

void drain_ledger() {
    for (std::size_t kind = 0; kind < xrfg::kCopyGpuKinds; ++kind) {
        (void)xrfg::g_copy_gpu_ledger.take(static_cast<xrfg::CopyGpuKind>(kind));
    }
}

void test_bytes(Gpu& gpu) {
    check(xrfg::copy_gpu_bytes(gpu.device.Get(), gpu.source.Get()) == 1024ULL * 512ULL * 4ULL,
        "whole texture bytes = width x height x 4");
    D3D12_BOX box{10, 20, 0, 110, 70, 1};
    check(xrfg::copy_gpu_box_bytes(gpu.device.Get(), gpu.source.Get(), box) == 100ULL * 50ULL * 4ULL,
        "box bytes = box width x height x 4");
    check(xrfg::copy_gpu_bytes(nullptr, gpu.source.Get()) == 0, "no device: 0 bytes");
}

void test_timed_copy(Gpu& gpu) {
    xrfg::g_copy_gpu_timing.store(true);
    drain_ledger();
    xrfg::CopyGpuTimer timer;
    check(timer.initialize(gpu.device.Get(), gpu.queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 4),
        "timer initializes on a DIRECT queue");
    check(timer.ready(), "timer ready");
    const std::uint64_t bytes = xrfg::copy_gpu_bytes(gpu.device.Get(), gpu.source.Get());
    const std::uint32_t token = record_copy(gpu, timer);
    check(token != xrfg::CopyGpuTimer::kNone, "a pair for the first copy");
    timer.arm(token, xrfg::CopyGpuKind::current, bytes, gpu.fence.Get(), gpu.value);
    check(timer.test_armed() == 1, "one pair armed");
    wait_idle(gpu);
    timer.harvest();
    check(timer.test_armed() == 0, "harvest frees the pair once its fence passed");
    const auto current = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::current);
    check(current.count == 1, "one current copy in the ledger");
    check(current.bytes == bytes, "its bytes");
    check(current.nanoseconds >= 0, "a non-negative time");
    check(current.missed == 0, "nothing missed");
    const auto again = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::current);
    check(again.count == 0 && again.bytes == 0 && again.nanoseconds == 0,
        "take empties the kind");
    const auto other = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::bridge);
    check(other.count == 0, "other kinds untouched");

    // Armed on a value the fence has not reached: not harvested.
    const std::uint32_t pending = record_copy(gpu, timer);
    timer.arm(pending, xrfg::CopyGpuKind::repeat, 1, gpu.fence.Get(), gpu.value + 1000);
    wait_idle(gpu);
    timer.harvest();
    check(timer.test_armed() == 1, "a pair whose fence has not passed stays armed");
    check(xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::repeat).count == 0,
        "and is not in the ledger");
    require(gpu.queue->Signal(gpu.fence.Get(), gpu.value + 1000), "Signal ahead");
    gpu.value += 1000;
    wait_idle(gpu);
    timer.harvest();
    check(xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::repeat).count == 1,
        "harvested once the fence passed");
}

void test_misses_and_reuse(Gpu& gpu) {
    xrfg::g_copy_gpu_timing.store(true);
    drain_ledger();
    xrfg::CopyGpuTimer timer;
    check(timer.initialize(gpu.device.Get(), gpu.queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 2),
        "two-pair timer");
    // Two pairs armed on a far value: the third copy has no pair.
    const std::uint64_t far_value = gpu.value + 100;
    for (int copy = 0; copy < 2; ++copy) {
        const std::uint32_t token = record_copy(gpu, timer);
        check(token != xrfg::CopyGpuTimer::kNone, "a pair while pairs are free");
        timer.arm(token, xrfg::CopyGpuKind::prime, 8, gpu.fence.Get(), far_value);
    }
    const std::uint32_t third = record_copy(gpu, timer);
    check(third == xrfg::CopyGpuTimer::kNone, "no pair while both are in flight");
    timer.arm(third, xrfg::CopyGpuKind::prime, 8, gpu.fence.Get(), gpu.value);
    wait_idle(gpu);
    auto prime = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::prime);
    check(prime.missed == 1 && prime.count == 0, "the untimed copy counts as missed");
    // Fence reaches the far value: begin harvests and finds a pair again.
    require(gpu.queue->Signal(gpu.fence.Get(), far_value), "Signal far_value");
    gpu.value = far_value;
    wait_idle(gpu);
    const std::uint32_t fourth = record_copy(gpu, timer);
    check(fourth != xrfg::CopyGpuTimer::kNone, "pairs come back once their fence passed");
    timer.arm(fourth, xrfg::CopyGpuKind::prime, 8, gpu.fence.Get(), gpu.value);
    wait_idle(gpu);
    timer.harvest();
    prime = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::prime);
    check(prime.count == 3 && prime.bytes == 24 && prime.missed == 0,
        "the two far copies and the fourth are in the ledger");

    // A cancelled bracket frees its pair at once.
    const std::uint32_t dropped = record_copy(gpu, timer, false);
    check(dropped != xrfg::CopyGpuTimer::kNone, "a pair for the dropped list");
    timer.cancel(dropped);
    const std::uint32_t a = record_copy(gpu, timer, false);
    const std::uint32_t b = record_copy(gpu, timer, false);
    check(a != xrfg::CopyGpuTimer::kNone && b != xrfg::CopyGpuTimer::kNone,
        "both pairs free after the cancel");
    timer.cancel(a);
    timer.cancel(b);
    // Armed without a fence: the pair is dropped, nothing counted.
    const std::uint32_t no_fence = record_copy(gpu, timer);
    timer.arm(no_fence, xrfg::CopyGpuKind::hud, 8, nullptr, 0);
    check(timer.test_armed() == 0, "no fence: not armed");
    wait_idle(gpu);
}

// L1: a bracket recorded into a list still waiting for its submission keeps
// its pair however many brackets come after it.
void test_recorded_kept(Gpu& gpu) {
    xrfg::g_copy_gpu_timing.store(true);
    drain_ledger();
    xrfg::CopyGpuTimer timer;
    check(timer.initialize(gpu.device.Get(), gpu.queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 2),
        "two-pair timer (recorded kept)");
    const std::uint32_t late = record_copy(gpu, timer, false);
    check(late != xrfg::CopyGpuTimer::kNone && timer.test_recorded() == 1, "a late bracket recorded");
    for (int copy = 0; copy < 40; ++copy) {
        const std::uint32_t token = record_copy(gpu, timer);
        check(token != xrfg::CopyGpuTimer::kNone && token != late, "later copies use the other pair");
        timer.arm(token, xrfg::CopyGpuKind::current, 8, gpu.fence.Get(), gpu.value);
        wait_idle(gpu);
    }
    check(timer.test_recorded() == 1, "the late bracket still holds its pair after 40 more");
    // Both pairs busy (one late, one in flight): no third.
    const std::uint32_t busy = record_copy(gpu, timer);
    timer.arm(busy, xrfg::CopyGpuKind::current, 8, gpu.fence.Get(), gpu.value + 100);
    wait_idle(gpu);
    check(record_copy(gpu, timer, false) == xrfg::CopyGpuTimer::kNone,
        "no pair taken from the late bracket");
    require(gpu.queue->Signal(gpu.fence.Get(), gpu.value + 100), "Signal +100");
    gpu.value += 100;
    wait_idle(gpu);
    timer.cancel(late);
    check(timer.test_recorded() == 0, "cancel frees the late bracket");
    timer.harvest();
    check(xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::current).count == 41,
        "the 41 submitted copies in the ledger");

    // A bracket armed without its end (a failure between the two): freed
    // unread, nothing counted.
    require(gpu.allocator->Reset(), "allocator Reset");
    require(gpu.list->Reset(gpu.allocator.Get(), nullptr), "list Reset");
    const std::uint32_t open = timer.begin(gpu.list.Get());
    require(gpu.list->Close(), "Close");
    ID3D12CommandList* lists[] = {gpu.list.Get()};
    gpu.queue->ExecuteCommandLists(1, lists);
    require(gpu.queue->Signal(gpu.fence.Get(), ++gpu.value), "Signal");
    timer.arm(open, xrfg::CopyGpuKind::hud, 8, gpu.fence.Get(), gpu.value);
    check(timer.test_armed() == 0 && timer.test_recorded() == 0, "no end: freed, not armed");
    wait_idle(gpu);
    timer.harvest();
    const auto hud = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::hud);
    check(hud.count == 0 && hud.missed == 0, "no end: nothing in the ledger");
}

// L2: pairs armed on the value of a list that is then dropped are freed
// unread, even once later work moves the fence past that value.
void test_drop_armed(Gpu& gpu) {
    xrfg::g_copy_gpu_timing.store(true);
    drain_ledger();
    xrfg::CopyGpuTimer timer;
    check(timer.initialize(gpu.device.Get(), gpu.queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, 2),
        "two-pair timer (drop)");
    // A timed copy first, so pair 0's readback holds real (now stale) ticks:
    // read again, they would count as a copy.
    const std::uint32_t warm = record_copy(gpu, timer);
    timer.arm(warm, xrfg::CopyGpuKind::current, 8, gpu.fence.Get(), gpu.value);
    wait_idle(gpu);
    timer.harvest();
    drain_ledger();
    // `a` (pair 0 again) in a list that is never submitted, armed on a value
    // meant for it; `b` submitted and armed on its own value.
    const std::uint64_t dropped_value = gpu.value + 50;
    const std::uint32_t a = record_copy(gpu, timer, false);
    check(a == warm, "the dropped bracket reuses the warmed pair");
    timer.arm(a, xrfg::CopyGpuKind::current, 8, gpu.fence.Get(), dropped_value);
    const std::uint32_t b = record_copy(gpu, timer);
    timer.arm(b, xrfg::CopyGpuKind::current, 8, gpu.fence.Get(), gpu.value);
    wait_idle(gpu);
    check(timer.test_armed() == 2, "two armed");
    check(timer.drop_armed(nullptr, dropped_value) == 0, "another fence: nothing freed");
    check(timer.drop_armed(gpu.fence.Get(), dropped_value) == 1, "the dropped value's pair freed");
    check(timer.test_armed() == 1, "the other value's pair stays armed");
    // Later work moves the fence past the dropped value.
    require(gpu.queue->Signal(gpu.fence.Get(), dropped_value), "Signal past");
    gpu.value = dropped_value;
    wait_idle(gpu);
    timer.harvest();
    check(xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::current).count == 1,
        "only the kept pair reaches the ledger");
    check(record_copy(gpu, timer, false) != xrfg::CopyGpuTimer::kNone &&
            record_copy(gpu, timer, false) != xrfg::CopyGpuTimer::kNone,
        "both pairs free again");
}

// L3: a take is one whole record: time and bytes always match the count.
void test_ledger_whole_records() {
    xrfg::g_copy_gpu_timing.store(true);
    drain_ledger();
    std::atomic<bool> stop{false};
    const auto adder = [&] {
        while (!stop.load(std::memory_order_relaxed)) {
            xrfg::g_copy_gpu_ledger.add(xrfg::CopyGpuKind::mask, 1000, 10);
        }
    };
    std::thread first(adder);
    std::thread second(adder);
    std::uint64_t total = 0;
    bool whole = true;
    for (int take = 0; take < 200000; ++take) {
        const auto totals = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::mask);
        whole = whole && totals.nanoseconds == static_cast<std::int64_t>(totals.count) * 1000 &&
            totals.bytes == totals.count * 10;
        total += totals.count;
    }
    stop.store(true);
    first.join();
    second.join();
    check(whole, "every take is a whole record (time and bytes match its count)");
    check(total > 0, "the adders ran");
    drain_ledger();
}

void test_off(Gpu& gpu) {
    xrfg::g_copy_gpu_timing.store(false);
    drain_ledger();
    xrfg::CopyGpuTimer unready;
    check(!unready.ready(), "a timer never initialized is not ready");
    const std::uint32_t token = record_copy(gpu, unready);
    check(token == xrfg::CopyGpuTimer::kNone, "an unready timer gives no pair");
    unready.arm(token, xrfg::CopyGpuKind::bridge, 8, gpu.fence.Get(), gpu.value);
    wait_idle(gpu);
    check(!xrfg::copy_gpu_timing(), "timing off");
    check(xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::bridge).missed == 0,
        "timing off: an untimed copy is not counted");
    check(!unready.initialize(nullptr, gpu.queue.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT),
        "no device: initialize refused");
}

void test_copy_queue(Gpu& gpu) {
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ComPtr<ID3D12CommandQueue> copy_queue;
    require(gpu.device->CreateCommandQueue(&description, IID_PPV_ARGS(copy_queue.GetAddressOf())),
        "CreateCommandQueue(COPY)");
    D3D12_FEATURE_DATA_D3D12_OPTIONS3 options{};
    const bool supported = SUCCEEDED(gpu.device->CheckFeatureSupport(
                               D3D12_FEATURE_D3D12_OPTIONS3, &options, sizeof(options))) &&
        options.CopyQueueTimestampQueriesSupported;
    xrfg::CopyGpuTimer timer;
    check(timer.initialize(gpu.device.Get(), copy_queue.Get(), D3D12_COMMAND_LIST_TYPE_COPY) ==
            static_cast<bool>(supported),
        "a COPY queue timer exactly when the device times copy queues");
    std::printf("copy queue timestamps %s on this adapter\n", supported ? "supported" : "not supported");
}

} // namespace

int main() {
    Gpu gpu = make_gpu();
    test_bytes(gpu);
    test_timed_copy(gpu);
    test_misses_and_reuse(gpu);
    test_recorded_kept(gpu);
    test_drop_armed(gpu);
    test_ledger_whole_records();
    test_off(gpu);
    test_copy_queue(gpu);
    xrfg::g_copy_gpu_timing.store(false);
    CloseHandle(gpu.event);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d copy GPU timer check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("copy GPU timer tests passed\n");
    return 0;
}
