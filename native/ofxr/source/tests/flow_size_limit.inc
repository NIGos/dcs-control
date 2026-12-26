// A card whose optical flow takes no picture as large as asked for (RTX 20):
// NVIDIA goes on with a smaller one. On WARP, with fake_nvofapi.cpp as the
// driver; and whose card an adapter is. Part of flow_input_tests.cpp.

#include "fake_nvofapi.hpp"
#include "xrfg/adapter_vendor.hpp"

namespace {

// The fake has the driver's name and is loaded first: Windows then gives it to
// whoever asks for nvofapi64.dll.
FakeNvofapi& load_fake_nvofapi(const std::filesystem::path& path) {
    const HMODULE fake = LoadLibraryW(path.c_str());
    require(fake != nullptr, "flow size: the fake driver does not load");
    require(LoadLibraryExW(L"nvofapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) == fake,
        "flow size: the synthesizer would get the real driver");
    const auto shared = reinterpret_cast<FakeNvofapi* (*)()>(GetProcAddress(fake, "fake_nvofapi"));
    require(shared != nullptr, "flow size: not the fake driver");
    return *shared();
}

struct FlowSizeOutcome {
    HRESULT made{};
    xrfg::D3D12NvidiaInputScale used{};
    UINT packed{}; // what the driver was initialised with, both axes
    StereoPattern synthetic;
};

// A synthesizer at `asked` on a card that takes `limit` pixels a side, and a
// generated picture from it.
FlowSizeOutcome run_flow_size(FakeNvofapi& driver, xrfg::D3D12NvidiaInputScale asked, UINT limit) {
    driver = {};
    driver.maximum_width = driver.maximum_height = limit;
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.input_scale = asked;
    FlowSizeOutcome outcome;
    FidelityFxRun run(D3D12_RESOURCE_STATE_RENDER_TARGET, false, xrfg::D3D12OpticalFlowBackend::nvidia, options,
        &outcome.made);
    if (FAILED(outcome.made)) {
        require(driver.inits == 0, "flow size: a size the card does not take was tried on it");
        return outcome;
    }
    require(driver.contexts == 2 && driver.inits == 2 && driver.init_width == driver.init_height,
        "flow size: one driver context for each eye");
    outcome.used = run.synthesizer.fg_settings().flow_input_scale;
    outcome.packed = driver.init_width;
    run.prime();
    run.pair();
    run.finish("a pair on the fake optical flow");
    require(driver.executes != 0, "flow size: the pair did not use the driver");
    outcome.synthetic = readback_pattern(run.fixture, run.synthetics[0].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    return outcome;
}

void test_flow_size_limit(FakeNvofapi& driver) {
    using Scale = xrfg::D3D12NvidiaInputScale;
    // Cards that take the size, up to exactly their limit: as asked.
    const FlowSizeOutcome full = run_flow_size(driver, Scale::full, 8192);
    const FlowSizeOutcome three_quarter = run_flow_size(driver, Scale::three_quarter, 8192);
    const FlowSizeOutcome half = run_flow_size(driver, Scale::half, 8192);
    const FlowSizeOutcome exact = run_flow_size(driver, Scale::full, 256);
    require(full.used == Scale::full && full.packed == 256 && three_quarter.used == Scale::three_quarter &&
            three_quarter.packed == 192 && half.used == Scale::half && half.packed == 128 &&
            exact.used == Scale::full && exact.packed == 256 && exact.synthetic == full.synthetic,
        "flow size: a size the card takes was changed");
    // The flow is the same in input pixels, so in the picture it is not: each
    // scale gives a picture of its own, and the comparisons below say something.
    require(full.synthetic != three_quarter.synthetic && three_quarter.synthetic != half.synthetic,
        "flow size: the scales give the same picture");
    // Too large: the next scale that fits, the picture it gives when asked for.
    const FlowSizeOutcome one_down = run_flow_size(driver, Scale::full, 255);
    require(one_down.made == S_OK && one_down.used == Scale::three_quarter && one_down.packed == 192 &&
            one_down.synthetic == three_quarter.synthetic, "flow size: 100 % does not go down to 75 %");
    const FlowSizeOutcome two_down = run_flow_size(driver, Scale::full, 191);
    require(two_down.made == S_OK && two_down.used == Scale::half && two_down.packed == 128 &&
            two_down.synthetic == half.synthetic, "flow size: 100 % does not go down to 50 %");
    const FlowSizeOutcome from_75 = run_flow_size(driver, Scale::three_quarter, 191);
    require(from_75.made == S_OK && from_75.used == Scale::half && from_75.synthetic == half.synthetic,
        "flow size: 75 % does not go down to 50 %");
    // Not even 50 % fits: a refusal of its own, and nothing smaller is tried.
    require(run_flow_size(driver, Scale::full, 127).made == HRESULT_FROM_WIN32(ERROR_BAD_LENGTH) &&
            run_flow_size(driver, Scale::half, 127).made == HRESULT_FROM_WIN32(ERROR_BAD_LENGTH),
        "flow size: a card too small for 50 % is not told apart");
}

// A rebuild in flight (Motion resolution changed in the app) goes the same way.
void test_flow_size_limit_rebuilt(FakeNvofapi& driver) {
    using Scale = xrfg::D3D12NvidiaInputScale;
    driver = {};
    driver.maximum_width = driver.maximum_height = 200;
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    FidelityFxRun run(D3D12_RESOURCE_STATE_RENDER_TARGET, false, xrfg::D3D12OpticalFlowBackend::nvidia, options);
    require(run.synthesizer.fg_settings().flow_input_scale == Scale::half, "flow size: 50 % at the start");
    options.input_scale = Scale::full;
    require_hresult(run.synthesizer.reconfigure(xrfg::D3D12OpticalFlowBackend::nvidia, options), "flow size: rebuild");
    require(run.synthesizer.fg_settings().flow_input_scale == Scale::three_quarter && driver.init_width == 192,
        "flow size: a rebuild at 100 % does not go down to 75 %");
}

// The log says it once, however many synthesizers come to it.
void test_flow_size_limit_logged(FakeNvofapi& driver) {
    std::array<wchar_t, 1024> temporary{};
    GetTempPathW(static_cast<DWORD>(temporary.size()), temporary.data());
    const std::filesystem::path folder =
        std::filesystem::path(temporary.data()) / ("xrfg-flow-size-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "ofxr_bridge.ini") << "[diagnostics]\nlogging_enabled=1\nflush_each_event=1\n";
    xrfg::bridge_flight_logger().initialize(folder);
    static_cast<void>(run_flow_size(driver, xrfg::D3D12NvidiaInputScale::full, 8192));
    static_cast<void>(run_flow_size(driver, xrfg::D3D12NvidiaInputScale::full, 200));
    static_cast<void>(run_flow_size(driver, xrfg::D3D12NvidiaInputScale::full, 200));
    static_cast<void>(run_flow_size(driver, xrfg::D3D12NvidiaInputScale::three_quarter, 100));
    xrfg::bridge_flight_logger().shutdown();
    std::vector<std::string> said;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        std::ifstream log(entry.path());
        for (std::string line; std::getline(log, line);) {
            if (const std::size_t at = line.find("op=live_settings result=6 "); at != std::string::npos) {
                said.push_back(line.substr(line.find(" a=", at)));
            }
        }
    }
    std::filesystem::remove_all(folder);
    const auto record = [](std::uint64_t asked, std::uint64_t used, std::uint64_t size, std::uint64_t limit) {
        return " a=" + std::to_string(asked | used << 8U) + " b=" + std::to_string(size << 32U | size) +
            " c=" + std::to_string(limit << 32U | limit);
    };
    require(said == std::vector<std::string>{record(100, 75, 256, 200), record(75, 0, 192, 100)},
        "flow size: not logged once each");
}

void test_adapter_vendor() {
    using namespace xrfg;
    static_assert(resolved_vendor(kNvidiaVendorId, kNvidiaVendorId) == kNvidiaVendorId);
    static_assert(resolved_vendor(kNvidiaVendorId, 0U) == kNvidiaVendorId); // the kernel says nothing
    static_assert(resolved_vendor(kNvidiaVendorId, 0x1002U) == 0x1002U);     // an AMD card DXGI calls NVIDIA
    static_assert(resolved_vendor(0x1002U, kNvidiaVendorId) == 0x1002U);     // no other answer changes
    static_assert(resolved_vendor(0x8086U, 0x8086U) == 0x8086U && resolved_vendor(0U, 0x1002U) == 0U);
    // This PC's own cards (read only, no device made): the kernel agrees.
    ComPtr<IDXGIFactory1> factory;
    require_hresult(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())), "adapter vendor: factory");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 description{};
        require_hresult(adapter->GetDesc1(&description), "adapter vendor: description");
        if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
        const std::uint32_t kernel = kernel_adapter_vendor(description.AdapterLuid);
        std::cout << "adapter " << i << ": DXGI " << description.VendorId << ", kernel " << kernel << '\n';
        require(kernel == description.VendorId && adapter_vendor(description.AdapterLuid) == description.VendorId,
            "adapter vendor: the kernel names another vendor for a real card");
    }
}

void run_flow_size_limit_tests(const std::filesystem::path& fake_driver) {
    test_adapter_vendor();
    FakeNvofapi& driver = load_fake_nvofapi(fake_driver);
    test_flow_size_limit(driver);
    test_flow_size_limit_rebuilt(driver);
    test_flow_size_limit_logged(driver);
    std::cout << "flow size: a card's limit takes the next smaller scale, any other size stays as asked\n";
}

} // namespace
