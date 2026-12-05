// The shelved research code behind its compile-time flags (src/build_flags.h, limits audit 2026-11-29 item (a)).
// Shipped build (flags 0): each stand-in, with its key set on, logs "not in this build" exactly once, installs nothing
// and leaves the state the parts table, the worker and the suite read as off. Developer build: the parts' own tests
// run instead (srv_tail_trim_test.h, focus_twin_test.h, per_eye_live_test.h, vrs_probe_test.h, periph_lod_test.h).
#pragma once

namespace shelvedtest {

size_t Count(const std::string& s, const char* what) {
  size_t n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
  return n;
}

void Run() {
  printf("-- shelved research code: DCSQV_DEV_RESEARCH=%d, DCSQV_DEV_SRVTRIM=%d --\n", DCSQV_DEV_RESEARCH,
         DCSQV_DEV_SRVTRIM);
#if !DCSQV_DEV_SRVTRIM
  {
    srvtrim::g_state = 0;
    StartReportCapture();
    ApplySrvTailTrim(true);
    ApplySrvTailTrim(true);
    const bool ready = SrvTailTrimReady();
    const std::string log = StopReportCapture();
    Check(Count(log, "srv tail trim: not in this build") == 1 && srvtrim::g_state.load() == -1 &&
              srvtrim::g_patched.load() == 0 && !srvtrim::g_disabled.load() && !ready,
          "shelved: [Model] SrvTailTrim=1 in a build without it: one \"not in this build\" line, nothing patched, the "
          "worker stops retrying, the suite refuses");
    srvtrim::g_state = 0;
  }
#endif
#if !DCSQV_DEV_RESEARCH
  wchar_t dir[MAX_PATH] = {};
  GetCurrentDirectoryW(MAX_PATH, dir);
  const std::wstring ini = std::wstring(dir) + L"\\shelved_build_test.ini";
  DeleteFileW(ini.c_str());
  WritePrivateProfileStringW(L"Suite", L"VrsProbe", L"5", ini.c_str());
  WritePrivateProfileStringW(L"Suite", L"PerEyeC5", L"3", ini.c_str());
  {
    ftwin::g_notBuiltLogged = false;
    ftwin::g_active = true;
    StartReportCapture();
    ftwin::Tick(1, true, false, 0);  // kill switch on: nothing said
    ftwin::Tick(1, false, false, 0);
    ftwin::Tick(1, false, false, 0);
    const std::string log = StopReportCapture();
    Check(Count(log, "focus twin: not in this build") == 1 && !ftwin::g_active.load() && ftwin::g_state.load() == 0,
          "shelved: [Model] FocusTwin=1 in a build without it: one \"not in this build\" line, never active");
  }
  {
    vrsp::g_notBuiltLogged = false;
    StartReportCapture();
    vrsp::ReadConfig(ini.c_str());
    vrsp::ReadConfig(ini.c_str());
    const std::string log = StopReportCapture();
    Check(Count(log, "vrs probe: not in this build") == 1 && vrsp::g_keyBlock.load() == 0,
          "shelved: [Suite] VrsProbe=5 in a build without it: one \"not in this build\" line, the probe never starts");
  }
  {
    pepl::g_notBuiltLogged = false;
    StartReportCapture();
    pepl::ReadConfig(ini.c_str());
    pepl::ReadConfig(ini.c_str());
    const std::string log = StopReportCapture();
    Check(Count(log, "pep live: not in this build") == 1,
          "shelved: [Suite] PerEyeC5=3 in a build without it: one \"not in this build\" line");
  }
  {
    vbsp::g_notBuiltLogged = false;
    StartReportCapture();
    vbsp::Configure(0, 1, 0, 10, 0);  // keys at 0: nothing said
    vbsp::Configure(256, 1, 1, 10, 3);
    vbsp::Configure(256, 1, 1, 10, 4);
    const std::string log = StopReportCapture();
    Check(Count(log, "vb spread: not in this build") == 1 && !vbsp::Wanted(),
          "shelved: [D3D] BillboardVbSpread=256 in a build without it: one \"not in this build\" line, nothing wanted");
  }
  {
    icen::g_notBuiltLogged = false;
    StartReportCapture();
    icen::Configure(0, 1, L"");  // key 0: nothing said
    icen::Configure(60, 1, L"");
    icen::Configure(60, 2, L"");
    const std::string log = StopReportCapture();
    Check(Count(log, "inst census: not in this build") == 1 && !icen::Wanted(),
          "shelved: [D3D] InstancedCensusSec=60 in a build without it: one \"not in this build\" line, nothing wanted");
  }
  {
    vbsp::g_packNotBuiltLogged = false;
    StartReportCapture();
    vbsp::Configure(0, 1, 0, 10, 0, 0);  // key 0: nothing said
    vbsp::Configure(256, 1, 1, 10, 3, 16);
    vbsp::Configure(256, 1, 1, 10, 4, 16);
    const std::string log = StopReportCapture();
    Check(Count(log, "bb pack: not in this build") == 1 && !vbsp::Wanted(),
          "shelved: [D3D] BillboardPack=16 in a build without it: one \"not in this build\" line, nothing wanted");
  }
  {
    tviews::g_notBuiltLogged = false;
    StartReportCapture();
    tviews::Tick(false, 0.55, 0, 0, false, true, false);
    tviews::Tick(true, 0.55, 0, 0, false, true, false);
    tviews::Tick(true, 0.55, 0, 0, false, true, false);
    const std::string log = StopReportCapture();
    Check(Count(log, "three views: not in this build") == 1 && !tvc::g_cfgOn.load() && !tvc::g_engaged.load() &&
              tvc::g_onPass.load() == nullptr && !tviews::vstrip::CbOnTable(),
          "shelved: [Views] ThreeViews=1 in a build without it: one \"not in this build\" line, never configured or "
          "engaged, no pass callback");
  }
  {
    plod::g_notBuiltLogged = false;
    const auto boundary0 = ptiming::g_viewBoundary.load();
    StartReportCapture();
    plod::Apply(50);
    plod::Apply(50);
    const std::string log = StopReportCapture();
    Check(Count(log, "periph lod: not in this build") == 1 && !plod::g_slot && plod::g_pct.load() == 0 &&
              !plod::g_swapOn.load() && !plod::g_ready.load() && ptiming::g_viewBoundary.load() == boundary0,
          "shelved: [Model] PeripheralLodScale=50 in a build without the prototype: one \"not in this build\" line, "
          "nothing hooked, no swap");
    plod::Apply(0);
  }
  DeleteFileW(ini.c_str());
#endif
}

}  // namespace shelvedtest
