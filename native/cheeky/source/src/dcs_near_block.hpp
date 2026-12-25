#pragma once
// DCS Control (2026-12-16): room for our hooks when Windows loads a DLL we hook among the heaps: D3D12Core.dll (the D3D12
// observer), _nvngx.dll and nvngx_dlss*.dll (the DLSS hooks).
//
// MinHook puts each trampoline within 1 GB of the function it hooks (buffer.c MAX_MEMORY_RANGE). Windows normally maps
// DLLs at 00007FF0'00000000 and above, where there is always room. When something in the process already holds a part of
// the address it chose, it maps the DLL low instead, among the heaps. DCS fills that range while it loads, and a minute
// later MH_CreateHook has no room (MH_ERROR_MEMORY_ALLOC): no DLSS 5 and no transport worker for the whole session
// (start of 2026-12-16 13:31: D3D12Core.dll at 0000029A'E6730000, 401 tries, all failed).
//
// _nvngx.dll was seen low too (14:44 of the same day, 000001CA'13200000), that time with room left.
//
// So when one of these DLLs is mapped low, two 64 KB blocks of address space (reserved, no memory) are kept near it at once
// and given back one at a time when MinHook has no room. The second one is for the case that another thread takes the
// first between its release and MinHook's own search: Windows fills the lowest free address first, so a hole among the
// heaps is a likely target. A normal address keeps nothing: a block up there could push another DLL low.
//
// on_loader runs in the loader's notification, under the loader lock: VirtualQuery, VirtualAlloc and VirtualFree only,
// no heap, no log, no other lock. The interception worker writes the log line (hooks.cpp).
#include <windows.h>
#include <MinHook.h>
#include <Psapi.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <string_view>

namespace cheeky::dcsvr {
inline constexpr std::uintptr_t dcs_usual_dll_floor = 0x00007FF000000000ULL;
inline constexpr std::uintptr_t dcs_minhook_reach = 0x40000000ULL;
inline constexpr std::uintptr_t dcs_near_block_bytes = 0x10000ULL; // the allocation granularity

inline constexpr char dcs_d3d12core[] = "D3D12Core.dll";
// The DLLs whose hooks need room, by file name in any case: their name for the log (a constant), nullptr for any other.
[[nodiscard]] inline const char* dcs_hooked_dll(const wchar_t* const name, const std::size_t characters) noexcept {
    wchar_t lower[32]{};
    if (!name || !characters || characters > std::size(lower)) return nullptr;
    for (std::size_t i{}; i < characters; ++i)
        lower[i] = name[i] >= L'A' && name[i] <= L'Z' ? static_cast<wchar_t>(name[i] + 32) : name[i];
    const std::wstring_view file(lower, characters);
    if (file == L"d3d12core.dll") return dcs_d3d12core;
    if (file == L"_nvngx.dll") return "_nvngx.dll";
    if (file == L"nvngx_dlss.dll") return "nvngx_dlss.dll";
    return file.starts_with(L"nvngx_dlss") && file.ends_with(L".dll") ? "nvngx_dlss*.dll" : nullptr;
}

// One low image and the blocks kept near it.
class DcsNearImage {
    std::atomic<std::uintptr_t> image_{}; // 0 = none
    std::atomic<const char*> name_{}; // a constant of dcs_hooked_dll
    std::atomic<std::uintptr_t> image_bytes_{};
    std::array<std::atomic<void*>, 2> blocks_{};
    std::atomic<bool> unlogged_{};

