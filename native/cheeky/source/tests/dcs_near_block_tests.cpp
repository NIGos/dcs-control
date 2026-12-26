// DCS Control: room for our hooks when D3D12Core.dll or a DLSS DLL is mapped low (src/dcs_near_block.hpp). The DLSS hooks
// themselves, in the real runtime: tests/dcs_low_ngx_test.inc.
// Own process per mode (hooks and mappings are process-wide), in CheekyNrObserverTests:
//   --near-block        MinHook itself on code whose whole reach is taken; normal address, unload, names, a lost race,
//                       several low DLLs at once, the memory map
//   --near-block-low    Windows maps D3D12Core.dll low (its usual address is taken), kept by the loader notification, the
//                       real observer on a WARP device with everything else in reach taken
//   --near-block-none   the same without the kept blocks: no hook, one log line, tried again only after 30 s
// The last two end with 77 (skipped) when Windows maps the DLL at a usual address all the same.
#include "dcs_near_block.hpp"
#include "graphics_observer.hpp"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

extern std::vector<std::string> dcs_test_log; // the trace lines (nr_observer_tests.cpp)
namespace {
using namespace cheeky::dcsvr;
using Microsoft::WRL::ComPtr;
constexpr std::uintptr_t grain = dcs_near_block_bytes, gigabyte = dcs_minhook_reach;
void require(const bool ok, const char* const text) { if (!ok) throw std::runtime_error(text); }
void check(const HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("Near-block fixture failed"); }

// Every free place in [from, to) reserved, as DCS's heaps do; given back by the destructor.
struct Taken {
    std::vector<void*> regions;
    void take(const std::uintptr_t from, const std::uintptr_t to) {
        MEMORY_BASIC_INFORMATION region{};
        for (auto at = from / grain * grain; at < to;) {
            require(VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region)) != 0U, "VirtualQuery");
            const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
            const auto end = next < to ? next : to;
            const auto start = (at + grain - 1U) / grain * grain;
            if (region.State == MEM_FREE && end > start)
                if (void* const held = VirtualAlloc(reinterpret_cast<void*>(start), end - start, MEM_RESERVE, PAGE_NOACCESS))
                    regions.push_back(held);
            at = (next + grain - 1U) / grain * grain;
        }
    }
    void clear() { for (void* region : regions) VirtualFree(region, 0U, MEM_RELEASE); regions.clear(); }
    ~Taken() { clear(); }
};
bool is_free(const void* const at) {
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(at, &region, sizeof(region)) && region.State == MEM_FREE;
}
int detour(int value) { return value + 1; }

