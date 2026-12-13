// DCS Control (0227, GitHub #71): see xrfg/joystick_buttons.hpp.
#include "xrfg/joystick_buttons.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <chrono>

namespace xrfg {
namespace {
using JoyGetNumDevsFn = UINT(WINAPI*)();
using JoyGetDevCapsFn = MMRESULT(WINAPI*)(UINT_PTR, LPJOYCAPSW, UINT);
using JoyGetPosExFn = MMRESULT(WINAPI*)(UINT, LPJOYINFOEX);
struct Winmm {
    JoyGetNumDevsFn num_devs{};
    JoyGetDevCapsFn dev_caps{};
    JoyGetPosExFn pos_ex{};
};
// Loaded once per process, the first time a binding starts; kept loaded (the
// layer may be unloaded and loaded again, winmm stays with the process).
const Winmm* winmm() noexcept {
    static const Winmm loaded = [] {
        Winmm functions{};
        if (const HMODULE module = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            functions.num_devs = reinterpret_cast<JoyGetNumDevsFn>(GetProcAddress(module, "joyGetNumDevs"));
            functions.dev_caps = reinterpret_cast<JoyGetDevCapsFn>(GetProcAddress(module, "joyGetDevCapsW"));
            functions.pos_ex = reinterpret_cast<JoyGetPosExFn>(GetProcAddress(module, "joyGetPosEx"));
        }
        return functions;
    }();
    return loaded.num_devs && loaded.dev_caps && loaded.pos_ex ? &loaded : nullptr;
}
} // namespace

JoystickButtons::~JoystickButtons() {
    {
        std::scoped_lock lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

int JoystickButtons::watch(unsigned vendor, unsigned product, unsigned button) {
    if (started_ || button < 1 || button > 32 || vendor > 0xFFFFU || product > 0xFFFFU) return -1;
    bindings_.push_back({vendor, product, button});
    return static_cast<int>(bindings_.size()) - 1;
}

bool JoystickButtons::start() noexcept {
    if (started_ || bindings_.empty()) return false;
    try {
        if (!winmm()) return false;
        down_ = std::make_unique<std::atomic<bool>[]>(bindings_.size());
        for (std::size_t i = 0; i < bindings_.size(); ++i) down_[i].store(false);
        started_ = true;
        thread_ = std::thread([this] { run(); });
        return true;
    } catch (...) {
        started_ = false;
        return false;
    }
}

bool JoystickButtons::down(int slot) const noexcept {
    if (!started_ || slot < 0 || static_cast<std::size_t>(slot) >= bindings_.size()) return false;
    return down_[static_cast<std::size_t>(slot)].load(std::memory_order_relaxed);
}

void JoystickButtons::run() noexcept {
    const Winmm* functions = winmm();
    if (!functions) return;
    // One entry per bound device: its winmm number once found (-1 missing)
    // and when to look for it again.
    struct Device {
        unsigned vendor{}, product{};
        int id{-1};
        std::chrono::steady_clock::time_point next_lookup{};
    };
    std::vector<Device> devices;
    std::vector<std::size_t> device_of(bindings_.size());
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        std::size_t d = 0;
        while (d < devices.size() && !(devices[d].vendor == bindings_[i].vendor && devices[d].product == bindings_[i].product)) ++d;
        if (d == devices.size()) devices.push_back({bindings_[i].vendor, bindings_[i].product});
        device_of[i] = d;
    }
    std::vector<std::uint32_t> buttons(devices.size());
    std::vector<bool> valid(devices.size());
    std::unique_lock lock(mutex_);
    while (!stop_) {
        lock.unlock();
        const auto now = std::chrono::steady_clock::now();
        for (std::size_t d = 0; d < devices.size(); ++d) {
            auto& device = devices[d];
            valid[d] = false;
            if (device.id < 0 && now >= device.next_lookup) {
                device.next_lookup = now + std::chrono::seconds(2);
                const UINT count = functions->num_devs();
                for (UINT id = 0; id < count && id < 64; ++id) {
                    JOYCAPSW caps{};
                    if (functions->dev_caps(id, &caps, sizeof(caps)) == JOYERR_NOERROR &&
                        caps.wMid == device.vendor && caps.wPid == device.product) {
                        device.id = static_cast<int>(id);
                        break;
                    }
                }
            }
            if (device.id < 0) continue;
            JOYINFOEX info{};
            info.dwSize = sizeof(info);
            info.dwFlags = JOY_RETURNBUTTONS;
            if (functions->pos_ex(static_cast<UINT>(device.id), &info) != JOYERR_NOERROR) {
                // Unplugged, or the numbers moved: looked for again in 2 s.
                device.id = -1;
                device.next_lookup = now + std::chrono::seconds(2);
                continue;
            }
            buttons[d] = static_cast<std::uint32_t>(info.dwButtons);
            valid[d] = true;
        }
        for (std::size_t i = 0; i < bindings_.size(); ++i) {
            const std::size_t d = device_of[i];
            down_[i].store(valid[d] && held(buttons[d], bindings_[i].button), std::memory_order_relaxed);
        }
        lock.lock();
        wake_.wait_for(lock, std::chrono::milliseconds(20), [this] { return stop_; });
    }
}

} // namespace xrfg
