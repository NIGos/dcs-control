// R122 (docs/research/R122_dlss_per_view_preset.md): an OPTIONAL per-view DLSS preset. LOSSY, opt-in, off by default.
//
// DCS creates four DLSS-SR features per mission load (periphery 604x596->1040x1028 twice, then focus
// 1176x1164->2028x2004 twice with the user's Quad Views settings) and gives all four the same render-preset hint. Keys:
//   [DLSS] PeripheryPreset = 0 (default: nothing installed, DCS's DLSS untouched) | a preset letter (A-F, J-M) | its NGX
//          number (E = 5, K = 11, M = 13). The periphery features get that preset. R121 measured E (the last CNN
//          preset) at about half the cost of M/K in the periphery: -0.31 ms per frame with the focus left at M.
//   [DLSS] FocusPreset = 0 (default: the focus features keep what DCS / the driver give them) | a letter / number as above.
//          Works with or without PeripheryPreset: each preset on its own (0.7.4; before, only while PeripheryPreset was
//          set). With FocusPreset alone the periphery keeps DCS's / the driver's preset.
//   [DLSS] IgnoreDriverPreset = 0 (default) | 1: while PeripheryPreset or FocusPreset is set, hide the NVIDIA driver profile's forced
//          DLSS-SR preset (NVIDIA App > DLSS Override - Model presets) from DLSS inside DCS, and give every feature an
//          explicit preset instead (periphery: PeripheryPreset; focus: FocusPreset, else the driver's own preset). ONLY
//          POSSIBLE WHEN DcsQvCull STARTS BEFORE DCS INITIALISES NGX (see "Driver override" below); with today's Lua-hook
//          load order it never is, and the key only logs why. Never writes the driver profile.
//
// Hook point. The driver's NGX core (_nvngx.dll, loaded by dx11backend's static NGX loader through the NGXCore registry
// path) exports NVSDK_NGX_D3D11_CreateFeature. We detour that export inline (14-byte absolute jump to a persistent
// stub, the pose_sweep.h / alloc_slab.h scheme: code and target pointer on separate pages, the patch written with every
// other thread suspended, an earlier payload's patch found again and reused after a hot reload). When another program
// already hooked the export with a 5-byte jmp rel32 (Cheeky's DLSS layer MinHooks it before DcsQvCull starts), only
// that jump is redirected to our stub and our trampoline continues to its old destination ("chained"). In the detour, for
// NVSDK_NGX_Feature_SuperSampling only: read OutWidth/OutHeight through the parameter object's virtual Get, classify
// the view by its output size, Set the six DLSS.Hint.Render.Preset.* values for a class that has a preset, call the
// original, log one line. The core is the same whichever nvngx_dlss.dll it then loads (DCS's 310.2.1 or the driver's
// OTA 310.9.16 under the "latest DLL" override), so the DLL swap does not matter.
//
// View identification. Quad Views (QVFR) logs "Recommended peripheral resolution: WxH" and "Recommended focus
// resolution: WxH" in %LOCALAPPDATA%\Quad-Views-Foveated\Quad-Views-Foveated.log when DCS's OpenXR session starts.
// DCS's DLSS output size is the view size (times DCS's own pixel density: [DLSS] DcsPixelDensity, default 1, AtDensity), so
// a feature whose output matches the periphery size (within 2 px) is periphery and one matching the focus size is focus.
// The sizes are used only when the QVFR layer is loaded in this process and the log was written since this process
// started; anything else (no QVFR, stereo VR, 2D, a size that matches neither, sizes that do not make sense) leaves the
// feature untouched and is logged. A headset whose two eyes have images of different sizes (GitHub #78): the bundled
// Quad Views (patch 0044) adds ", right eye WxH" to both lines, and each class takes either eye's size. Without that
// text the right eye has the left one's sizes.
//
// When it applies. DCS never releases its DLSS features (R82), so a change applies at the NEXT MISSION LOAD (when DCS
// creates its four features). The kill input (Tick's `killed`: toggle_dlss.flag, worker.inc TickDlssParts; since 0.7.4
// not the engine kill switch), a key set back to 0 and a payload stop make the hook pass-through: DCS's own hint again
// from the next mission load. The worker ticks this in PerceptionOnly too: none of it is an engine optimization.
//
// Driver override (R121 1.1, R122 3; measured with the R122 harness run as DCS.exe). The DLSS snippet (nvngx_dlss.dll,
// or the driver's OTA copy) reads the DRS setting NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION (0x10E41DF3) itself,
// through NvAPI (nvapi_QueryInterface -> NvAPI_DRS_GetSetting, implemented in nvapi64_impl.dll), ONCE, inside
// NVSDK_NGX_D3D11_Init, and caches it for every feature of the process. A value other than off / default wins over the
// app hint ("Using DRS Overridden Preset M"): with the user's NVIDIA App "DLSS Override - Model presets = M" for DCS,
// our hint alone is ignored. DCS initialises NGX at renderer start, about 25 s before the Lua hook loads DcsQvCull. So:
//   - the driver profile is READ (read-only NvAPI DRS: session, load, find application, get setting) once, and every
//     creation line says whether it forces a preset; a one-time warning tells the user where to change it.
//   - IgnoreDriverPreset=1 can only act if it is in place before NGX initialises: then it detours NvAPI_DRS_GetSetting's
//     implementation inline (same scheme), and a read of 0x10E41DF3 BY A DLSS MODULE (the caller's module is the
//     snippet: nvngx_dlss*.dll or a file under an NGX models folder) returns NVAPI_SETTING_NOT_FOUND (what a profile
//     without the setting returns). Every other read, of any setting, by any other module, is passed through unchanged.
//     Since the snippet then ignores the driver for all four features, the CreateFeature hook makes the driver's
//     preset explicit on every feature we have no other preset for (the focus with FocusPreset=0: still M). Nothing is
//     written to the driver profile, no NvAPI_DRS_Set*/Save* is ever called, nothing persists past the process; the
//     "latest DLL" override (0x10E41E01, read by the NGX core) is not touched. When NGX is already up as the payload
//     starts (today: always), nothing is installed and the reason is logged.
//
// R130: [DLSS] Instrument = 0 (default) | 1 (dev): READ-ONLY lifetime counters for DCS's DLSS features (creations
// with their cost, evaluations, releases per handle; summaries in DcsQvCull.log). See the "R130" section below.
//
// R132: [DLSS] ReleaseIdleSets = 0 (default) | 1 (opt-in): RELEASE DCS's DLSS feature sets that DCS never evaluates
// again (R131: the first of the two sets DCS creates at every load, and the previous load's sets; about 0.66 GB of
// private memory each, which NGX reuses for the next creations). [DLSS] ReleaseAfterEvals = N (default 300): every
// handle of the newest set must have been evaluated N times since the last mission event before an older set goes.
// It needs R130's lifetime tracking and turns it on (without the summaries). See the "R132" section below.
//
// Safety. Everything we do inside DCS's call runs under SEH; a fault leaves the feature as DCS asked. An unknown NGX
// core / NvAPI build (a prologue our decoder does not accept, a foreign patch), a missing module or export: nothing
// installed, logged once. Keys 0 (PeripheryPreset, Instrument, ReleaseIdleSets, ForceAutoExposure, EdgeRepair,
// EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass): nothing installed at all. [DLSS] ForceAutoExposure
// installs the CreateFeature hook (next mission load); [DLSS] EdgeRepair or any of the injection's keys the
// CreateFeature and evaluate hooks (live; dlss_repair.h).
//
// Included once from main.cpp inside its anonymous namespace (features.inc); the R122 harness includes it standalone
// (it then supplies Log and patch_threads.h).
// Needs (included by main.cpp before its anonymous namespace): <windows.h>, <d3d11.h>, <string>, <vector>, <atomic>,
// <mutex>, <algorithm>, <cstdlib>, <intrin.h>.
#pragma once
#include "dlss_keys.h"   // the [DLSS] edge repair / injection keys: defaults and ranges
#include "dlss_masks.h"  // the masks of DCS's draws the injection reads (fixation_depth.h writes them)

