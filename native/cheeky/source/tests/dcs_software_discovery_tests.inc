// DCS Control (upstream e3bbb3ed): the host finds DXGI's Present with two software devices. Included by
// tests/standalone_host_tests.cpp inside its anonymous namespace.
//   startup-<dx11|dx12>-<early|late>  the host's own device creation is watched: no hardware device, the game's swap
//                                     chain (made after or before the host) presents and resizes through its hooks.
//   startup-time[-game]               the time CheekyHost_Start takes; -game: a D3D11 hardware device exists already.
unsigned hardware_discovery_calls{}, software_discovery_calls{};
HRESULT WINAPI discovery_device11(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* levels, UINT level_count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level,
    ID3D11DeviceContext** context) {
    if (type != D3D_DRIVER_TYPE_WARP) { ++hardware_discovery_calls; return E_ABORT; }
    ++software_discovery_calls;
    return D3D11CreateDevice(adapter, type, software, flags, levels, level_count, sdk, device, level, context);
}
HRESULT WINAPI discovery_device12(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** device) {
    ComPtr<IDXGIAdapter1> selected; DXGI_ADAPTER_DESC1 description{};
    if (!adapter || FAILED(adapter->QueryInterface(IID_PPV_ARGS(&selected))) || FAILED(selected->GetDesc1(&description)) ||
        !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) { ++hardware_discovery_calls; return E_ABORT; }
    ++software_discovery_calls;
    return D3D12CreateDevice(adapter, level, iid, device);
}
// Only the host's import is replaced: the game keeps the real function.
void replace_discovery_import(HMODULE module, const char* library_name, const char* name, void* replacement) {
    auto* base = reinterpret_cast<BYTE*>(module);
    const auto* image = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto target = reinterpret_cast<ULONG_PTR>(GetProcAddress(GetModuleHandleA(library_name), name));
    auto* imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base +
        image->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; target && imports->Name; ++imports) {
        for (auto* slot = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->FirstThunk); slot->u1.Function; ++slot) {
            if (slot->u1.Function != target) continue;
            DWORD protection{};
            require(VirtualProtect(&slot->u1.Function, sizeof(void*), PAGE_READWRITE, &protection), "Writable host import");
            slot->u1.Function = reinterpret_cast<ULONG_PTR>(replacement);
            VirtualProtect(&slot->u1.Function, sizeof(void*), protection, &protection);
            return;
        }
    }
    throw std::runtime_error(std::string("Host discovery import missing: ") + name);
}
void verify_software_discovery(const std::filesystem::path& root, const bool dx11, const bool late) {
    ComPtr<IDXGIFactory4> factory; ComPtr<ID3D11Device> d11; ComPtr<ID3D12Device> d12; ComPtr<ID3D12CommandQueue> queue;
    HWND window{};
    const auto create_game = [&] {
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "Game factory");
        ComPtr<IDXGIAdapter> adapter; check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "Game adapter");
        if (dx11) check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &d11, nullptr, nullptr), "Game DX11 device");
        else {
            check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12)), "Game DX12 device");
            D3D12_COMMAND_QUEUE_DESC description{}; check(d12->CreateCommandQueue(&description, IID_PPV_ARGS(&queue)), "Game queue");
        }
        window = CreateWindowExW(0, L"STATIC", L"Software discovery test", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, nullptr, nullptr);
        require(window != nullptr, "Game window");
        DXGI_SWAP_CHAIN_DESC1 description{}; description.Width = 320; description.Height = 240;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM; description.SampleDesc.Count = 1; description.BufferCount = 2;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        check(factory->CreateSwapChainForHwnd(dx11 ? static_cast<IUnknown*>(d11.Get()) : queue.Get(), window, &description,
            nullptr, nullptr, &chain), "Game swap chain");
    };
    if (late) create_game();
    const auto host = LoadLibraryExW((root / L"CheekyFoveatedDLSSHost.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(host != nullptr, "Load the host");
    replace_discovery_import(host, "d3d11.dll", "D3D11CreateDevice", reinterpret_cast<void*>(&discovery_device11));
    replace_discovery_import(host, "d3d12.dll", "D3D12CreateDevice", reinterpret_cast<void*>(&discovery_device12));
    bool started{};
    std::thread([&] { started = proc<CheekyHostStartFn>(host, "CheekyHost_Start")(1); }).join();
    require(started, "The host starts without a hardware device of its own");
    require(hardware_discovery_calls == 0, "No hardware device at start");
    require(software_discovery_calls == 2, "Both APIs found on software devices");
    if (!late) create_game();
    frame();
    require(snapshot(proc<CheekyHostSnapshotFn>(host, "CheekyHost_Snapshot")).find("\"ready\":true") != std::string::npos,
        "The game's Present reaches the host");
    check(chain->ResizeBuffers(2, 400, 300, DXGI_FORMAT_UNKNOWN, 0), "Game resize"); frame();
    chain.Reset(); DestroyWindow(window);
    std::printf("PASS: software-only discovery, %s, swap chain %s the host\n", dx11 ? "DX11" : "DX12", late ? "before" : "after");
}
void measure_host_start(const std::filesystem::path& root, const bool game) {
    ComPtr<ID3D11Device> device;
    if (game) check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr), "Game device");
    const auto host = LoadLibraryExW((root / L"CheekyFoveatedDLSSHost.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(host != nullptr, "Load the host");
    const auto start = proc<CheekyHostStartFn>(host, "CheekyHost_Start");
    LARGE_INTEGER frequency{}, before{}, after{}; bool started{};
    std::thread([&] { QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&before); started = start(1); QueryPerformanceCounter(&after); }).join();
    require(started, "Host start");
    std::printf("host start %.1f ms\n", static_cast<double>(after.QuadPart - before.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
}
