#pragma once

// DCS Control (0180): where the layer's video memory goes (G3 of the 2026-12-07
// VRAM audit), and two residency levers (0181 lazy eviction, 0182 priority).
//
// 1. The allocation registry: `[diagnostics] vram_registry=1` with logging on
//    (a developer key; the app never writes it). Off, nothing here is made and
//    no call is wrapped: a creation site pays one relaxed load. On:
//    - every runtime swapchain the session makes goes through a wrapper of the
//      runtime's xrCreateSwapchain/xrDestroySwapchain (openxr_layer.cpp), which
//      counts its images' bytes (ID3D12Device::GetResourceAllocationInfo, the
//      size the device lays them out at) under the category its maker set
//      (Scope), and reads the process's local video memory (DXGI
//      QueryVideoMemoryInfo CurrentUsage) before and after the runtime's call:
//      their difference says what the runtime allocated beyond the images
//      (hidden copies), or what other threads did meanwhile (noise: the
//      parser takes the minimum over many);
//    - the creations whose resources the layer does not see one by one (a
//      synthesizer with its optical-flow contexts, the cockpit consumer, the
//      bridge's shared textures, the foveated composer) are bracketed the same
//      way and logged as measured deltas only;
//    - every `[diagnostics] vram_registry_interval_s` seconds (10, 1-3600) a
//      summary per category of what is live.
//    Records (bridge_flight_logger, op=vram_status, whose result=1 is the
//    one-second memory line of `[ofxr] diag_vram`):
//      result=20 a runtime swapchain made: dur_us= the runtime's call; a= the
//        category (bits 0-7, Category), role (8-15: 0 none, 1 periphery, 2
//        focus) and image count (16-31); b= the images' bytes; c= the
//        process's usage after minus before, bytes, as a signed 64-bit value.
//      result=21 one given back: a= category and role; b= its bytes; c= the
//        handle. DCS Control (0213): also one for each swapchain its session
//        still had at xrDestroySession (destroyed with the session, never by
//        xrDestroySwapchain): before, those stayed counted as live.
//      result=22 a bracketed creation: dur_us= its time; a= category and role;
//        b= 0; c= the measured delta as result=20's.
//      result=23 summary, one per category with anything live or ever made:
//        a= the category (0-7) and live swapchains (16-47); b= their bytes;
//        c= the measured deltas of everything made in the category since the
//        start (signed), bracketed creations included.
//      result=24 summary total: a= process usage MiB (0-31) and budget MiB
//        (32-63); b= every live counted byte; c= the summary's number.
//    Parser: tools\rig\vram_registry.py.
//
// 2. `[ofxr] lazy_runtime_evict_ms` (0 = off, the default; 100-600000): a lazy
//    runtime swapchain no frame has named for that long is Evicted
//    (ID3D12Device::Evict) instead of being given back after
//    lazy_runtime_reclaim_ms, and made resident again
//    (ID3D12Device3::EnqueueMakeResident, its fence waited on before the
//    runtime or a copy touches an image) when a frame names it again. Contents
//    are kept by Evict, so the image is the same. Records d3d11_bridge
//    result=16 (evicted: a= the swapchain, b= images, c= ms unused), 17 (made
//    resident: dur_us= until its fence, a= the swapchain, b= images; c= 0,
//    or 1 where a make-resident whose wait ran out was found passed later,
//    DCS Control 0213), 18 (a failure: a= the swapchain, b= the HRESULT, c=
//    1 Evict, 2 make resident, 3 its fence timed out): after one, eviction
//    is off for the session and the swapchain is given back as before (the
//    kill path). DCS Control (0213): one record 18 per failure: a runtime
//    swapchain whose make-resident failed is not made resident again (a
//    pending one's fence is polled, never enqueued again, never waited on
//    again); it is given back as soon as nothing holds it, and the next frame
//    naming its swapchain makes a new one (records 10, then 9).
//
// 3. `[ofxr] residency_priority=1` (off by default): the composed swapchain's
//    and the private rings' images get D3D12_RESIDENCY_PRIORITY_HIGH
//    (ID3D12Device1::SetResidencyPriority), so under budget pressure the video
//    memory manager demotes something else first. Nothing is freed and no
//    image changes. Logged as vram_status result=25 (a= images, b= the
//    HRESULT).

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xrfg/bridge_flight_logger.hpp"

