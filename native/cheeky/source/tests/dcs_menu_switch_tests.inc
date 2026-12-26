// DCS Control: Cheeky's own menu (F8) and its two keys wait for DCSVR_CHEEKY_MENU=1 (src/dcs_menu_env.hpp). Included by
// tests/standalone_host_tests.cpp inside its anonymous namespace; modes menu-off and menu-on, in stereo. No window is
// shown: only the host's and the runtime's own imports hear that the hidden window is in front and which keys are held.
HWND menu_window{};
unsigned menu_game_keys{};
bool menu_cheeky_keys_held{}, menu_dcs_key_held{};
LRESULT CALLBACK menu_game_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && wparam == VK_F8) { ++menu_game_keys; return 0; }
    return DefWindowProcW(window, message, wparam, lparam);
}
BOOL WINAPI menu_window_visible(HWND) { return TRUE; }
HWND WINAPI menu_window_in_front() { return menu_window; }
SHORT WINAPI menu_key_state(int key) {
    const bool cheeky = menu_cheeky_keys_held &&
        (key == VK_MENU || key == VK_SHIFT || key == VK_OEM_2 || key == VK_OEM_PERIOD);
    const bool dcs = menu_dcs_key_held && (key == VK_CONTROL || key == VK_SHIFT || key == VK_F12);
    return cheeky || dcs ? static_cast<SHORT>(0x8000) : SHORT{};
}
void verify_menu_switch(const std::filesystem::path& root, const bool on) {
    unsigned failures{};
    const auto expect = [&](bool value, const char* text) {
        if (!value) { ++failures; std::fprintf(stderr, "FAIL: %s\n", text); }
    };
    SetEnvironmentVariableW(L"DCSVR_CHEEKY_MENU", on ? L"1" : nullptr);
    SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", nullptr);
    SetEnvironmentVariableW(L"DCSVR_NR_HOTKEY", L"123:5"); // Ctrl+Shift+F12, DCS Control's own key
    ComPtr<IDXGIFactory4> factory; check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "Factory");
    ComPtr<ID3D11Device> device;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr),
        "Game device");
    WNDCLASSW type{}; type.lpfnWndProc = menu_game_proc; type.lpszClassName = L"Cheeky menu switch test";
    require(RegisterClassW(&type) != 0, "Window class");
    menu_window = CreateWindowExW(0, type.lpszClassName, L"", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, nullptr, nullptr);
    require(menu_window != nullptr, "Game window");
    const auto host = LoadLibraryExW((root / L"CheekyFoveatedDLSSHost.dll").c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(host != nullptr, "Load the host");
    replace_discovery_import(host, "user32.dll", "IsWindowVisible", reinterpret_cast<void*>(&menu_window_visible));
    replace_discovery_import(host, "user32.dll", "GetForegroundWindow", reinterpret_cast<void*>(&menu_window_in_front));
    require(proc<CheekyHostStartFn>(host, "CheekyHost_Start")(1), "Host start");
    const auto runtime = GetModuleHandleW(L"CheekyFoveatedDLSSRuntime.dll");
    require(runtime != nullptr, "Runtime loaded");
    replace_discovery_import(runtime, "user32.dll", "GetAsyncKeyState", reinterpret_cast<void*>(&menu_key_state));
    DXGI_SWAP_CHAIN_DESC1 description{}; description.Width = 320; description.Height = 240;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM; description.SampleDesc.Count = 1; description.BufferCount = 2;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    check(factory->CreateSwapChainForHwnd(device.Get(), menu_window, &description, nullptr, nullptr, &chain), "Game swap chain");

    const auto polled = reinterpret_cast<const std::uint8_t*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetAsyncKeyState"));
    std::array<std::uint8_t, 16> before{}, after{};
    std::copy_n(polled, before.size(), before.begin());
    for (unsigned i{}; i < 3; ++i) frame();
    std::copy_n(polled, after.size(), after.begin());
    const bool subclassed = GetWindowLongPtrW(menu_window, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(&menu_game_proc);
    expect(subclassed == on, on ? "The menu takes the window's messages" : "The game's window procedure stays the game's");
    expect((before != after) == on, on ? "The menu hooks GetAsyncKeyState" : "GetAsyncKeyState stays unhooked");
    // Twice: opened and closed again, so that no later frame lets go of the desktop's cursor.
    for (const UINT message : {WM_KEYDOWN, WM_KEYDOWN, WM_SYSKEYDOWN, WM_SYSKEYDOWN}) {
        SendMessageW(menu_window, message, VK_F8, 1);
        SendMessageW(menu_window, message + 1U, VK_F8, 1);
    }
    expect(menu_game_keys == (on ? 0U : 4U), on ? "The menu keeps F8" : "The game gets F8 and Alt+F8");

    const auto state = [&] { return snapshot(proc<CheekyHostSnapshotFn>(host, "CheekyHost_Snapshot")); };
    const auto part = [](const std::string& json, const char* key) {
        const auto start = json.find(key); require(start != json.npos, key);
        return json.substr(start, json.find_first_of(",}", start) - start);
    };
    const auto first = state();
    require(first.find("\"ready\":true") != first.npos, "The runtime's tick runs");
    menu_cheeky_keys_held = true; frame();
    menu_cheeky_keys_held = false; frame();
    const auto second = state();
    for (const auto* key : {"\"Enabled\":", "\"NrEnabled\":", "\"revision\":"})
        expect((part(first, key) != part(second, key)) == on, on ? "Alt+Shift+/ and Alt+Shift+. switch" :
            "Alt+Shift+/ and Alt+Shift+. leave the settings alone");

    replace_discovery_import(host, "user32.dll", "GetAsyncKeyState", reinterpret_cast<void*>(&menu_key_state));
    menu_dcs_key_held = true; frame();
    menu_dcs_key_held = false; frame();
    expect(part(second, "\"NrEnabled\":") != part(state(), "\"NrEnabled\":"), "DCS Control's DLSS 5 key switches in both");
    std::ifstream file(root / "CheekyFoveatedDLSS-Host.log", std::ios::binary);
    const std::string log{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    expect(log.find("DLSS-NR hotkey toggled") != log.npos, "The DLSS 5 key is logged");
    expect((log.find("Menu ready") != log.npos) == on, "The log says whether the menu is there");
    expect((log.find("F8 opens settings") != log.npos) == on, "The log promises F8 only with the menu");
    chain.Reset(); DestroyWindow(menu_window);
    require(!failures, "Cheeky's own menu and keys");
    std::printf("PASS: Cheeky's own menu and keys %s\n", on ? "on with DCSVR_CHEEKY_MENU=1" : "off by default");
}
