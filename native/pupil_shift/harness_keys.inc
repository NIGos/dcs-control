// The in-flight keys of the layer (dcsvr_keys.h) on a pretend keyboard: which presses switch, read from its log. Included
// by pupil_shift_harness.cpp.
struct KeyRun {
    HpRun run;
    bool ready{};
    XrTime t{1'000'000'000};
    KeyRun(const fs::path& dll, const fs::path& out, const std::string& name, const std::string& pupil_keys, const std::string& depth_keys) {
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = true;
        ready = hp_start(dll, out, name, 0, run, "[PupilShift]\r\nEnabled=1\r\nOpenXrEyeGaze=0\r\n" + pupil_keys + "[DepthBoost]\r\nEnabled=1\r\n" + depth_keys);
        if (ready) CHECK(fake_keys::Install(run.layer.module), "the layer's keyboard is the test's", 0, 0, -1);
    }
    void frame() {
        std::array<XrView, 4> views{};
        std::uint32_t n = 0;
        CHECK(hp_locate(run, t += 11'111'111, views, n) == XR_SUCCESS, "the views are located", 0, 0, -1);
    }
    // Held for two frames, then let go. The layer takes a switch of the same key at most every 300 ms, by a clock of 16 ms.
    void press(std::initializer_list<int> keys, bool dcs_in_front = true) {
        fake_keys::dcs_in_front = dcs_in_front;
        fake_keys::Hold(keys);
        frame(); frame();
        fake_keys::Hold({});
        frame();
        Sleep(350);
    }
    // What the presses switched, in order.
    std::string switched() {
        const std::string log = hp_finish(run);
        std::string all;
        for (std::size_t at = log.find("hotkey: "); at != std::string::npos; at = log.find("hotkey: ", at + 1))
            all += log.substr(at + 8, log.find('\n', at) - at - 8) + "; ";
        return all;
    }
    void expect(const std::string& want) {
        const std::string got = switched();
        CHECK(got == want, ("switched: " + got + "wanted: " + want).c_str(), 0, 0, -1);
    }
};

void key_scenarios(const fs::path& dll, const fs::path& out) {
    if (mine("keys_default")) {
        const Stopwatch watch{"keys_default"};
        if (KeyRun k(dll, out, "keys_default", "", "TransitionToggle=120:6\r\n"); k.ready) {
            k.press({VK_LCONTROL, VK_RMENU, VK_LSHIFT, VK_F10});         // AltGr+Shift+F10: Depth boost, Alt+Shift+F10
            k.press({VK_LMENU, VK_LSHIFT, VK_F10}, false);               // its key, another program's window in front
            k.press({VK_LCONTROL, VK_RMENU, VK_LSHIFT, VK_F9});          // AltGr+Shift+F9: the transition
            k.press({VK_LCONTROL, VK_LSHIFT, VK_F10});                   // Ctrl+Shift+F10: Pupil shift
            k.press({VK_LCONTROL, VK_LMENU, VK_LSHIFT, VK_F10});         // Ctrl+Alt+Shift+F10: nobody's
            k.press({VK_LCONTROL, VK_RMENU, VK_F10});                    // AltGr+F10: nobody's
            k.expect("depth boost OFF; depth boost ON; transition predictive; correction OFF; ");
        }
    }
    if (mine("keys_own")) {
        const Stopwatch watch{"keys_own"};
        // Home alone, and a key saved from AltGr as Ctrl+Alt+Shift+F10.
        if (KeyRun k(dll, out, "keys_own", "Toggle=36:0\r\n", "Toggle=121:7\r\n"); k.ready) {
            k.press({VK_LCONTROL, VK_RMENU, VK_LSHIFT, VK_F10});
            k.press({VK_LCONTROL, VK_LMENU, VK_LSHIFT, VK_F10});
            k.press({VK_HOME}, false);                                   // typed in another program
            k.press({VK_HOME});
            k.expect("depth boost OFF; depth boost ON; correction OFF; ");
        }
    }
}
