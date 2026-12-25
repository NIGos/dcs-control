#include "gpu.h"
#include "scene_cut.h"  // [Perception] SceneCutReset: Quad Views history reset on camera cuts
#include "left_cam.h"
#include "bench.h"
#include "profiler.h"
#include "timer_cache.h"
#include "d3dstate.h"
#include "collect_timing.h"
#include "task_timing.h"
#include "ng_build.h"  // NGModel.dll builds beyond the analysed one (2.9.32: moved RVAs, material layout)
// ng_build.h reads a vtable slot as DCS wrote it, also once one of our hooks replaced it (LayoutIs).
static const bool g_ngbSlotOriginal = (ngb::g_slotOriginal = &SlotOriginal, true);
#include "ownship_attachments.h"
#include "model_timing.h"
#include "shadow_pass.h"
// Quad-view frames (UpdateGazeAndCheckHold below), declared ahead of pass_timing.h: its top-level frame id.
std::atomic<uint64_t> g_quadFrame{0};
// The thread of the last quad-view frame (DCS's render thread; prefetch_fix.h PickNoSleepTid). 0 = none yet.
std::atomic<DWORD> g_quadTid{0};
#include "pass_timing.h"
#include "pass_ident.h"  // audit 2026-12-14: pass identity captured at execute time, for the pass reports' names
#include "thread_tuning.h"
#include <condition_variable>
#include <functional>
#include <thread>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <dxgi1_4.h>
#include <d3d11_4.h>  // R65: ID3D11Device5 / ID3D11Fence (cockpit mask: shared fence)
#include "deferred_rec.h"  // R15 A1: deferred-context worker pool of the shadow and G-buffer recorders
namespace {

bool NeedsTimerCache(const Config& cfg, bool engineOff, bool perceptionOnly) {
  return !engineOff && !perceptionOnly && ((cfg.shaderTimeCache && cfg.shaderTimeCacheUs > 0) ||
                                         cfg.taskClock || cfg.texDedupe || cfg.suiteBenchTimer);
}

// The installer ApplyTimerConfig calls (a test counts the deferred install with a stand-in).
bool (*g_timerInstall)(int periodUs) = timercache::Install;
void ApplyTimerConfig(bool startup) {
  const bool engineOff = g_engineOff.load();
  if (!timercache::g_orig && (startup || g_startInstallsDone.load()) &&
      NeedsTimerCache(g_cfg, engineOff, g_perceptionOnly.load()))
    g_timerInstall(g_cfg.shaderTimeCacheUs);
  if (!timercache::g_orig) return;
  timercache::g_periodUs = g_cfg.shaderTimeCacheUs;
  timercache::g_on = g_cfg.shaderTimeCache && g_cfg.shaderTimeCacheUs > 0 && !engineOff;
}

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------

using CollectFn = void(__fastcall*)(void* self, uint32_t count, uint8_t* infos, uint8_t* outs,
                                    void* taskQueue, uint32_t flags);
CollectFn g_origCollect = nullptr;
std::atomic<void*> g_scene{nullptr};
std::atomic<uint32_t> g_lastCollectFlags{0};  // last argument of collectSceneObjectsRenderables
// Finer culling partition: Scene.dll splits object parsing into
// min((min(threadsMax, arg) + 1) * 2, 16) contiguous chunks weighted by object
// count. Raising threadsMax to 8 and the argument to 7 yields the maximum of
// 16 chunks, so one chunk of heavy models delays the render thread less.
std::atomic<uint32_t> g_defaultThreadsMax{0};
// R63 U2: 1 = the running Scene.dll's collect function reads scene+0x40 and
// takes min(it, its last argument) (scenecheck::FindThreadsMaxUse, checked by
// Install); -1 = it does not: nothing writes +0x40 or raises the argument.
std::atomic<int> g_sceneLayout{0};
std::atomic<bool> g_threadsApplied{false};

struct ViewInfo {
  int index;
  Frustum fr;
  int role;     // 0 = other, 1 = peripheral, 2 = focus
  int partner;  // index of the paired focus view (peripheral only)
};

struct Patch {
  uint8_t* slot;    // address of CollectionInfo::clipVolume
  uint8_t* original;
};

size_t VectorCount(const uint8_t* vec) {
  auto b = *reinterpret_cast<uint8_t* const*>(vec);
  auto e = *reinterpret_cast<uint8_t* const*>(vec + 8);
  return (b && e > b) ? static_cast<size_t>(e - b) / sizeof(void*) : 0;
}

void DumpViews(uint32_t count, const uint8_t* infos, const std::vector<ViewInfo>& views) {
  Log("---- view dump: %u infos ----", count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* ci = infos + i * kCollectionInfoStride;
    uint16_t shading = *reinterpret_cast<const uint16_t*>(ci + kCiShadingModel);
    uint32_t tag = *reinterpret_cast<const uint32_t*>(ci + kCiViewportTag);
    const void* aux = *reinterpret_cast<void* const*>(ci + kCiAuxCallback);
    const uint8_t* vol = *reinterpret_cast<uint8_t* const*>(ci + kCiClipVolume);
    Log("[%u] shading=%u tag=%u aux=%p vol=%p", i, shading, tag, aux, vol);
    if (!vol) continue;
    int np = *reinterpret_cast<const int32_t*>(vol + kPlaneCount);
    Log("     planes=%d extra=%d distMax=%.1f excl=%llu", np,
        *reinterpret_cast<const int32_t*>(vol + kPlaneExtraCount),
        *reinterpret_cast<const double*>(vol + kVolDistanceMax),
        static_cast<unsigned long long>(*reinterpret_cast<const uint64_t*>(vol + kVolExclSize)));
    for (int p = 0; p < np && p < kMaxPlanes; ++p) {
      const double* d = reinterpret_cast<const double*>(vol + p * kPlaneStride);
      Log("       n=(%+.4f %+.4f %+.4f) d=%+.2f", d[0], d[1], d[2], d[3]);
    }
    const float* m = reinterpret_cast<const float*>(ci + kCiViewProj);
    Log("     vp row0 %+.3f %+.3f %+.3f %+.3f | row3 %+.3f %+.3f %+.3f %+.3f", m[0], m[1], m[2],
        m[3], m[12], m[13], m[14], m[15]);
    for (const ViewInfo& v : views) {
      if (v.index != static_cast<int>(i)) continue;
      if (!v.fr.valid) {
        Log("     frustum: not decoded");
        break;
      }
      const double r2d = 57.29577951308232;
      Log("     apex=(%.3f %.3f %.3f) fwd=(%+.3f %+.3f %+.3f) half=[%.1f %.1f %.1f %.1f] role=%d "
          "partner=%d",
          v.fr.apex.x, v.fr.apex.y, v.fr.apex.z, v.fr.forward.x, v.fr.forward.y, v.fr.forward.z,
          v.fr.halfAngle[0] * r2d, v.fr.halfAngle[1] * r2d, v.fr.halfAngle[2] * r2d,
          v.fr.halfAngle[3] * r2d, v.role, v.partner);
    }
  }
}

// Collections per collect call we classify and patch. It was 64: an F-4 cockpit
// scene has 68 (R24 12), so no call was classified, no quad frame counted, and
// every feature keyed on quad frames stood still. This is only a sanity bound.
constexpr uint32_t kMaxCollectInfos = 4096;

// The widths alone (Classify's rule) do not give one pair per eye with a focus view of about 60 % of the picture or more
// (53 to 75 % by the headset's field of view), nor with one eye's picture cut much smaller than the other's (Pimax's
// field of view per eye). Then by the eyes: a periphery view is the larger of two views from one eye position, the focus
// view the smaller, its centre inside the periphery's. By the image's area at distance 1, not by the angle: in a lopsided
// wide view a large focus view near the middle spans as many degrees as the whole. Taken only when that gives exactly two
// pairs of four different views; else Classify's result stays.
double ImageArea(const Frustum& f) { return Len(Cross(f.corners[1] - f.corners[0], f.corners[2] - f.corners[1])); }
int PairByEye(std::vector<ViewInfo>& views, int pairs) {
  int per[2] = {-1, -1}, foc[2] = {-1, -1}, n = 0;
  for (size_t i = 0; i < views.size(); ++i) {
    const Frustum& p = views[i].fr;
    if (!p.valid) continue;
    double bestDist = g_cfg.apexTolerance;
    int best = -1;
    for (size_t k = 0; k < views.size(); ++k) {
      const Frustum& f = views[k].fr;
      if (k == i || !f.valid || ImageArea(f) >= ImageArea(p) * 0.98) continue;
      if (Dot(f.centerDir, p.centerDir) < std::cos(p.meanHalfAngle)) continue;
      const double dist = Len(f.apex - p.apex);
      if (dist <= bestDist) bestDist = dist, best = static_cast<int>(k);
    }
    if (best < 0) continue;
    if (n == 2) return pairs;
    per[n] = static_cast<int>(i), foc[n++] = best;
  }
  if (n != 2 || foc[0] == foc[1] || per[0] == foc[1] || per[1] == foc[0]) return pairs;
  for (ViewInfo& v : views) v.partner = -1;
  for (int k = 0; k < 2; ++k) {
    views[per[k]].role = 1, views[per[k]].partner = foc[k];
    views[foc[k]].role = 2;
  }
  return 2;
}

// Classifies the views of one call into peripheral/focus pairs.
int Classify(uint32_t count, const uint8_t* infos, std::vector<ViewInfo>& views) {
  views.clear();
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* ci = infos + i * kCollectionInfoStride;
    if (*reinterpret_cast<const uint16_t*>(ci + kCiShadingModel) != 0) continue;
    if (*reinterpret_cast<void* const*>(ci + kCiAuxCallback)) continue;
    const uint8_t* vol = *reinterpret_cast<uint8_t* const*>(ci + kCiClipVolume);
    if (!vol) continue;
    ViewInfo v{static_cast<int>(i), DecodeFrustum(vol), 0, -1};
    views.push_back(v);
  }
  if (views.size() < 4) return 0;

