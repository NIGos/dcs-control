#pragma once
// DCS Control (2026-12-16): room for the D3D12 observer's hooks when Windows loads D3D12Core.dll among the heaps.
//
// MinHook puts each trampoline within 1 GB of the function it hooks (buffer.c MAX_MEMORY_RANGE). Windows normally maps
// DLLs at 00007FF0'00000000 and above, where there is always room. When something in the process already holds a part of
// the address it chose, it maps the DLL low instead, among the heaps. DCS fills that range while it loads, and a minute
// later MH_CreateHook has no room (MH_ERROR_MEMORY_ALLOC): no DLSS 5 and no transport worker for the whole session
// (start of 2026-12-16 13:31: D3D12Core.dll at 0000029A'E6730000, 401 tries, all failed).
//
// So when D3D12Core.dll is mapped low, two 64 KB blocks of address space (reserved, no memory) are kept near it at once
// and given back one at a time when MinHook has no room. The second one is for the case that another thread takes the
// first between its release and MinHook's own search: Windows fills the lowest free address first, so a hole among the
// heaps is a likely target. A normal address keeps nothing: a block up there could push another DLL low.
//
// on_loader runs in the loader's notification, under the loader lock: VirtualQuery, VirtualAlloc and VirtualFree only,
// no heap, no log, no other lock. The interception worker writes the log line (hooks.cpp).
#include <windows.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace cheeky::dcsvr {
inline constexpr std::uintptr_t dcs_usual_dll_floor = 0x00007FF000000000ULL;
inline constexpr std::uintptr_t dcs_minhook_reach = 0x40000000ULL;
inline constexpr std::uintptr_t dcs_near_block_bytes = 0x10000ULL; // the allocation granularity

class DcsNearBlocks {
    std::atomic<std::uintptr_t> image_{}; // the low D3D12Core.dll, 0 = none
    std::atomic<std::uintptr_t> image_bytes_{};
    std::array<std::atomic<void*>, 2> blocks_{};
    std::atomic<bool> unlogged_{};

