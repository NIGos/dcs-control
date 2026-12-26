// The rule of the in-flight keys (dcsvr_keys.h, the same text in every native part): which saved modifiers each state of
// the keyboard is, and when DCS must be the window in front. Header-only: no key of this PC is read.
#include <windows.h>

#include "../src/dcsvr_keys.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
  if (!ok) ++g_failures;
}

constexpr int LC = VK_LCONTROL, RC = VK_RCONTROL, LA = VK_LMENU, RA = VK_RMENU, LS = VK_LSHIFT, RS = VK_RSHIFT;

std::string Name(int mods) {
  std::string s;
  for (const auto& [bit, name] : {std::pair{1, "Ctrl+"}, {2, "Alt+"}, {4, "Shift+"}})
    if (mods & bit) s += name;
  return s + "key";
}

struct State {
  const char* name;
  std::vector<int> sides;  // the keys held; Windows' generic ones (VK_CONTROL ...) follow from them
  std::vector<int> saved;  // the saved modifiers that are held, of the eight
};
const State kStates[] = {
    {"nothing", {}, {0}},
    {"left Ctrl", {LC}, {1}},
    {"right Ctrl", {RC}, {1}},
    {"left Alt", {LA}, {2}},
    {"right Alt of a keyboard without AltGr", {RA}, {2}},
    {"left Shift", {LS}, {4}},
    {"both Shifts", {LS, RS}, {4}},
    {"left Ctrl, left Alt", {LC, LA}, {3}},
    {"right Ctrl, left Alt", {RC, LA}, {3}},
    {"right Ctrl, right Alt", {RC, RA}, {3}},
    {"left Ctrl, right Shift", {LC, RS}, {5}},
    {"left Alt, left Shift", {LA, LS}, {6}},
    {"right Alt, right Shift", {RA, RS}, {6}},
    {"left Ctrl, left Alt, Shift", {LC, LA, LS}, {7}},
    {"right Ctrl, right Alt, Shift", {RC, RA, LS}, {7}},
    {"AltGr", {LC, RA}, {2, 3}},
    {"AltGr, Shift", {LC, RA, LS}, {6, 7}},
    {"AltGr, right Ctrl", {LC, RA, RC}, {3}},
    {"AltGr, left Alt", {LC, RA, LA}, {3}},
    {"AltGr, right Ctrl, Shift", {LC, RA, RC, RS}, {7}},
};

}  // namespace

int main() {
  for (const State& s : kStates) {
    std::set<int> held(s.sides.begin(), s.sides.end());
    if (held.count(LC) || held.count(RC)) held.insert(VK_CONTROL);
    if (held.count(LA) || held.count(RA)) held.insert(VK_MENU);
    if (held.count(LS) || held.count(RS)) held.insert(VK_SHIFT);
    const dcsvr_keys::Modifiers now = dcsvr_keys::ReadModifiers([&](int vk) { return held.count(vk) != 0; });
    std::string is, wrong;
    for (int saved = 0; saved < 8; ++saved) {
      const bool want = std::set<int>(s.saved.begin(), s.saved.end()).count(saved) != 0;
      if (want) is += (is.empty() ? "" : " or ") + Name(saved);
      if (dcsvr_keys::Match(now, saved) != want) wrong += " (" + Name(saved) + (want ? " is not taken)" : " is taken too)");
    }
    Check(wrong.empty(), std::string(s.name) + ": " + is + wrong);
  }
  for (int saved = 0; saved < 8; ++saved) {
    const bool anywhere = saved == 5 || saved == 6 || saved == 7;  // Shift with Ctrl or Alt
    Check(dcsvr_keys::ForDcs(saved, [] { return true; }) && dcsvr_keys::ForDcs(saved, [] { return false; }) == anywhere,
          Name(saved) + (anywhere ? ": whatever window is in front" : ": only while DCS is in front"));
  }
  std::printf("\n%d failure(s)\n", g_failures);
  return g_failures ? 1 : 0;
}