  double widest = 0;
  for (auto& v : views)
    if (v.fr.valid && v.fr.meanHalfAngle > widest) widest = v.fr.meanHalfAngle;
  for (auto& v : views)
    if (v.fr.valid) v.role = (v.fr.meanHalfAngle < widest * g_cfg.focusRatio) ? 2 : 1;

  int pairs = 0;
  for (auto& p : views) {
    if (p.role != 1) continue;
    double bestDist = g_cfg.apexTolerance;
    int best = -1;
    for (size_t k = 0; k < views.size(); ++k) {
      const ViewInfo& f = views[k];
      if (f.role != 2) continue;
      double dist = Len(f.fr.apex - p.fr.apex);
      // The focus view must look somewhere inside the peripheral view.
      if (Dot(f.fr.centerDir, p.fr.centerDir) < std::cos(p.fr.meanHalfAngle)) continue;
      if (dist <= bestDist) {
        bestDist = dist;
        best = static_cast<int>(k);
      }
    }
    if (best >= 0) {
      p.partner = best;
      ++pairs;
    }
  }
  return pairs == 2 ? pairs : PairByEye(views, pairs);
}

// Quad-Views-Foveated blends the focus layer over the periphery with
// alpha = max(0.5, s.x * s.y), s = smoothstep ramps of width `smoothing` in
// focus texture coordinates. The focus is fully opaque only where both
// texcoords are in [smoothing, 1 - smoothing], i.e. |ndc| < 1 - 2 * smoothing.
std::atomic<double> g_qvSmoothing{-1.0};  // <0 = unknown
std::atomic<bool> g_qvfrLoaded{false};       // Quad-Views-Foveated layer present in DCS
std::atomic<double> g_keepOverride{-1.0};    // set live with Ctrl+Alt+PgUp/PgDn