// Five functions on a page among the heaps, with 1.2 GB of address space on both sides that nothing else uses.
struct Code {
    std::byte* base{};
    Code() {
        const auto span = 12U * gigabyte / 5U;
        void* const area = VirtualAlloc(nullptr, span, MEM_RESERVE, PAGE_NOACCESS);
        require(area != nullptr, "Address space for the fixture");
        const auto middle = (reinterpret_cast<std::uintptr_t>(area) + span / 2U) / grain * grain;
        VirtualFree(area, 0U, MEM_RELEASE);
        base = static_cast<std::byte*>(VirtualAlloc(reinterpret_cast<void*>(middle), grain, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        require(base != nullptr, "Code page");
        constexpr unsigned char body[] = {0x48,0x89,0x5C,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x8B,0xC1, 0xC3};
        for (unsigned i{}; i < 5U; ++i) std::memcpy(target(i), body, sizeof(body));
        require(reinterpret_cast<std::uintptr_t>(base) < dcs_usual_dll_floor, "The code page lies among the heaps");
    }
    ~Code() { VirtualFree(base, 0U, MEM_RELEASE); }
    void* target(const unsigned i) const { return base + i * 256U; }
    std::uintptr_t at() const { return reinterpret_cast<std::uintptr_t>(base); }
};
unsigned install_five(const Code& code, DcsNearBlocks& blocks, unsigned& released, MH_STATUS& last) {
    unsigned hooked{};
    released = 0U;
    for (unsigned i{}; i < 5U; ++i) {
        unsigned now{};
        void* trampoline{};
        last = blocks.create_hook(code.target(i), now, [&]() noexcept {
            return MH_CreateHook(code.target(i), reinterpret_cast<void*>(&detour), &trampoline);
        });
        hooked += last == MH_OK ? 1U : 0U;
        released += now;
    }
    for (unsigned i{}; i < 5U; ++i) MH_RemoveHook(code.target(i));
    return hooked;
}

int run_blocks() {
    require(MH_Initialize() == MH_OK, "MinHook");
    constexpr wchar_t name[] = L"D3D12Core.dll";
    constexpr std::size_t letters = std::size(name) - 1U;
    unsigned released{};
    MH_STATUS last{};
    { // The fault: everything in reach taken, no block kept.
        Code code; Taken heaps; DcsNearBlocks blocks;
        heaps.take(code.at() - 11U * gigabyte / 10U, code.at() + 11U * gigabyte / 10U);
        require(install_five(code, blocks, released, last) == 0U && last == MH_ERROR_MEMORY_ALLOC, "Without a block no hook fits");
    }
    { // The fix: kept at load, given back when MinHook has no room. One block holds all five.
        Code code; Taken heaps; DcsNearBlocks blocks;
        blocks.on_loader(1U, name, letters, code.base, grain);
        require(blocks.held() == 2U, "Two blocks kept for a low image");
        const char* dll{}; void* image{}; unsigned count{};
        require(blocks.take_log(dll, image, count) && dll == dcs_d3d12core && image == code.base && count == 2U, "One line for a kept image");
        require(!blocks.take_log(dll, image, count), "... and only one");
        heaps.take(code.at() - 11U * gigabyte / 10U, code.at() + 11U * gigabyte / 10U);
        require(install_five(code, blocks, released, last) == 5U && released == 1U && blocks.held() == 1U, "Five hooks from one block");
        blocks.release_rest(&released);
        require(blocks.held() == 1U, "Another family's success keeps the spare block");
        blocks.release_rest(code.target(0));
        require(blocks.held() == 0U, "The spare block goes back once the hooks are in");
    }
    { // Room in reach: MinHook finds it and the blocks stay.
        Code code; DcsNearBlocks blocks;
        require(blocks.keep(code.base, grain, dcs_d3d12core), "Kept");
        require(install_five(code, blocks, released, last) == 5U && released == 0U && blocks.held() == 2U, "Nothing released without need");
        blocks.forget();
    }
    { // Another thread takes the first block between its release and MinHook's search: the second one serves.
        Code code; Taken heaps, thief; DcsNearBlocks blocks;
        blocks.keep(code.base, grain, dcs_d3d12core);
        heaps.take(code.at() - 11U * gigabyte / 10U, code.at() + 11U * gigabyte / 10U);
        const auto steal = [&](const unsigned rounds) {
            unsigned tries{}, now{};
            void* trampoline{};
            const auto status = blocks.create_hook(code.target(0), now, [&]() noexcept {
                if (tries && tries <= rounds) thief.take(code.at() - gigabyte, code.at() + gigabyte);
                ++tries;
                return MH_CreateHook(code.target(0), reinterpret_cast<void*>(&detour), &trampoline);
            });
            released = now;
            return status;
        };
        require(steal(1U) == MH_OK && released == 2U, "The second block serves when the first is taken");
        MH_RemoveHook(code.target(0));
        blocks.forget(); heaps.clear(); thief.clear();
        blocks.keep(code.base, grain, dcs_d3d12core);
        heaps.take(code.at() - 11U * gigabyte / 10U, code.at() + 11U * gigabyte / 10U);
        require(steal(2U) == MH_ERROR_MEMORY_ALLOC && released == 2U && blocks.held() == 0U, "Both taken: an honest failure");
    }
    { // Normal address: nothing is kept.
        DcsNearBlocks blocks;
        const auto* const usual = GetModuleHandleW(L"kernel32.dll");
        blocks.on_loader(1U, name, letters, usual, 0x300000U);
        const char* dll{}; void* image{}; unsigned count{};
        require(blocks.held() == 0U && !blocks.contains(usual) && !blocks.take_log(dll, image, count), "A usual address keeps nothing");
    }
    { // Names, unload, and the loader's rules around a second image.
        Code code, other; DcsNearBlocks blocks;
        blocks.on_loader(1U, L"D3D12.dll", 9U, code.base, grain);
        blocks.on_loader(1U, L"D3D12Core.dll.x", 15U, code.base, grain);
        blocks.on_loader(1U, nullptr, 0U, code.base, grain);
        blocks.on_loader(1U, L"nvngx.dll", 9U, code.base, grain);
        blocks.on_loader(1U, L"nvngx_dlss.bin", 14U, code.base, grain);
        require(blocks.held() == 0U, "Only the DLLs we hook");
        blocks.on_loader(1U, L"d3d12core.DLL", letters, code.base, grain);
        require(blocks.held() == 2U, "The name in any case");
        blocks.on_loader(2U, name, letters, other.base, grain);
        require(blocks.held() == 2U, "Another image's unload changes nothing");
        require(!is_free(code.base - grain) && !is_free(code.base - 2U * grain), "The nearest places below are the kept ones");
        blocks.on_loader(2U, name, letters, code.base, grain);
        require(blocks.held() == 0U && !blocks.contains(code.base), "Unload gives both back");
        require(is_free(code.base - grain) && is_free(code.base - 2U * grain), "... to Windows");
        blocks.on_loader(1U, name, letters, other.base, grain);
        require(blocks.held() == 2U && blocks.contains(other.base), "A later load is kept again");
        blocks.forget();
    }
    { // The DLSS DLLs, also low at the same time as D3D12Core.dll: each has its own blocks, log line and unload.
        Code core, dlss; Taken heaps; DcsNearBlocks blocks;
        const char* dll{}; void* image{}; unsigned count{};
        const auto loader = [&](const unsigned long reason, const std::wstring& file, const Code& code) {
            blocks.on_loader(reason, file.c_str(), file.size(), code.base, grain);
        };
        for (const wchar_t* const file : {L"_nvngx.dll", L"nvngx_dlss.dll", L"NVNGX_DLSSD.dll", L"nvngx_dlssnr.dll"}) {
            loader(1U, file, core);
            require(blocks.held() == 2U && blocks.take_log(dll, image, count) && image == core.base, "A low DLSS DLL is kept");
            loader(2U, file, core);
            require(blocks.held() == 0U, "... until its unload");
        }
        require(!blocks.take_map(), "A low DLSS DLL asks for no memory map");
        loader(1U, L"D3D12Core.dll", core);
        loader(1U, L"_nvngx.dll", dlss);
        loader(1U, L"_nvngx.dll", dlss);
        require(blocks.held() == 4U, "Two blocks for each image, once");
        require(blocks.take_map() && !blocks.take_map(), "One memory map");
        unsigned lines{};
        while (blocks.take_log(dll, image, count)) ++lines;
        require(lines == 2U, "One line for each image");
        blocks.release_rest(core.target(0));
        require(blocks.held() == 2U, "The observer's success gives back its own blocks only");
        heaps.take(core.at() - 11U * gigabyte / 10U, core.at() + 11U * gigabyte / 10U);
        heaps.take(dlss.at() - 11U * gigabyte / 10U, dlss.at() + 11U * gigabyte / 10U);
        require(install_five(dlss, blocks, released, last) == 5U && released == 1U, "The DLSS hooks fit");
        loader(2U, L"_nvngx.dll", dlss);
        require(blocks.held() == 0U && !blocks.contains(dlss.base) && blocks.contains(core.base), "Its unload forgets it alone");
        loader(2U, L"D3D12Core.dll", core);
        loader(1U, L"D3D12Core.dll", core);
        require(!blocks.take_map(), "One memory map per session");
        blocks.forget();
    }
    { // The memory map: from end to end without a gap, allocations with their sizes, a DLL by its name.
        Code code;
        void* const held = VirtualAlloc(code.base - 3U * grain, grain, MEM_RESERVE, PAGE_NOACCESS);
        require(held && VirtualAlloc(held, 0x2000U, MEM_COMMIT, PAGE_READWRITE), "A private block below the code");
        std::vector<DcsMemoryPiece> pieces;
        const auto add = [&](const DcsMemoryPiece& piece) { pieces.push_back(piece); };
        dcs_memory_map(code.at() - 4U * grain, code.at() + grain / 2U, add);
        require(pieces.size() == 4U && pieces[0].from == code.at() - 4U * grain && pieces[3].to == code.at() + grain / 2U, "Four pieces");
        for (std::size_t i{1U}; i < pieces.size(); ++i) require(pieces[i].from == pieces[i - 1U].to, "No gap");
        require(!pieces[0].allocation && pieces[1].allocation == held && !pieces[2].allocation && pieces[3].allocation == code.base, "Free and held");
        require(pieces[1].committed == 0x2000U && pieces[1].type == MEM_PRIVATE && pieces[1].protect == PAGE_NOACCESS, "Size and protection");
        require(pieces[0].kind() == std::string("free") && pieces[1].kind() == std::string("private"), "Kinds");
        VirtualFree(held, 0U, MEM_RELEASE);
        pieces.clear();
        const auto kernel = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"kernel32.dll"));
        dcs_memory_map(kernel + 0x1000U, kernel + 0x20000U, add);
        require(pieces.size() == 1U && pieces[0].kind() == std::string("DLL") && _wcsicmp(pieces[0].file, L"kernel32.dll") == 0, "A DLL by its name");
    }
    static_assert(dcs_observer_retry_ms(false) == 1000U && dcs_observer_retry_ms(true) == 30000U);
    MH_Uninitialize();
    std::cout << "PASS near block: 0 of 5 hooks without, 5 of 5 with\n";
    return 0;
}

