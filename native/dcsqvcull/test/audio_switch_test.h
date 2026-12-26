// 3D audio switched off and on again in the settings while DCS runs: what the in-flight key left behind.
// Included inside namespace audiotest by audio_test.h (its rig helpers and kIniOn).

namespace switchtest {
constexpr const char* kKey = "[Audio]\r\nBinaural=1\r\nLateHeadTracking=0\r\n[Hotkeys]\r\nAudioToggle=117:6\r\n";
constexpr const char* kKeyOff = "[Audio]\r\nBinaural=0\r\nLateHeadTracking=0\r\n[Hotkeys]\r\nAudioToggle=117:6\r\n";
constexpr const char* kKeyFewer = "[Audio]\r\nBinaural=1\r\nMaxObjects=16\r\nLateHeadTracking=0\r\n[Hotkeys]\r\nAudioToggle=117:6\r\n";
constexpr const char* kNoKey = "[Audio]\r\nBinaural=1\r\nLateHeadTracking=0\r\n[Hotkeys]\r\nAudioToggle=0:0\r\n";

// The ini as the app writes it, then what the module says from there on.
std::string After(Rig& r, const char* ini) {
  StartReportCapture();
  WriteIni(r.dir, ini);
  Tick();
  return StopReportCapture();
}

void Key() {
  Rig r;
  OwnedRig(r, kKey);
  audio::ToggleUser("test");
  After(r, kKeyFewer);
  const bool stays = audio::g_userOff.load();
  After(r, kKeyOff);
  const bool still = audio::g_userOff.load();
  const std::string log = After(r, kKey);
  const bool on = !audio::g_userOff.load() && log.find("audio: on (re-enabled in the settings") != std::string::npos;
  Check(stays && still && on, "audio switch: off with its key, then off and on in the settings: it plays again; another setting leaves the key's choice");
  audio::ToggleUser("test");
  After(r, kNoKey);
  Check(!audio::g_userOff.load(), "audio switch: off with its key and then the key taken away: it plays again");
  audio::ToggleUser("toggle_audio.flag");
  After(r, "[Audio]\r\nBinaural=1\r\nMaxObjects=16\r\nLateHeadTracking=0\r\n");
  Check(audio::g_userOff.load(), "audio switch: without a key the flag file's off stays");
  audio::g_userOff = false;
  RigDown(r);
}

// What stopped it for the session is the last word again, not "off in the settings" and not "on".
void ForGood() {
  constexpr const char* kOff = "[Audio]\r\nBinaural=0\r\nLateHeadTracking=0\r\n";
  const auto offAndOn = [&](Rig& r) { const std::string off = After(r, kOff); return off + "|" + After(r, kIniOn); };
  const auto last = [](const std::string& log, const char* what) { const size_t at = log.rfind("audio: off ("); return at != std::string::npos && at > log.find('|') && log.find(what, at) != std::string::npos && log.find("audio: on (") == std::string::npos; };
  Rig r;
  RigUp(r, kIniOn);
  ResetModule();
  static const audhk::SigTable real = audhk::Generated();
  audio::g_testTable = &real;  // the real DCS's bytes: the stand-in does not fit
  audio::Start();
  Tick();
  const std::string why = audio::g_offText;
  const std::string log = offAndOn(r);
  Check(audio::g_hookState.load() == -1 && !why.empty() && last(log, why.c_str()), "audio switch: refused by this DCS version, then off and on in the settings: the reason is said again");
  RigDown(r);
  Rig p;
  OwnedRig(p, kIniOn);
  audio::g_ev.Push({audr::kEvPanLawOff, 3, 4, 0});
  Tick();
  const std::string pan = offAndOn(p);
  Check(last(pan, "pan law mismatch: 3 of 4 voices"), "audio switch: stopped by the pan law, then off and on: the reason is said again");
  RigDown(p);
  Rig o;
  OwnedRig(o, kIniOn);
  audio::g_offReason = audio::kOffOverruns;
  const std::string over = offAndOn(o);
  Check(over.find("audio: on (re-enabled in the settings") != std::string::npos && audio::g_offReason.load() == audio::kOffNone, "audio switch: stopped for overruns, then off and on: it plays again");
  RigDown(o);
}

void Run() { Key(), ForGood(); }
}  // namespace switchtest