    static bool free_block(std::atomic<void*>& block) noexcept {
        void* const held = block.exchange(nullptr, std::memory_order_acq_rel); // the loader and the installer may race
        return held && VirtualFree(held, 0U, MEM_RELEASE);
    }
    static bool names_d3d12core(const wchar_t* const name, const std::size_t characters) noexcept {
        constexpr wchar_t wanted[] = L"d3d12core.dll";
        if (!name || characters != std::size(wanted) - 1U) return false;
        for (std::size_t i{}; i < characters; ++i) {
            const wchar_t c = name[i] >= L'A' && name[i] <= L'Z' ? static_cast<wchar_t>(name[i] + 32) : name[i];
            if (c != wanted[i]) return false;
        }
        return true;
    }

public:
    // Keeps the blocks when [base, base + bytes) lies below the usual DLL range. True when it keeps at least one.
    bool keep(const void* const base, const std::uintptr_t bytes) noexcept {
        const auto image = reinterpret_cast<std::uintptr_t>(base);
        if (!image || image >= dcs_usual_dll_floor) return false;
        std::uintptr_t none{};
        if (!image_.compare_exchange_strong(none, image, std::memory_order_acq_rel)) return false;
        image_bytes_.store(bytes, std::memory_order_release);
        // In reach of every function of the image. Nearest first and below first, as MinHook searches.
        const auto end = image + bytes;
        const auto lowest = end > dcs_minhook_reach + dcs_near_block_bytes ? end - dcs_minhook_reach : dcs_near_block_bytes;
        const auto highest = image + dcs_minhook_reach - dcs_near_block_bytes;
        std::size_t kept{};
        MEMORY_BASIC_INFORMATION region{};
        const auto try_at = [&](const std::uintptr_t at) noexcept {
            void* const block = VirtualAlloc(reinterpret_cast<void*>(at), dcs_near_block_bytes, MEM_RESERVE, PAGE_NOACCESS);
            if (block) blocks_[kept++].store(block, std::memory_order_release);
        };
        for (auto at = image / dcs_near_block_bytes * dcs_near_block_bytes - dcs_near_block_bytes;
             kept < blocks_.size() && at >= lowest;) {
            if (!VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region))) break;
            if (region.State == MEM_FREE) try_at(at);
            else at = reinterpret_cast<std::uintptr_t>(region.AllocationBase);
            at -= dcs_near_block_bytes;
        }
        for (auto at = (end + dcs_near_block_bytes - 1U) / dcs_near_block_bytes * dcs_near_block_bytes;
             kept < blocks_.size() && at <= highest;) {
            if (!VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region))) break;
            if (region.State == MEM_FREE) {
                try_at(at);
                at += dcs_near_block_bytes;
            } else {
                at = (reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize + dcs_near_block_bytes - 1U) /
                    dcs_near_block_bytes * dcs_near_block_bytes;
            }
        }
        unlogged_.store(true, std::memory_order_release);
        return kept != 0U;
    }
    // The loader's notification: reason 1 = loaded, 2 = about to be unloaded (its range means nothing afterwards).
    void on_loader(const unsigned long reason, const wchar_t* const name, const std::size_t characters,
        const void* const base, const std::uintptr_t bytes) noexcept {
        if (!names_d3d12core(name, characters)) return;
        if (reason == 1U) keep(base, bytes);
        else if (reinterpret_cast<std::uintptr_t>(base) == image_.load(std::memory_order_acquire)) forget();
    }
    // D3D12Core.dll loaded before the notification was registered (start of the interception).
    void check_loaded() noexcept {
        HMODULE module{};
        if (!GetModuleHandleExW(0U, L"D3D12Core.dll", &module) || !module) return; // the reference: no unload meanwhile
        const auto* const at = reinterpret_cast<const std::byte*>(module);
        const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(at);
        keep(at, reinterpret_cast<const IMAGE_NT_HEADERS*>(at + dos->e_lfanew)->OptionalHeader.SizeOfImage);
        FreeLibrary(module);
    }
    void forget() noexcept {
        for (auto& block : blocks_) free_block(block);
        image_bytes_.store(0U, std::memory_order_release);
        image_.store(0U, std::memory_order_release);
    }
    bool contains(const void* const target) const noexcept {
        const auto image = image_.load(std::memory_order_acquire);
        return image && reinterpret_cast<std::uintptr_t>(target) - image < image_bytes_.load(std::memory_order_acquire);
    }
    unsigned held() const noexcept {
        unsigned count{};
        for (const auto& block : blocks_) count += block.load(std::memory_order_acquire) != nullptr ? 1U : 0U;
        return count;
    }
    // The hooks of `target`'s family are in: what is left is not needed (MinHook's own block has room for 60 hooks).
    void release_rest(const void* const target) noexcept {
        if (contains(target)) for (auto& block : blocks_) free_block(block);
    }
    // create() = one MH_CreateHook of target. No room: one kept block is given back and it is tried again, once per block.
    template<class Create> MH_STATUS create_hook(const void* const target, unsigned& released, Create&& create) noexcept {
        released = 0U;
        auto status = create();
        for (auto& block : blocks_) {
            if (status != MH_ERROR_MEMORY_ALLOC || !contains(target)) break;
            if (!free_block(block)) continue;
            ++released;
            status = create();
        }
        return status;
    }
    // Once per image kept: its address and the blocks held, for the log.
    bool take_log(void*& image, unsigned& blocks) noexcept {
        if (!unlogged_.exchange(false, std::memory_order_acq_rel)) return false;
        image = reinterpret_cast<void*>(image_.load(std::memory_order_acquire));
        blocks = held();
        return image != nullptr;
    }
};
inline DcsNearBlocks dcs_near_blocks;

// How long a failed observer installation waits before the next try. Without room near the target a retry can only work
// after DCS has given back a part of that range (a mission change), and each one makes a D3D12 queue, an allocator and a
// list and searches 2 GB of address space on the render thread: every 30 s instead of every second.
[[nodiscard]] constexpr std::uint64_t dcs_observer_retry_ms(const bool no_room) noexcept { return no_room ? 30000U : 1000U; }
}  // namespace cheeky::dcsvr