double ReadQvfrSmoothing() {
  wchar_t base[MAX_PATH];
  if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) return -1;
  std::wstring path = std::wstring(base) + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log";
  // QVFR keeps its log open for writing: _wfopen_s would demand exclusive
  // read access and fail with a sharing violation.
  FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
  if (!f) return -1;
  std::string text;
  char buf[65536];
  size_t r;
  while ((r = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, r);
  fclose(f);
  size_t session = text.rfind("Session is using quad views");
  if (session == std::string::npos) return -1;
  size_t pos = text.find("Edge smoothing: ", session);
  size_t next = text.find("Session is using quad views", session + 1);
  if (pos == std::string::npos || (next != std::string::npos && pos > next)) return 0.0;  // not logged = off
  return atof(text.c_str() + pos + 16);
}

double EffectiveKeep() {
  if (g_keepOverride.load() >= 0) return Clamp(g_keepOverride.load(), 0.0, 1.0);
  if (g_cfg.keepFraction > 0) return Clamp(g_cfg.keepFraction, 0.0, 1.0);
  // Without QVFR the runtime composites the quad views itself (Pimax native)
  // and its edge blend is unknown: use the configured conservative value.
  if (!g_qvfrLoaded.load()) return Clamp(g_cfg.nativeKeepFraction, 0.0, 1.0);
  double sm = g_qvSmoothing.load();
  if (sm < 0) sm = 0.30;  // conservative until the log is read
  return Clamp(1.0 - 2.0 * sm - g_cfg.safetyNdc, 0.0, 1.0);
}

// Saccade detection. Gaze is measured relative to the head (dot products of
// the focus centre with the peripheral side planes), so head rotation alone
// does not count as a saccade.
std::mutex g_gazeMutex;
double g_prevGaze[2][4] = {};
bool g_havePrevGaze[2] = {};
std::atomic<uint64_t> g_holdUntil{0};
std::atomic<uint64_t> g_saccades{0};

