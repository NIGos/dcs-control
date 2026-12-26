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

void Run() { Key(); }
}  // namespace switchtest