struct LoaderString { USHORT length, maximum_length; const wchar_t* buffer; };
struct LoaderData { ULONG flags; const LoaderString* full_name; const LoaderString* base_name; void* base; ULONG bytes; };
VOID NTAPI loader_notification(const ULONG reason, const LoaderData* const data, void*) {
    dcs_near_blocks.on_loader(reason, data->base_name->buffer, data->base_name->length / sizeof(wchar_t), data->base, data->bytes);
}
unsigned lines_with(const char* const text) {
    unsigned count{};
    for (const auto& line : dcs_test_log) count += line.find(text) != std::string::npos ? 1U : 0U;
    return count;
}

int run_observer(const bool keep) {
    using namespace cheeky::foveated_dlss;
    // The address Windows uses for D3D12Core.dll, then taken: the next load goes among the heaps.
    wchar_t path[MAX_PATH]{};
    require(GetSystemDirectoryW(path, MAX_PATH) != 0U, "System folder");
    const auto file = std::wstring(path) + L"\\D3D12Core.dll";
    if (GetModuleHandleW(L"D3D12Core.dll")) { std::cout << "SKIP: D3D12Core.dll is loaded already\n"; return 77; }
    const auto first = LoadLibraryW(file.c_str());
    if (!first) { std::cout << "SKIP: no D3D12Core.dll in the system folder\n"; return 77; }
    void* const usual = first;
    FreeLibrary(first);
    void* const blocker = VirtualAlloc(usual, grain, MEM_RESERVE, PAGE_NOACCESS);
    if (!blocker) { std::cout << "SKIP: the usual address is still in use\n"; return 77; }
    if (keep) {
        using Register = LONG (NTAPI*)(ULONG, VOID (NTAPI*)(ULONG, const LoaderData*, void*), void*, void**);
        void* cookie{};
        const auto add = reinterpret_cast<Register>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification")));
        require(add && add(0U, &loader_notification, nullptr, &cookie) >= 0, "Loader notification");
    }
    const auto again = LoadLibraryW(file.c_str());
    require(again != nullptr, "D3D12Core.dll loads again");
    if (reinterpret_cast<std::uintptr_t>(again) >= dcs_usual_dll_floor) { std::cout << "SKIP: Windows found another usual address\n"; return 77; }
    require(dcs_near_blocks.held() == (keep ? 2U : 0U), "The notification keeps two blocks, under the loader lock");
    if (keep) { // Unload and load through the loader itself; then the DLL that was there before the notification.
        FreeLibrary(again);
        require(dcs_near_blocks.held() == 0U, "The loader's unload gives them back");
        require(reinterpret_cast<std::uintptr_t>(LoadLibraryW(file.c_str())) < dcs_usual_dll_floor && dcs_near_blocks.held() == 2U, "Kept again");
        DcsNearBlocks late;
        late.check_loaded();
        require(late.held() == 2U && late.contains(GetModuleHandleW(L"D3D12Core.dll")), "Already loaded at our start: kept as well");
        late.forget();
    }
    ComPtr<IDXGIFactory4> factory; check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    ComPtr<IDXGIAdapter> warp; check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
    ComPtr<ID3D12Device> device; check(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    D3D12_COMMAND_QUEUE_DESC desc{};
    ComPtr<ID3D12CommandQueue> queue; check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12CommandAllocator> allocator; check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;
    check(device->CreateCommandList(0U, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    check(list->Close());
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"D3D12Core.dll"));
    const auto execute = reinterpret_cast<std::uintptr_t>((*reinterpret_cast<void***>(queue.Get()))[10]);
    require(image && image < dcs_usual_dll_floor && execute - image < 0x1000000U, "The device runs on the low D3D12Core.dll");
    Taken heaps;
    heaps.take(image - 11U * gigabyte / 10U, image + 11U * gigabyte / 10U);
    ID3D12CommandList* const lists[] = {list.Get()};
    if (keep) {
        require(ensure_native_observer(list.Get()), "The observer installs in a kept block");
        require(dcs_near_blocks.held() == 0U, "Nothing stays reserved");
        require(lines_with("observer family ready methods=5") == 1U && lines_with("kept address block") == 1U, "The log says so");
        const auto before = native_observer_status().submissions;
        queue->ExecuteCommandLists(1U, lists);
        require(native_observer_status().submissions == before + 1U, "The hooks run");
    } else {
        for (unsigned i{}; i < 50U; ++i) require(!ensure_native_observer(list.Get()), "No room, no observer");
        require(lines_with("method 1 of 5 (ExecuteCommandLists)") == 1U && lines_with("MH_ERROR_MEMORY_ALLOC") == 1U, "One line with the status");
        require(!initialize_native_observer(device.Get(), queue.Get()) && lines_with("MH_ERROR_MEMORY_ALLOC") == 1U, "The same failure is not logged again");
        heaps.clear();
        Sleep(1100U);
        require(!ensure_native_observer(list.Get()), "Not tried again after a second");
        require(initialize_native_observer(device.Get(), queue.Get()), "With room again the next try works");
        require(lines_with("installed after 2 failed tries") == 1U, "The recovery is logged");
    }
    std::cout << "PASS observer on a low D3D12Core.dll " << (keep ? "with" : "without") << " kept blocks\n";
    return 0;
}
}

int run_dcs_near_block_tests(const char* mode) {
    try {
        if (std::strcmp(mode, "--near-block") == 0) return run_blocks();
        return run_observer(std::strcmp(mode, "--near-block-low") == 0);
    } catch (const std::exception& error) {
        for (const auto& line : dcs_test_log) std::cerr << "  " << line << '\n';
        std::cerr << "FAIL near block: " << error.what() << '\n';
        return 1;
    }
}
