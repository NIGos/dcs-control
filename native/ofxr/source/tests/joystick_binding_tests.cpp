// DCS Control (0227, GitHub #71): a joystick button as an in-flight key:
// "joy:VVVV:PPPP:B" next to the keyboard's "virtual-key:modifiers".
#include "xrfg/diagnostic_overlay_model.hpp"
#include "xrfg/joystick_buttons.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool pass, const std::string& message) { if (!pass) throw std::runtime_error(message); }
}

int main() {
    try {
        using namespace xrfg;
        DiagnosticHotkey key{};
        require(parse_diagnostic_hotkey("joy:044F:0402:5", key) && key.joystick() && key.set() &&
            key.joy_vendor == 0x044F && key.joy_product == 0x0402 && key.joy_button == 5 && key.virtual_key == 0,
            "joystick button not parsed");
        require(parse_diagnostic_hotkey("JOY:231d:0200:32", key) && key.joy_vendor == 0x231D &&
            key.joy_product == 0x0200 && key.joy_button == 32, "upper case prefix, lower case hex, button 32");
        // A keyboard key after a joystick button leaves no joystick part behind.
        require(parse_diagnostic_hotkey("123:6", key) && !key.joystick() && key.set() && key.virtual_key == 123 &&
            key.modifiers == 6 && key.joy_button == 0, "keyboard key after a joystick button");
        for (const char* bad : {"joy:", "joy:044F:0402:0", "joy:044F:0402:33", "joy:44F:0402:5", "joy:044F:402:5",
                 "joy:044G:0402:5", "joy:044F:0402:", "joy:044F:0402:5x", "joy:044F-0402:5", "joy:044F:0402:123",
                 "joy:044F:0402:-1", "joystick:1", "j:1:2:3"}) {
            DiagnosticHotkey untouched{};
            require(!parse_diagnostic_hotkey(bad, untouched) && !untouched.set(), std::string("accepted: ") + bad);
        }
        require(!DiagnosticHotkey{}.set(), "an empty key is not set");
        // The label the panel prints in its hide hint and its lines.
        DiagnosticHotkey button{};
        button.joy_vendor = 0x044F; button.joy_product = 0x0402; button.joy_button = 7;
        require(diagnostic_hotkey_label(button) == "Joy button 7", "joystick label");
        require(diagnostic_hotkey_label({0x7B, 6}) == "Alt+Shift+F12", "keyboard label unchanged");
        // A joystick binding never reads as a keyboard combination.
        require(!diagnostic_hotkey_down(button, [](unsigned) { return true; }), "joystick binding fired as a key");
        // The hide hint follows any set key.
        DiagnosticInputs in{};
        in.generation = {true, true, true, false, false, 2};
        in.hotkey = button;
        bool hint = false;
        for (const auto& line : format_diagnostic_lines(in)) hint = hint || line.text == "Joy button 7: hide";
        require(hint, "no hide hint for a joystick button");
        // JOYINFOEX dwButtons: bit 0 is button 1.
        require(JoystickButtons::held(1U, 1) && !JoystickButtons::held(1U, 2), "button 1");
        require(JoystickButtons::held(0x80000000U, 32) && !JoystickButtons::held(0x80000000U, 31), "button 32");
        require(!JoystickButtons::held(0xFFFFFFFFU, 0) && !JoystickButtons::held(0xFFFFFFFFU, 33), "out of range");
        // DCS Control: a press handed over toggles the panel once, only in front, and leaves the key's edge alone.
        DiagnosticToggle panel;
        require(!panel.press(false) && !panel.visible(), "toggled in the background");
        require(panel.press(true) && panel.visible(), "not toggled");
        require(panel.poll(true, true) && !panel.visible() && !panel.poll(true, true), "the key after a press");
        require(panel.press(true) && panel.visible() && !panel.poll(true, true), "a press while the key is held");
        std::cout << "Joystick binding parse, label and button bits passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