namespace xrfg::vram {

enum class Category : std::uint32_t {
    // A runtime swapchain made for the application's own handle (no category
    // set: a menu or non-lazy swapchain passed through).
    app_swapchain = 0,
    // The foveated single layer's composed swapchain.
    composite = 1,
    // The private rings: current (the real frames) and synthetic outputs.
    ring_current = 2,
    ring_synthetic = 3,
    // A lazy bridged swapchain's runtime swapchain.
    lazy_runtime = 4,
    // The D3D11 bridge's shared textures (bracketed).
    bridge = 5,
    // A frame synthesizer: optical-flow surfaces and contexts, motion, masks
    // (bracketed).
    synthesizer = 6,
    // The cockpit mask / depth / motion / HUD consumer (bracketed).
    cockpit = 7,
    // The foveated composer (bracketed).
    composer = 8,
    other = 9,
};
inline constexpr std::size_t kCategories = 10;

[[nodiscard]] inline const char* category_name(Category category) noexcept {
    switch (category) {
    case Category::app_swapchain: return "app_swapchain";
    case Category::composite: return "composite";
    case Category::ring_current: return "ring_current";
    case Category::ring_synthetic: return "ring_synthetic";
    case Category::lazy_runtime: return "lazy_runtime";
    case Category::bridge: return "bridge";
    case Category::synthesizer: return "synthesizer";
    case Category::cockpit: return "cockpit";
    case Category::composer: return "composer";
    case Category::other: return "other";
    }
    return "other";
}

// Set by the flight logger's initialize from `[diagnostics] vram_registry`
// (logging on), cleared at its shutdown.
inline std::atomic<bool> g_registry{false};
inline std::atomic<std::uint32_t> g_interval_seconds{10};

[[nodiscard]] inline bool registry_on() noexcept {
    return g_registry.load(std::memory_order_relaxed);
}

// The category (and role) of the runtime swapchains this thread makes while
// a Scope lives. Without one: app_swapchain.
inline thread_local Category t_category = Category::app_swapchain;
inline thread_local std::uint32_t t_role = 0;

class Scope final {
public:
    Scope(Category category, std::uint32_t role = 0) noexcept
        : previous_category_(t_category), previous_role_(t_role) {
        t_category = category;
        t_role = role;
    }
    ~Scope() {
        t_category = previous_category_;
        t_role = previous_role_;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Category previous_category_;
    std::uint32_t previous_role_;
};

// The bytes the device lays `resource` out at (0 when unknown).
[[nodiscard]] inline std::uint64_t resource_bytes(ID3D12Resource* resource) noexcept {
    if (resource == nullptr) {
        return 0;
    }
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(resource->GetDevice(IID_PPV_ARGS(device.GetAddressOf()))) || !device) {
        return 0;
    }
    const D3D12_RESOURCE_DESC description = resource->GetDesc();
    const D3D12_RESOURCE_ALLOCATION_INFO info = device->GetResourceAllocationInfo(0, 1, &description);
    return info.SizeInBytes == UINT64_MAX ? 0 : info.SizeInBytes;
}

[[nodiscard]] inline std::uint64_t packed_category(Category category, std::uint32_t role) noexcept {
    return static_cast<std::uint64_t>(category) | (static_cast<std::uint64_t>(role & 0xffU) << 8U);
}

class Registry final {
public:
    // The adapter of `device`, for the process's usage. Once; later calls
    // with another device are ignored (one adapter per process here).
    void attach(ID3D12Device* device) noexcept {
        try {
            if (device == nullptr) {
                return;
            }
            std::scoped_lock lock(mutex_);
            if (adapter_) {
                return;
            }
            const LUID luid = device->GetAdapterLuid();
            Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
            if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf())))) {
                return;
            }
            factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(adapter_.GetAddressOf()));
        } catch (...) {
        }
    }
    // The process's local video memory in use (0 before attach).
    [[nodiscard]] std::uint64_t usage() noexcept {
        std::scoped_lock lock(mutex_);
        return usage_locked().CurrentUsage;
    }
    // `session`: the handle of the session the swapchain belongs to (0213).
    void add(std::uint64_t key, Category category, std::uint32_t role, std::uint32_t images,
        std::uint64_t bytes, std::int64_t measured, std::uint64_t duration_us, std::uint64_t session = 0) noexcept {
        try {
            {
                std::scoped_lock lock(mutex_);
                live_[key] = Entry{category, role, bytes, session};
                ++made_[index(category)];
                measured_[index(category)] += measured;
            }
            bridge_flight_logger().timed_event(BridgeFlightOperation::vram_status, 20, duration_us,
                packed_category(category, role) | (static_cast<std::uint64_t>(images & 0xffffU) << 16U), bytes,
                static_cast<std::uint64_t>(measured));
        } catch (...) {
        }
    }
    void remove(std::uint64_t key) noexcept {
        try {
            Entry entry{};
            {
                std::scoped_lock lock(mutex_);
                const auto found = live_.find(key);
                if (found == live_.end()) {
                    return;
                }
                entry = found->second;
                live_.erase(found);
            }
            bridge_flight_logger().event(
                BridgeFlightOperation::vram_status, 21, packed_category(entry.category, entry.role), entry.bytes, key);
        } catch (...) {
        }
    }
    // DCS Control (0213): a session destroyed: every swapchain of it still
    // live went with it (record 21 for each). How many.
    std::size_t remove_session(std::uint64_t session) noexcept {
        std::size_t removed = 0;
        try {
            std::vector<std::pair<std::uint64_t, Entry>> gone;
            {
                std::scoped_lock lock(mutex_);
                for (auto found = live_.begin(); found != live_.end();) {
                    if (found->second.session == session) {
                        gone.emplace_back(found->first, found->second);
                        found = live_.erase(found);
                    } else {
                        ++found;
                    }
                }
            }
            for (const auto& [key, entry] : gone) {
                bridge_flight_logger().event(BridgeFlightOperation::vram_status, 21,
                    packed_category(entry.category, entry.role), entry.bytes, key);
            }
            removed = gone.size();
        } catch (...) {
        }
        return removed;
    }
    void bracketed(Category category, std::uint32_t role, std::int64_t measured, std::uint64_t duration_us) noexcept {
        try {
            {
                std::scoped_lock lock(mutex_);
                ++made_[index(category)];
                measured_[index(category)] += measured;
            }
            bridge_flight_logger().timed_event(BridgeFlightOperation::vram_status, 22, duration_us,
                packed_category(category, role), 0, static_cast<std::uint64_t>(measured));
        } catch (...) {
        }
    }
    // The summary, when its interval has passed since the last one. Any thread.
    void maybe_summary() noexcept {
        try {
            const auto now = std::chrono::steady_clock::now();
            const auto interval = std::chrono::seconds(
                std::clamp<std::uint32_t>(g_interval_seconds.load(std::memory_order_relaxed), 1U, 3600U));
            std::array<std::uint64_t, kCategories> bytes{};
            std::array<std::uint64_t, kCategories> counts{};
            std::array<std::int64_t, kCategories> measured{};
            std::array<std::uint64_t, kCategories> made{};
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            std::uint64_t number = 0;
            {
                std::scoped_lock lock(mutex_);
                if (last_summary_ != std::chrono::steady_clock::time_point{} && now - last_summary_ < interval) {
                    return;
                }
                last_summary_ = now;
                number = ++summaries_;
                for (const auto& [key, entry] : live_) {
                    bytes[index(entry.category)] += entry.bytes;
                    ++counts[index(entry.category)];
                }
                measured = measured_;
                made = made_;
                info = usage_locked();
            }
            std::uint64_t total = 0;
            for (std::size_t category = 0; category < kCategories; ++category) {
                total += bytes[category];
                if (counts[category] == 0 && made[category] == 0) {
                    continue;
                }
                bridge_flight_logger().event(BridgeFlightOperation::vram_status, 23,
                    category | ((counts[category] & 0xffffffffULL) << 16U), bytes[category],
                    static_cast<std::uint64_t>(measured[category]));
            }
            const auto mib = [](std::uint64_t value) { return std::min<std::uint64_t>(value >> 20U, 0xffffffffULL); };
            bridge_flight_logger().event(BridgeFlightOperation::vram_status, 24,
                mib(info.CurrentUsage) | (mib(info.Budget) << 32U), total, number);
        } catch (...) {
        }
    }