bool UpdateGazeAndCheckHold(const std::vector<ViewInfo>& views) {
  uint64_t frame = ++g_quadFrame;
  g_quadTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
  double threshold = std::sin(g_cfg.saccadeDeg * 0.017453292519943295);
  bool saccade = false;
  {
    std::lock_guard<std::mutex> lock(g_gazeMutex);
    int eye = 0;
    for (const ViewInfo& v : views) {
      if (v.role != 1 || v.partner < 0 || eye >= 2) continue;
      const Frustum& fo = views[v.partner].fr;
      double g[4];
      for (int i = 0; i < 4; ++i) g[i] = Dot(fo.centerDir, v.fr.sides[i].n);
      if (g_havePrevGaze[eye])
        for (int i = 0; i < 4; ++i)
          if (std::fabs(g[i] - g_prevGaze[eye][i]) > threshold) saccade = true;
      memcpy(g_prevGaze[eye], g, sizeof(g));
      g_havePrevGaze[eye] = true;
      ++eye;
    }
  }
  if (saccade && g_cfg.saccadeHoldFrames > 0) {
    g_saccades++;
    g_holdUntil = frame + static_cast<uint64_t>(g_cfg.saccadeHoldFrames) - 1;
  }
  return frame <= g_holdUntil.load();
}

// W1 no-submit ([Water] SkipHiddenWater 3 / 4, w1_water.h): this frame's four HMD cameras, as DCS culls them, for the
// spatial guard. Written by the collect hook (Prepare, below) on the render thread before the frame's first pass, read
// by w1's first water pass of the same frame (g_quadFrame is both sides' frame id). Each camera is its view's
// image-plane corners at distance 1 along its forward axis, relative to its apex, in DCS's world axes (Frustum::corners,
// winding order). HMD view order: periphery left, periphery right, focus left, focus right (the two periphery views in
// collect order, each followed by its focus partner; the order DCS draws the views and w1 counts them, verified
// 2026-10-11 by gProj FOV and gViewInv). A seqlock, so a reader on another thread never takes a torn copy.
namespace w1cam {
struct Cam {
  bool ok = false;
  double c[4][3] = {};
};
std::atomic<bool> g_want{false};  // w1: a no-submit mode is on (nothing is written otherwise)
std::atomic<uint32_t> g_seq{0};
uint64_t g_frame = 0;
Cam g_cam[4];
inline void Publish(uint64_t frame, const Cam (&cams)[4]) {
  g_seq.fetch_add(1, std::memory_order_acq_rel);  // odd: being written
  g_frame = frame;
  for (int v = 0; v < 4; ++v) g_cam[v] = cams[v];
  g_seq.fetch_add(1, std::memory_order_acq_rel);
}
// The cameras of `frame`; false when the last snapshot is of another frame (or none, or being written).
inline bool Read(uint64_t frame, Cam (&out)[4]) {
  const uint32_t s0 = g_seq.load(std::memory_order_acquire);
  if (s0 & 1) return false;
  const uint64_t f = g_frame;
  for (int v = 0; v < 4; ++v) out[v] = g_cam[v];
  std::atomic_thread_fence(std::memory_order_acquire);
  return g_seq.load(std::memory_order_relaxed) == s0 && f == frame && s0 != 0;
}
// The last snapshot, whatever its frame (F9 water merge mode 2: TerrainParser runs before this frame's publish).
inline bool ReadLatest(Cam (&out)[4]) {
  const uint32_t s0 = g_seq.load(std::memory_order_acquire);
  if ((s0 & 1) || s0 == 0) return false;
  for (int v = 0; v < 4; ++v) out[v] = g_cam[v];
  std::atomic_thread_fence(std::memory_order_acquire);
  return g_seq.load(std::memory_order_relaxed) == s0;
}
}  // namespace w1cam

// R123 (focus_twin.h, [Model] FocusTwin): the classified views of each collect call (this frame's cameras, before
// the render graph runs). nullptr unless the focus twin is installed.
using CollectTapFn = void (*)(uint32_t count, const uint8_t* infos, const std::vector<ViewInfo>& views);
std::atomic<CollectTapFn> g_collectTap{nullptr};
// F9 (water_merge.h, [Water] FrustumLogEvery): the water-vs-main frustum instrument. nullptr unless the key is on.
std::atomic<CollectTapFn> g_waterTap{nullptr};
#include "contract_taps.h"  // frame contract ([Contract] Enable, contract_frame.h): the taps its sources call

