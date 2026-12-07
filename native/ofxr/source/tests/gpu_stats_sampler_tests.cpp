// DCS VR Control (0007): the GPU statistics sampler against the machine's own
// GPU - the OS scheduler's running-time counters and DXGI's memory figures,
// which a fake cannot stand in for. A light load of this process's own (a
// few clears a frame) must read as busy time per frame, the adapter must read
// at least as loaded as the process on it, and the memory figures must be
// there. Skipped, not failed, on a machine without a hardware D3D12 adapter.
#include "xrfg/gpu_stats_sampler.hpp"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <algorithm> // DCS Control (0153)

using Microsoft::WRL::ComPtr;

namespace {

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main() {
    try {
        ComPtr<IDXGIFactory6> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) {
            std::cout << "SKIP: no DXGI factory\n";
            return 0;
        }
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapterByGpuPreference(
                0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(adapter.GetAddressOf())))) {
            std::cout << "SKIP: no adapter\n";
            return 0;
        }
        DXGI_ADAPTER_DESC1 description{};
        adapter->GetDesc1(&description);
        ComPtr<ID3D12Device> device;
        if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                IID_PPV_ARGS(device.GetAddressOf())))) {
            std::cout << "SKIP: no hardware D3D12 adapter\n";
            return 0;
        }
        D3D12_COMMAND_QUEUE_DESC queue_description{};
        queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> queue;
        require(SUCCEEDED(device->CreateCommandQueue(&queue_description, IID_PPV_ARGS(queue.GetAddressOf()))), "queue");
        D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
        heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap_description.NumDescriptors = 1;
        ComPtr<ID3D12DescriptorHeap> heap;
        require(SUCCEEDED(device->CreateDescriptorHeap(&heap_description, IID_PPV_ARGS(heap.GetAddressOf()))), "heap");
        D3D12_HEAP_PROPERTIES heap_properties{};
        heap_properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC texture{};
        texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texture.Width = 2048;
        texture.Height = 2048;
        texture.DepthOrArraySize = 1;
        texture.MipLevels = 1;
        texture.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        texture.SampleDesc.Count = 1;
        texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> target;
        require(SUCCEEDED(device->CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &texture,
            D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(target.GetAddressOf()))), "target");
        device->CreateRenderTargetView(target.Get(), nullptr, heap->GetCPUDescriptorHandleForHeapStart());
        ComPtr<ID3D12CommandAllocator> allocator;
        require(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(allocator.GetAddressOf()))), "allocator");
        ComPtr<ID3D12GraphicsCommandList> list;
        require(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(list.GetAddressOf()))), "list");
        for (int clear = 0; clear < 24; ++clear) {
            const float colour[4]{0.1f * static_cast<float>(clear % 7), 0.2f, 0.3f, 1.0f};
            list->ClearRenderTargetView(heap->GetCPUDescriptorHandleForHeapStart(), colour, 0, nullptr);
        }
        require(SUCCEEDED(list->Close()), "close");
        ComPtr<ID3D12Fence> fence;
        require(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()))), "fence");
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(event != nullptr, "event");

        std::atomic<std::uint64_t> frames{0};
        xrfg::GpuStatsSampler sampler(device->GetAdapterLuid(), true, true, &frames);
        // About 1.5 s of 90 "frames" a second, each a small GPU job.
        std::uint64_t value = 0;
        const auto started = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - started < std::chrono::milliseconds(1500)) {
            ID3D12CommandList* lists[] = {list.Get()};
            queue->ExecuteCommandLists(1, lists);
            require(SUCCEEDED(queue->Signal(fence.Get(), ++value)), "signal");
            if (SUCCEEDED(fence->SetEventOnCompletion(value, event))) {
                WaitForSingleObject(event, 1000);
            }
            frames.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(11));
        }
        const auto snapshot = sampler.snapshot();
        CloseHandle(event);
        require(snapshot.busy.valid, "no busy reading from the scheduler counters");
        require(snapshot.busy.per_frame > 0, "no busy time per frame: " + std::to_string(snapshot.busy.per_frame));
        require(snapshot.busy.process_load > 0.0 && snapshot.busy.process_load <= 1.0,
            "process load out of range: " + std::to_string(snapshot.busy.process_load));
        require(snapshot.busy.adapter_load >= snapshot.busy.process_load && snapshot.busy.adapter_load <= 1.5,
            "adapter load: " + std::to_string(snapshot.busy.adapter_load));
        require(snapshot.vram.known && snapshot.vram.budget > 0 && snapshot.vram.process_usage > 0,
            "process VRAM figures");
        require(snapshot.vram.adapter_total >= (1ULL << 30), "adapter dedicated memory");
        require(snapshot.vram.adapter_used == 0 || snapshot.vram.adapter_used >= snapshot.vram.process_usage / 2,
            "adapter-wide resident memory");
        // DCS Control (0095): memory turned on and off while the sampler runs
        // (busy time only at first, as the layer makes it without diag_vram).
        {
            std::atomic<std::uint64_t> live_frames{0};
            xrfg::GpuStatsSampler live(device->GetAdapterLuid(), true, false, &live_frames);
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            require(!live.snapshot().vram.known, "0095: no memory reading without diag_vram");
            live.set_sample_vram(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!live.snapshot().vram.known && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            require(live.snapshot().vram.known, "0095: memory sampled once turned on live");
            live.set_sample_vram(false);
        }
        // DCS Control (0153): memory read only while a consumer reads it, and
        // every consumer's freshness kept. A sampler made as the layer makes
        // it with diag_vram on but no consumer (logging off, panel hidden):
        // busy time on its 250 ms schedule, no memory reading at all. A
        // consumer appears: the thread is woken, the first reading lands at
        // once, and from then on the reading the consumers take is never
        // older than one memory interval (plus scheduling slack) and the busy
        // reading never older than one busy interval: 0148's gate (bracket
        // only when the busy reading is older than kSecond - kGpuBracketLead
        // = 500 ms) never opens a bracket. The consumer goes: no more memory
        // readings, busy time unchanged.
        {
            std::atomic<std::uint64_t> demand_frames{0};
            std::atomic<bool> rendering{true};
            // Frames for the busy reading's per_frame, as the layer counts them.
            std::thread frames_thread([&] {
                while (rendering.load()) {
                    demand_frames.fetch_add(1);
                    std::this_thread::sleep_for(std::chrono::milliseconds(11));
                }
            });
            const auto steady = [] {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
            };
            constexpr std::int64_t kSlackMs = 250;
            require(xrfg::gpu_stats_vram_wanted(true, true, false) &&
                        xrfg::gpu_stats_vram_wanted(true, false, true) &&
                        !xrfg::gpu_stats_vram_wanted(true, false, false) &&
                        !xrfg::gpu_stats_vram_wanted(false, true, true),
                "0153: the consumer rule");
            xrfg::GpuStatsSampler demand(
                device->GetAdapterLuid(), true,
                xrfg::gpu_stats_vram_wanted(true, false, false), &demand_frames);
            std::this_thread::sleep_for(std::chrono::milliseconds(1300));
            auto quiet = demand.snapshot();
            require(quiet.vram_samples == 0 && !quiet.vram.known && quiet.vram_at == 0,
                "0153: memory read with no consumer");
            require(quiet.busy.valid, "0153: busy time not sampled while memory is off");
            require(!xrfg::gpu_stats_vram_for_panel(quiet, steady()).known,
                "0153: the panel was given a reading that does not exist");
            // A consumer: the panel is shown.
            const auto asked = std::chrono::steady_clock::now();
            demand.set_sample_vram(xrfg::gpu_stats_vram_wanted(true, false, true));
            while (demand.snapshot().vram_samples == 0 &&
                   std::chrono::steady_clock::now() - asked < std::chrono::seconds(3)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto first_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - asked).count();
            require(demand.snapshot().vram_samples >= 1, "0153: no memory reading once wanted");
            // Every 10 ms for 3 s, as the layer's consumers read it.
            std::int64_t worst_vram_ms = 0;
            std::int64_t worst_busy_ms = 0;
            bool bracket_opened = false;
            bool panel_stale = false;
            const auto watch = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - watch < std::chrono::seconds(3)) {
                const auto now = steady();
                const auto reading = demand.snapshot();
                worst_vram_ms = std::max<std::int64_t>(worst_vram_ms, (now - reading.vram_at) / 1'000'000);
                worst_busy_ms = std::max<std::int64_t>(worst_busy_ms, (now - reading.busy.at) / 1'000'000);
                bracket_opened |= xrfg::latency::frame_gpu_bracket_wanted(true, reading.busy, now);
                panel_stale |= !xrfg::gpu_stats_vram_for_panel(reading, now).known;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            require(worst_vram_ms <= xrfg::GpuStatsSampler::kVramIntervalMs + kSlackMs,
                "0153: memory reading older than its interval: " + std::to_string(worst_vram_ms) + " ms");
            require(worst_busy_ms <= xrfg::GpuStatsSampler::kBusyIntervalMs + kSlackMs,
                "0153: busy reading older than its interval: " + std::to_string(worst_busy_ms) + " ms");
            require(!bracket_opened, "0153: the 0148 gate would have opened a GPU bracket");
            require(!panel_stale, "0153: the panel lost its reading while it was wanted");
            // The consumer goes.
            demand.set_sample_vram(xrfg::gpu_stats_vram_wanted(true, false, false));
            std::this_thread::sleep_for(std::chrono::milliseconds(
                xrfg::GpuStatsSampler::kVramIntervalMs + kSlackMs));
            const auto stopped = demand.snapshot().vram_samples;
            std::this_thread::sleep_for(std::chrono::milliseconds(1200));
            const auto after = demand.snapshot();
            require(after.vram_samples == stopped, "0153: memory still read with no consumer");
            require(steady() - after.busy.at <=
                        (xrfg::GpuStatsSampler::kBusyIntervalMs + kSlackMs) * 1'000'000,
                "0153: busy time stopped with memory");
            require(!xrfg::gpu_stats_vram_for_panel(after, steady()).known,
                "0153: a reading over 1 s old was given to the panel as current");
            rendering.store(false);
            frames_thread.join();
            std::cout << "0153: no memory reading without a consumer; first reading " << first_ms
                      << " ms after one appeared; worst age memory " << worst_vram_ms << " ms, busy "
                      << worst_busy_ms << " ms; no 0148 bracket\n";
        }
        std::cout << "GPU statistics sampler passed: busy " << snapshot.busy.per_frame / 1000
                  << " us/frame, process " << snapshot.busy.process_load * 100.0 << "%, adapter "
                  << snapshot.busy.adapter_load * 100.0 << "%, VRAM app "
                  << (snapshot.vram.process_usage >> 20) << " MB of budget " << (snapshot.vram.budget >> 20)
                  << " MB, adapter " << (snapshot.vram.adapter_used >> 20) << " / "
                  << (snapshot.vram.adapter_total >> 20) << " MB\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