private:
    struct Entry {
        Category category{};
        std::uint32_t role{};
        std::uint64_t bytes{};
        std::uint64_t session{}; // DCS Control (0213)
    };
    [[nodiscard]] static std::size_t index(Category category) noexcept {
        const auto value = static_cast<std::size_t>(category);
        return value < kCategories ? value : static_cast<std::size_t>(Category::other);
    }
    [[nodiscard]] DXGI_QUERY_VIDEO_MEMORY_INFO usage_locked() noexcept {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (adapter_) {
            static_cast<void>(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info));
        }
        return info;
    }
    std::mutex mutex_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    std::unordered_map<std::uint64_t, Entry> live_;
    std::array<std::int64_t, kCategories> measured_{};
    std::array<std::uint64_t, kCategories> made_{};
    std::chrono::steady_clock::time_point last_summary_{};
    std::uint64_t summaries_{};
};

[[nodiscard]] inline Registry& registry() noexcept {
    static Registry instance;
    return instance;
}

// A creation measured as a whole (registry on only): the process's usage
// before at construction, the delta logged at destruction (result=22).
class Bracket final {
public:
    Bracket(Category category, std::uint32_t role = 0) noexcept
        : on_(registry_on()), category_(category), role_(role) {
        if (on_) {
            started_ = std::chrono::steady_clock::now();
            before_ = registry().usage();
        }
    }
    ~Bracket() {
        if (!on_) {
            return;
        }
        const std::uint64_t after = registry().usage();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started_).count();
        registry().bracketed(category_, role_, static_cast<std::int64_t>(after) - static_cast<std::int64_t>(before_),
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, us)));
    }
    Bracket(const Bracket&) = delete;
    Bracket& operator=(const Bracket&) = delete;

