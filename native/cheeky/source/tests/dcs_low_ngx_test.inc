// DCS Control: the DLSS hooks when Windows maps nvngx_dlss.dll among the heaps (src/dcs_near_block.hpp), in the real
// runtime: its loader notification keeps the blocks, its worker installs the hooks after every other place in reach was
// taken. D3D12Core.dll is low too: the worker logs the memory below the runtime, once. Ends with 77 (skipped) when Windows
// maps a DLL at a usual address all the same.
int test_low_ngx(const wchar_t* runtime_path, const wchar_t* fixture_path) {
    constexpr std::uintptr_t grain = 0x10000U, gigabyte = 0x40000000U, usual_floor = 0x00007FF000000000U;
    const auto directory = fs::absolute(fs::path(runtime_path)).parent_path() /
        (L"low-ngx-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(directory);
    std::ofstream(directory / "settings.ini") << "[CheekyFoveatedDLSS]\nEnabled=0\n";
    const auto file = directory / L"nvngx_dlss.dll", core = directory / L"D3D12Core.dll";
    fs::copy_file(fixture_path, file);
    wchar_t system[MAX_PATH]{};
    require(GetSystemDirectoryW(system, MAX_PATH) != 0U, "system folder");
    if (!fs::exists(fs::path(system) / L"D3D12Core.dll")) { std::puts("SKIP: no D3D12Core.dll in the system folder"); return 77; }
    fs::copy_file(fs::path(system) / L"D3D12Core.dll", core);
    // The address Windows uses for the file, then taken: the next load goes among the heaps. An open image section keeps
    // that address for the file, as another program that has the DLL loaded does.
    const auto take_usual = [](const fs::path& dll) {
        const auto first = LoadLibraryW(dll.c_str());
        require(first != nullptr, "load the DLL");
        const HANDLE open = CreateFileW(dll.c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0U, nullptr);
        require(open != INVALID_HANDLE_VALUE && CreateFileMappingW(open, nullptr, PAGE_EXECUTE_READ | SEC_IMAGE, 0U, 0U, nullptr) != nullptr, "hold the image section");
        void* const usual = first;
        FreeLibrary(first);
        return VirtualAlloc(usual, grain, MEM_RESERVE, PAGE_NOACCESS) != nullptr;
    };
    if (!take_usual(file) || !take_usual(core)) { std::puts("SKIP: the usual address is still in use"); return 77; }

    const auto runtime = LoadLibraryW(runtime_path);
    require(runtime != nullptr, "load the runtime");
    const auto start = proc<CheekyRuntimeStartFn>(runtime, "CheekyRuntime_Start");
    const auto get = proc<CheekyRuntimeSnapshotFn>(runtime, "CheekyRuntime_Snapshot");
    const auto detach = proc<CheekyRuntimeDetachFn>(runtime, "CheekyRuntime_Detach");
    const auto directory_text = directory.wstring();
    std::uint64_t attachment{};
    CheekyRuntimeStart input;
    input.config_directory = directory_text.c_str(); input.renderer = 0;
    input.host = CheekyRuntimeHost::standalone; input.attachment = &attachment;
    require(start(&input), "start the runtime");

    const auto d3d12 = LoadLibraryW(core.c_str()), ngx = LoadLibraryW(file.c_str());
    require(d3d12 != nullptr && ngx != nullptr, "load both again");
    const auto image = reinterpret_cast<std::uintptr_t>(ngx);
    if (image >= usual_floor || reinterpret_cast<std::uintptr_t>(d3d12) >= usual_floor) { std::puts("SKIP: Windows found another usual address"); return 77; }
    const Calls11 calls(ngx); // cached before the hooks
    MEMORY_BASIC_INFORMATION region{};
    for (auto at = image - 11U * gigabyte / 10U; at < image + 11U * gigabyte / 10U;) {
        require(VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region)) != 0U, "VirtualQuery");
        const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
        const auto from = (at + grain - 1U) / grain * grain;
        if (region.State == MEM_FREE && next > from)
            static_cast<void>(VirtualAlloc(reinterpret_cast<void*>(from), next - from, MEM_RESERVE, PAGE_NOACCESS));
        at = (next + grain - 1U) / grain * grain;
    }
    std::string text;
    const auto has = [&](const char* part) { return text.find(part) != text.npos; };
    constexpr auto last_hook = "Direct detour installed export=NVSDK_NGX_D3D12_ReleaseFeature";
    for (unsigned i{}; i < 400U && !has(last_hook); ++i) {
        Sleep(25);
        std::ifstream log(directory / "CheekyFoveatedDLSS-Standalone.log");
        text.assign(std::istreambuf_iterator<char>(log), std::istreambuf_iterator<char>());
    }
    if (!has(last_hook)) std::puts(text.c_str());
    require(has(last_hook), "the hooks fit near the low DLL");
    require(has("nvngx_dlss.dll is loaded at ") && has("2 of 2 address blocks of 64 KB kept near it for the DLSS hooks") &&
        has("D3D12Core.dll is loaded at ") && has("2 of 2 address blocks of 64 KB kept near it for the D3D12 observer"), "the log names both low DLLs");
    require(has("DLSS hooks: 1 kept address block(s) given back") && !has("Direct detour create failed"), "one kept block served them all");
    const auto map = text.find("Memory map of the 4 MB below Cheeky's runtime");
    require(map != text.npos && text.find("Memory map of", map + 1U) == text.npos && text.find("Memory map: ", map) != text.npos, "one memory map");
    calls.run();
    require(dx11_evaluations(snapshot(get)) == 1, "the hooks run");
    detach(attachment);
    std::puts("PASS: DLSS hooks on a low nvngx_dlss.dll, from a kept block");
    return 0;
}
