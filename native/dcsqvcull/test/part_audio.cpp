// DcsQvCullTests, part audio: binaural audio.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "r63_lua_hook_test.h"  // R63: the Lua hook loads the module by its exact path (';' in Saved Games)
#include "log_phrases_test.h"  // R107: the log phrases DCS Control parses stay in the source byte-exact
#include "audio_test.h"       // binaural audio module (fake ed_sound image, real ed_sound checks, ownership, null test)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"audiotest", 26000}, {"audiotest stress", 11000},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  // QV_AUDIO_ONLY=1: only the binaural audio module tests.
  if (getenv("QV_AUDIO_ONLY")) {
    audiotest::Run();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("audiotest")) audiotest::Run(audiotest::kFunctional);  // binaural audio module
  if (QvGroup("audiotest stress")) audiotest::Run(audiotest::kStress);
  if (QvTimingGroup("audiotest clock")) audiotest::Run(audiotest::kClock);
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.devices = false;  // no device of its own: the program does not import d3d11.dll
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