private:
    bool on_;
    Category category_;
    std::uint32_t role_;
    std::chrono::steady_clock::time_point started_{};
    std::uint64_t before_{};
};

// ---------------------------------------------------------------------------
// The keys of items 2 and 3, read from the layer's ini like its other [ofxr]
// keys (implicit_layer.cpp).

// 0: off (the default). Otherwise 100-600000 ms; out of range is off.
[[nodiscard]] inline std::uint32_t read_lazy_runtime_evict_ms(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return 0;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        const UINT value = GetPrivateProfileIntW(L"ofxr", L"lazy_runtime_evict_ms", 0, ini_path.c_str());
        // The layer tests evict after 100 ms; a flight uses seconds.
        constexpr UINT kMinimum = 100;
        constexpr UINT kMaximum = 600000;
        return value < kMinimum || value > kMaximum ? 0U : static_cast<std::uint32_t>(value);
    } catch (...) {
        return 0;
    }
}

[[nodiscard]] inline bool read_residency_priority(const std::filesystem::path& module_directory) noexcept {
    try {
        if (module_directory.empty()) {
            return false;
        }
        const auto ini_path = module_directory / L"ofxr_bridge.ini";
        return GetPrivateProfileIntW(L"ofxr", L"residency_priority", 0, ini_path.c_str()) != 0;
    } catch (...) {
        return false;
    }
}

// Item 3: high residency priority on `resources` (all on `device`). Logged
// once per call as vram_status result=25.
inline void raise_residency_priority(ID3D12Device* device, std::span<ID3D12Resource* const> resources) noexcept {
    try {
        if (device == nullptr || resources.empty()) {
            return;
        }
        Microsoft::WRL::ComPtr<ID3D12Device1> device1;
        HRESULT result = device->QueryInterface(IID_PPV_ARGS(device1.GetAddressOf()));
        if (SUCCEEDED(result)) {
            std::array<ID3D12Pageable*, 16> objects{};
            std::array<D3D12_RESIDENCY_PRIORITY, 16> priorities{};
            const std::size_t count = std::min(resources.size(), objects.size());
            for (std::size_t i = 0; i < count; ++i) {
                objects[i] = resources[i];
                priorities[i] = D3D12_RESIDENCY_PRIORITY_HIGH;
            }
            result = device1->SetResidencyPriority(static_cast<UINT>(count), objects.data(), priorities.data());
        }
        bridge_flight_logger().event(BridgeFlightOperation::vram_status, 25, resources.size(),
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(result)), 0);
    } catch (...) {
    }
}

} // namespace xrfg::vram