    static bool free_block(std::atomic<void*>& block) noexcept {
        void* const held = block.exchange(nullptr, std::memory_order_acq_rel); // the loader and the installer may race
        return held && VirtualFree(held, 0U, MEM_RELEASE);
    }

public:
    // Keeps the blocks near the low image [base, base + bytes). False when this one is in use for another image.
    bool keep(const void* const base, const std::uintptr_t bytes, const char* const name) noexcept {
        const auto image = reinterpret_cast<std::uintptr_t>(base);
        std::uintptr_t none{};
        if (!image_.compare_exchange_strong(none, image, std::memory_order_acq_rel)) return false;
        name_.store(name, std::memory_order_release);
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
        return true;
    }
    bool is(const void* const base) const noexcept {
        return base && reinterpret_cast<std::uintptr_t>(base) == image_.load(std::memory_order_acquire);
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
    void release_blocks() noexcept { for (auto& block : blocks_) free_block(block); }
    // One block given back and create() tried again, while there is no room and a block is left.
    template<class Create> void retry(MH_STATUS& status, unsigned& released, Create&& create) noexcept {
        for (auto& block : blocks_) {
            if (status != MH_ERROR_MEMORY_ALLOC) return;
            if (!free_block(block)) continue;
            ++released;
            status = create();
        }
    }
    bool take_log(const char*& name, void*& image, unsigned& blocks) noexcept {
        if (!unlogged_.exchange(false, std::memory_order_acq_rel)) return false;
        name = name_.load(std::memory_order_acquire);
        image = reinterpret_cast<void*>(image_.load(std::memory_order_acquire));
        blocks = held();
        return name && image;
    }
};

// Every low image at once. Beyond eight nothing is kept (D3D12Core.dll comes first; DCS loads four of these DLLs).
class DcsNearBlocks {
    std::array<DcsNearImage, 8> images_{};
    enum : unsigned { map_never, map_due, map_taken };
    std::atomic<unsigned> map_{map_never};

public:
    // Keeps two blocks when the image lies below the usual DLL range. False when it keeps nothing.
    bool keep(const void* const base, const std::uintptr_t bytes, const char* const name) noexcept {
        const auto image = reinterpret_cast<std::uintptr_t>(base);
        if (!image || image >= dcs_usual_dll_floor) return false;
        if (name == dcs_d3d12core) {
            unsigned never = map_never;
            map_.compare_exchange_strong(never, map_due, std::memory_order_acq_rel);
        }
        for (const auto& slot : images_) if (slot.is(base)) return false; // seen already
        for (auto& slot : images_) if (slot.keep(base, bytes, name)) return true;
        return false;
    }
    // The loader's notification: reason 1 = loaded, 2 = about to be unloaded (its range means nothing afterwards).
    void on_loader(const unsigned long reason, const wchar_t* const name, const std::size_t characters,
        const void* const base, const std::uintptr_t bytes) noexcept {
        const char* const known = dcs_hooked_dll(name, characters);
        if (!known) return;
        if (reason == 1U) keep(base, bytes, known);
        else for (auto& slot : images_) if (slot.is(base)) slot.forget();
    }
    // The DLLs loaded before the notification was registered (start of the interception).
    void check_loaded() noexcept {
        for (const wchar_t* const file : {L"D3D12Core.dll", L"_nvngx.dll", L"nvngx_dlss.dll", L"nvngx_dlssd.dll"}) {
            HMODULE module{};
            if (!GetModuleHandleExW(0U, file, &module) || !module) continue; // the reference: no unload meanwhile
            const auto* const at = reinterpret_cast<const std::byte*>(module);
            const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(at);
            keep(at, reinterpret_cast<const IMAGE_NT_HEADERS*>(at + dos->e_lfanew)->OptionalHeader.SizeOfImage,
                dcs_hooked_dll(file, std::wcslen(file)));
            FreeLibrary(module);
        }
    }
    void forget() noexcept { for (auto& slot : images_) slot.forget(); }
    bool contains(const void* const target) const noexcept {
        for (const auto& slot : images_) if (slot.contains(target)) return true;
        return false;
    }
    unsigned held() const noexcept {
        unsigned count{};
        for (const auto& slot : images_) count += slot.held();
        return count;
    }
    // Every hook of target's image is in: what is left near it is not needed (MinHook's own block has room for 60 hooks).
    // The DLSS hooks have no such moment (they come DLL by DLL, with every rescan): theirs stay until the unload, 64 KB
    // of address space each and no memory.
    void release_rest(const void* const target) noexcept {
        for (auto& slot : images_) if (slot.contains(target)) slot.release_blocks();
    }
    // create() = one MH_CreateHook of target. No room: one block kept near target's image is given back and it is tried
    // again, once per block.
    template<class Create> MH_STATUS create_hook(const void* const target, unsigned& released, Create&& create) noexcept {
        released = 0U;
        auto status = create();
        for (auto& slot : images_) {
            if (status != MH_ERROR_MEMORY_ALLOC) break;
            if (slot.contains(target)) slot.retry(status, released, create);
        }
        return status;
    }
    // Once per image kept: its name, address and the blocks held, for the log. False when nothing is left to log.
    bool take_log(const char*& name, void*& image, unsigned& blocks) noexcept {
        for (auto& slot : images_) if (slot.take_log(name, image, blocks)) return true;
        return false;
    }
    // Once per session, after D3D12Core.dll was mapped low: time to log what lies below our runtime (dcs_memory_map).
    bool take_map() noexcept {
        unsigned due = map_due;
        return map_.compare_exchange_strong(due, map_taken, std::memory_order_acq_rel);
    }
};
inline DcsNearBlocks dcs_near_blocks;

// What [from, to) holds, one call per allocation or free stretch, lowest first. VirtualQuery and file names only: no
// memory is read. Windows places D3D12Core.dll just below our runtime; when it maps it low, something there was in the
// way, and the log otherwise names DLLs only. Not for the loader's notification.
struct DcsMemoryPiece {
    std::uintptr_t from{}, to{}, committed{};
    const void* allocation{}; // its start, which may lie below `from`; nullptr = free
    unsigned long type{}, protect{}; // MEM_IMAGE / MEM_MAPPED / MEM_PRIVATE and the protection asked for at first
    wchar_t file[64]{}; // the file's name without its folder, when it has one
    [[nodiscard]] const char* kind() const noexcept {
        return !allocation ? "free" : type == MEM_IMAGE ? "DLL" : type == MEM_MAPPED ? "mapped" : "private";
    }
};
template<class Each> void dcs_memory_map(const std::uintptr_t from, const std::uintptr_t to, Each&& each) noexcept {
    DcsMemoryPiece piece{};
    const auto finish = [&]() noexcept {
        if (piece.to == piece.from) return;
        if (piece.type == MEM_IMAGE || piece.type == MEM_MAPPED) {
            wchar_t path[MAX_PATH]{};
            const auto length = K32GetMappedFileNameW(GetCurrentProcess(), reinterpret_cast<void*>(piece.from), path, MAX_PATH);
            const std::wstring_view full(path, length);
            const auto name = full.substr(full.find_last_of(L'\\') + 1U); // npos + 1 = 0
            name.copy(piece.file, std::size(piece.file) - 1U);
        }
        each(static_cast<const DcsMemoryPiece&>(piece));
    };
    MEMORY_BASIC_INFORMATION region{};
    for (auto at = from; at < to;) {
        if (!VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region))) break;
        const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
        const auto end = next < to ? next : to;
        const void* const allocation = region.State == MEM_FREE ? nullptr : region.AllocationBase;
        if (piece.to == piece.from || allocation != piece.allocation) {
            finish();
            piece = {};
            piece.from = at;
            piece.allocation = allocation;
            if (allocation) { piece.type = region.Type; piece.protect = region.AllocationProtect; }
        }
        piece.to = end;
        if (region.State == MEM_COMMIT) piece.committed += end - at;
        at = end;
    }
    finish();
}

// How long a failed observer installation waits before the next try. Without room near the target a retry can only work
// after DCS has given back a part of that range (a mission change), and each one makes a D3D12 queue, an allocator and a
// list and searches 2 GB of address space on the render thread: every 30 s instead of every second.
[[nodiscard]] constexpr std::uint64_t dcs_observer_retry_ms(const bool no_room) noexcept { return no_room ? 30000U : 1000U; }
}  // namespace cheeky::dcsvr