namespace dlssv {

#include "dlss_views/detour.inc"  // NGX's parameter object and names; the detour of a function by its first bytes
#include "dlss_views/presets.inc"  // The preset per view: the driver's override, the view sizes, the decision
// ---- R130: DLSS feature lifetime instrumentation (READ-ONLY; [DLSS] Instrument=1, dev key, default 0) -------------
// R127 saw DCS create two full sets of four DLSS features (P, P, F, F) about 7 ms apart at every mission load, all from
// the same dx11backend call site, and never release any (R119: +1.1 GB private memory per restart). Two facts before
// any release can be considered: (1) is the first set ever evaluated once the second exists, (2) what one feature
// costs. With the key on:
//   - NVSDK_NGX_D3D11_EvaluateFeature (the core has no _C export: the static loader's EvaluateFeature_C lands here
//     too) and NVSDK_NGX_D3D11_ReleaseFeature are detoured (the R122 scheme), pure pass-through: after the original
//     returns, the evaluation is counted on the handle's entry (first / last time, count, count since the handle's set
//     was superseded); a successful release marks the entry released (DCS is not expected to release any).
//   - Each DLSS-SR creation (the R122 CreateFeature hook) gets an entry: handle, NGX id, class, its creation set and
//     mission load. A load is a run of creations less than 1 s apart; inside a load a new set starts when an output
//     size seen in the current set comes back after another size (P,P,F,F,P,... -> the second P starts set 2). A new
//     set supersedes every earlier live entry.
//   - Around each creation: DXGI local-segment CurrentUsage of DCS's adapter (from the context DCS passes), the
//     process's private bytes, and DLSS's own VRAM figure (NGX_DLSS_GET_STATS: the snippet's DLSSGetStatsCallback,
//     called on a capability parameter block of our own, never on DCS's) before and after; the deltas are appended
//     to the create line, and the per-set totals are logged when the load closes (2 s after its last creation).
//   - A summary every 10 s and at each mission load (before the new load's first creation): per set, the
//     evaluations since the last summary and the time since the last evaluation of each live handle; older sets with
//     no evaluation since they were superseded are flagged IDLE, any that are still evaluated are flagged STILL
//     EVALUATED; plus what the later opt-in release rule would say (observation only, nothing is released). A summary
//     with nothing new after an idle one is skipped.
// Nothing is changed: no NGX call on DCS's handles or parameters, no ReleaseFeature, no reuse. The kill switch and
// key 0 stop the counting (the detours stay, pass-through). The key works with or without the [DLSS] preset keys;
// with Instrument=0 and PeripheryPreset=0 nothing is installed at all.
using EvalFn = int(__cdecl*)(void* ctx, const void* handle, const NgxParam* params, void* callback);
using ReleaseFn = int(__cdecl*)(void* handle);
using CapParamsFn = int(__cdecl*)(NgxParam** out);
using StatsCbFn = int(__cdecl*)(NgxParam* params);

namespace life {
#include "dlss_views/feature_life.inc"  // DLSS features followed from creation to release; idle sets released
#include "dlss_repair.h"
#include "dlss_views/feature_hooks.inc"  // The evaluate and release hooks
}  // namespace life
#include "dlss_views/control.inc"  // The create hook, the driver's settings hook, install and Tick
#include "dlss_repair_tick.h"
// Worker tick, [DLSS] ForceAutoExposure (the CreateFeature hook alone; applies at the next mission load).
inline void TickAutoExposure(bool autoExposure, bool killed) {
  g_autoExposure.store(autoExposure && !killed, std::memory_order_relaxed);
  if (autoExposure != g_autoExpLogged) {
    g_autoExpLogged = autoExposure;
    Log("dlss views: ForceAutoExposure %s (applies at the next mission load)", autoExposure ? "on" : "off");
  }
  // ForceAutoExposure needs only the CreateFeature hook.
  if (autoExposure && !killed && g_createState.load() == 0) TryInstallCreate();
}
// Worker tick, the per-view presets (R122: PeripheryPreset, FocusPreset, IgnoreDriverPreset) and the lifetime
// instrumentation / idle-set release (R130 / R132): their hooks, logs and the view sizes.
inline void TickPresets(int periph, int focus, bool ignore, bool killed, bool instrument, bool release, int releaseAfter) {
  if ((periph < 0 || focus < 0) && !g_badKeyLogged) {
    g_badKeyLogged = true;
    Log("dlss views: [DLSS] %s is not a preset this build accepts (0, A-F, J-M or their NGX numbers); treated as 0",
        periph < 0 ? "PeripheryPreset" : "FocusPreset");
  }
  periph = periph > 0 ? periph : 0;
  focus = focus > 0 ? focus : 0;
  // Either preset on its own (0.7.4: FocusPreset no longer needs PeripheryPreset).
  const bool any = periph > 0 || focus > 0;
  const bool was = g_periph.load() > 0 || g_focus.load() > 0;
  g_periph = periph, g_focus = focus, g_ignore = ignore && any, g_killed = killed;
  if (g_createState.load() == 1) KeepChained(&g_create, g_chainWatch[0]);
  if (life::g_evalState.load() == 1) KeepChained(&life::g_eval, g_chainWatch[1]);
  if (life::g_releaseState.load() == 1) KeepChained(&life::g_release, g_chainWatch[2]);
  // R130: the CreateFeature hook carries the creation side of the instrumentation, so it is installed for either key.
  const bool track = instrument || release;  // R132: releasing needs the tracking
  if ((track || any) && !life::g_guardBase) life::GuardAdopt();  // R132: an earlier payload's released handles
  if (track || life::g_on.load() || life::g_key || life::g_relKey) {
    if (track) life::g_verbose = instrument, life::g_relKey = release;  // (the install lines' wording)
    if (track && g_createState.load() == 0) TryInstallCreate();
    if (track && g_createState.load() == 1) life::Install();
    life::Tick(instrument, killed, release, releaseAfter);
  }
  if (!any) {
    if (was && !g_offLogged)
      Log("dlss views: off; %s again from the next mission load",
          HiddenThisSession() ? "the driver profile's preset (made explicit)" : "DCS's own preset hint");
    g_offLogged = true;
    return;
  }
  if (g_offLogged) {
    g_offLogged = false;
    Log("dlss views: on: periphery preset %s, focus %s, IgnoreDriverPreset=%d (applies at the next mission load)",
        periph ? PresetName(static_cast<uint32_t>(periph)) : "unchanged",
        focus ? PresetName(static_cast<uint32_t>(focus)) : "unchanged", ignore ? 1 : 0);
  } else if (periph != g_loggedPeriph || focus != g_loggedFocus) {
    Log("dlss views: changed live: periphery preset %s, focus %s (applies at the next mission load)",
        periph ? PresetName(static_cast<uint32_t>(periph)) : "unchanged",
        focus ? PresetName(static_cast<uint32_t>(focus)) : "unchanged");
  }
  g_loggedPeriph = periph, g_loggedFocus = focus;
  if (g_drsState.load() == 0) ReadDrs();
  if (ignore && g_getSettingState.load() == 0 && g_drsState.load() == 1) TryInstallGetSetting();  // before NGX, or never
  if (g_createState.load() == 0) TryInstallCreate();
  WarnOnce();
  try {
    RefreshSizes();
  } catch (...) {
  }
}
// Worker tick (about once per second). killed: the DLSS parts' own kill input (worker.inc TickDlssParts, toggle_dlss.flag),
// never the engine kill switch. periph / focus: the parsed keys (-1 = a value we cannot use). instrument: R130
// [DLSS] Instrument (read-only lifetime counters). release / releaseAfter: R132 [DLSS] ReleaseIdleSets /
// ReleaseAfterEvals. density: [DLSS] DcsPixelDensity. Nothing is installed while PeripheryPreset, FocusPreset,
// Instrument, ReleaseIdleSets, ForceAutoExposure, EdgeRepair, EdgeRepairLightMotion, EdgeRepairParticles and
// EdgeRepairGlass are 0.
void Tick(int periph, int focus, bool ignore, bool killed, bool instrument = false, bool release = false,
          int releaseAfter = static_cast<int>(life::kRuleMinEvals), bool autoExposure = false, const RepairConfig& rc = RepairConfig{},
          double density = 1) {
  if (const double d = UsableDensity(density); d != g_density.exchange(d))
    Log("dlss views: DCS's pixel density %.2f: its DLSS sizes are Quad Views' times that", d);
  TickRepair(rc, killed, instrument);
  TickAutoExposure(autoExposure, killed);
  TickPresets(periph, focus, ignore, killed, instrument, release, releaseAfter);
}

// Payload stop: both hooks pass-through (the patches and their pages stay for the next payload).
void Stop() {
  Release(&g_create);
  Release(&g_getSetting);
  life::NoteNoMore("at the payload stop");  // R132: no release from here on
  life::StopHooks();  // R130 pass-through; R132: the guard filters when released handles are guarded
  // [DLSS] EdgeRepair and the injection: their textures, shaders and queries, once no evaluation of ours runs
  // (Release only: free-threaded). An evaluation still inside after 500 ms keeps them: a leak, never a use after free.
  life::drep::g_on.store(false);
  life::drep::g_injOn.store(false);
  for (int i = 0; i < 500 && life::g_inFlight.load(std::memory_order_seq_cst) != 0; ++i) Sleep(1);
  LogRepairSummary("payload stop");  // (only when a part ran this session)
  // Never beside the worker's idle release or our own use in EvalHook (both hold the lock only briefly, never
  // across NGX).
  AcquireSRWLockExclusive(&life::drep::g_evalLock);
  if (life::g_inFlight.load(std::memory_order_seq_cst) == 0) {
    life::drep::ReleaseHeldSeh();
    life::drep::ReleaseAll();
  }
  life::drep::CloseCheekyStatus();  // (After reads it only under the lock, and g_on is off now)
  ReleaseSRWLockExclusive(&life::drep::g_evalLock);
}

}  // namespace dlssv