// Swaps in replacement volumes. Returns the number of patched views.
void Prepare(uint32_t count, uint8_t* infos, Patch* patches, size_t maxPatches, int* pairsOut,
             int* patchedOut, std::vector<ViewInfo>& views) {
  int pairs = Classify(count, infos, views);
  *pairsOut = pairs;
  if (const CollectTapFn tap = g_collectTap.load(std::memory_order_acquire)) tap(count, infos, views);
  if (const CollectTapFn ct = fcttap::g_collect.load(std::memory_order_acquire)) ct(count, infos, views);  // contract
  if (const CollectTapFn wt = g_waterTap.load(std::memory_order_acquire)) wt(count, infos, views);  // F9 water frustum
  if (g_dumpsLeft.load() > 0 && views.size() >= 4) {
    if (g_dumpsLeft.fetch_sub(1) > 0) DumpViews(count, infos, views);
  }
  if (pairs < 1) return;
  bool hold = UpdateGazeAndCheckHold(views);
  // Camera cut detection (scene_cut.h): the left periphery's camera.
  for (const ViewInfo& v : views)
    if (v.role == 1 && v.fr.valid) {
      const double pos[3] = {v.fr.apex.x, v.fr.apex.y, v.fr.apex.z};
      const double fwd[3] = {v.fr.forward.x, v.fr.forward.y, v.fr.forward.z};
      scenecut::OnCamera(pos, fwd);
      leftcam::Put(pos);
      break;
    }
  // W1 no-submit's spatial guard: the four HMD cameras of this frame (w1cam above). Not ok unless both periphery views
  // have a focus partner and every frustum decoded: w1 then draws the views.
  if (w1cam::g_want.load(std::memory_order_relaxed)) {
    w1cam::Cam cams[4];
    const ViewInfo* per[2] = {};
    int np = 0;
    for (const ViewInfo& v : views)
      if (v.role == 1 && v.partner >= 0 && np < 2) per[np++] = &v;
    if (np == 2) {
      const ViewInfo* hmd[4] = {per[0], per[1], &views[per[0]->partner], &views[per[1]->partner]};
      for (int k = 0; k < 4; ++k) {
        if (!hmd[k]->fr.valid) continue;
        cams[k].ok = true;
        for (int i = 0; i < 4; ++i)
          cams[k].c[i][0] = hmd[k]->fr.corners[i].x, cams[k].c[i][1] = hmd[k]->fr.corners[i].y,
          cams[k].c[i][2] = hmd[k]->fr.corners[i].z;
      }
    }
    w1cam::Publish(g_quadFrame.load(std::memory_order_relaxed), cams);
  }
  if (!g_enabled.load() || g_faulted.load() || g_perceptionOnly.load(std::memory_order_relaxed)) return;
  const bool hole = g_debugHole.load();
  if (hold && !hole) return;
  const double keep = EffectiveKeep();
  if (keep <= 0.0 && !hole) return;

  int& n = *patchedOut;
  for (const ViewInfo& v : views) {
    if (static_cast<size_t>(n) >= maxPatches) break;
    const Frustum* excl = nullptr;
    bool shrink = true;
    if (v.role == 1 && v.partner >= 0) {
      excl = &views[v.partner].fr;
    } else if (hole && v.role == 2) {
      excl = &v.fr;  // debug: hide everything fully inside the focus frustum
      shrink = false;
    }
    if (!excl) continue;

    uint8_t* ci = infos + v.index * kCollectionInfoStride;
    uint8_t* src = *reinterpret_cast<uint8_t**>(ci + kCiClipVolume);
    uint8_t block[kPlaneBlockSize];
    BuildExclusionBlock(block, *excl, shrink ? keep : 1.0);

    uint64_t key = (static_cast<uint64_t>(*reinterpret_cast<uint32_t*>(ci + kCiViewportTag)) << 8) |
                   static_cast<uint64_t>(v.index);
    uint8_t* dst = AcquireVolume(key);
    if (!dst || !MakeVolumeWithExclusion(dst, src, block)) continue;
    // DCS culls every pass of a view (depth prepass, G-buffer, forward,
    // transparent...) in the same call, and passes of one view share one
    // ClippingVolume so Scene.dll culls them once. Swap the volume of all of
    // them: consistent results across passes and the sharing is preserved.
    for (uint32_t i = 0; i < count && static_cast<size_t>(n) < maxPatches; ++i) {
      uint8_t* other = infos + i * kCollectionInfoStride;
      if (*reinterpret_cast<uint8_t**>(other + kCiClipVolume) != src) continue;
      patches[n].slot = other + kCiClipVolume;
      patches[n].original = src;
      *reinterpret_cast<uint8_t**>(other + kCiClipVolume) = dst;
      ++n;
    }
  }
}

