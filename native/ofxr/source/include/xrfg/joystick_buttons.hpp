#pragma once
// DCS Control (0227, GitHub #71): joystick and HOTAS buttons for the in-flight
// keys, read with winmm's joyGetPosEx (no DirectInput). A thread of its own
// polls only the devices a key is bound to, every 20 ms, so no frame thread
// waits on the driver; the frame threads read one atomic per binding.
//
// A device is found by its USB vendor and product ids (winmm's JOYCAPS wMid
// and wPid), not by its winmm number, which changes when devices are plugged
// in another order; it is looked for again every 2 s while it is missing (not
// plugged in, or unplugged in flight). winmm reports buttons 1 to 32 only.
// winmm.dll is loaded when the first binding starts, never for a session
// without one.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace xrfg {

class JoystickButtons final {
public:
    JoystickButtons() = default;
    ~JoystickButtons();
    JoystickButtons(const JoystickButtons&) = delete;
    JoystickButtons& operator=(const JoystickButtons&) = delete;

    // A button to watch (before start()): its slot for down(), or -1 for a
    // button outside 1-32 or after start().
    int watch(unsigned vendor, unsigned product, unsigned button);
    // Starts the polling thread when something is watched. False when
    // nothing is, or winmm or its functions could not be loaded.
    bool start() noexcept;
    // The button held at the last poll. False for an unknown slot, a device
    // not found, or before the first poll.
    [[nodiscard]] bool down(int slot) const noexcept;

    // The buttons held (bit 0 button 1) from one JOYINFOEX dwButtons, and
    // whether a binding's button is in them: shared with the tests.
    [[nodiscard]] static bool held(std::uint32_t buttons, unsigned button) noexcept {
        return button >= 1 && button <= 32 && ((buttons >> (button - 1)) & 1U) != 0;
    }

private:
    struct Binding {
        unsigned vendor{}, product{}, button{};
    };
    void run() noexcept;

    std::vector<Binding> bindings_;
    std::unique_ptr<std::atomic<bool>[]> down_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{};
    bool started_{};
    std::thread thread_;
};

} // namespace xrfg
