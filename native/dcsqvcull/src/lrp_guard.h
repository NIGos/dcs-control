// Left + right periphery in one pass (lever "lrp", lr-periphery PLAN.md stream S8): fallbacks, kill switch and the
// start-up self-test. Nothing here draws a game frame: it decides, per frame, whether the pairing may run, counts what
// the frame drew paired and what fell back to the stock path, and proves once per session on the real device that a
// single-pass stereo draw of a known shader equals two stock draws byte for byte.
//
// The decision (Guard::BeginFrame, render thread, once per frame before the first draw):
//   - off and latched for the session: the self-test failed or could not run, no NVIDIA single-pass stereo with a
//     full second position (SetUnsupported), a contained fault, a clone draw asked for with stereo off (Latch);
//   - off this frame (first that applies): the lever's key 0, the engine kill switch, PerceptionOnly, the F10 map /
//     menu / loading (no culled Quad Views world frame, or no G-buffer sort since the last frame-heap reset: R61 /
//     R73's graph-wide guard, gbrec::EntryVectorFresh), a view count other than 4, left and right periphery sizes
//     unequal or changed (a resize), a frame gap over kGapMs (a load or hitch);
//   - waiting: kSteadyMs (10 s) of such good frames in a row before any NVAPI object exists (the self-test is the
//     first; a resize asks for the 10 s again, the copy targets are rebuilt: TargetsGen), then the self-test, then
//     kResumeFrames good frames after any other off frame.
// The verdict holds for the whole frame (a latch from any thread ends it at once: Engaged()). Refusal = the stock
// path: the caller draws every draw stock while Engaged() is false and counts it (NoteStock); no draw is dropped.
//
// Rules this file enforces for the wiring (S9): SPS state only on the immediate context (BeginStereo refuses any
// other), a clone is never drawn with stereo off (CloneDrawOk false = draw stock; asking outside a stereo block
// latches the lever off), NVAPI objects only after 10 s of steady frames (SelfTestDue).
//
// The self-test (SelfTest): Prepare (any thread, CPU: compile the known DCS-shaped shaders, clone them with the
// left + right row list), Issue (render thread, the immediate context, between frames: every binding it touches is
// saved and put back; nothing waits), Poll (each frame: an event query, then the read-back compare). Any byte that
// differs, an empty slice, a wrong view index, a refused stereo mode or no answer within opts.maxPolls = lever off
// for the session.
#pragma once

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <atomic>
#include <string>
#include <vector>

#include "nvapi_sps_min.h"
#include "per_eye_pass.h"

namespace lrpguard {

constexpr uint64_t kSteadyMs = 10000;    // good frames in a row before the first NVAPI object (and after a resize)
constexpr uint32_t kResumeFrames = 3;    // good frames in a row before pairing again after any other off frame
constexpr uint64_t kGapMs = 250;         // a longer frame interval (a load, a hitch) is an off frame
constexpr uint32_t kMaxLogPerWindow = 12;  // transition lines per window (WindowLine); the rest are counted

// Why the pairing is off this frame.
enum Off : int {
  kOffNone = 0,
  kOffLatched,     // latched for the session (LatchWhy)
  kOffNoSps,       // latched: no NVIDIA single-pass stereo with a full second position
  kOffKey,         // the lever's key is 0
  kOffKill,        // the engine kill switch
  kOffPerception,  // PerceptionOnly
  kOffF10,         // no culled world frame or no G-buffer sort since the last heap reset (F10 map, menu, loading)
  kOffViews,       // DCS culled other than 4 views
  kOffSize,        // periphery sizes unequal, unknown or changed this frame
  kOffGap,         // frame interval over kGapMs
  kOffSteady,      // fewer than kSteadyMs of good frames (start, after a resize)
  kOffSelfTest,    // the self-test is due or running
  kOffResume,      // fewer than kResumeFrames good frames since the last off frame
  kOffCount
};
inline const char* OffName(int o) {
  static const char* const n[kOffCount] = {"on",          "latched",        "no single-pass stereo", "key 0",
                                           "kill switch", "PerceptionOnly", "F10 map / menu / loading",
                                           "view count",  "periphery size", "frame gap",
                                           "steady wait", "self-test",      "resume hold"};
  return o >= 0 && o < kOffCount ? n[o] : "?";
}
inline const char* OffKey(int o) {  // short, for the status and window lines
  static const char* const n[kOffCount] = {"on",   "latched", "nosps", "key",    "kill",  "perc",  "f10",
                                           "views", "size",   "gap",   "steady", "test",  "resume"};
  return o >= 0 && o < kOffCount ? n[o] : "?";
}

// Why a draw went the stock way (a refusal: the caller drew it once per eye, as DCS does).
enum Stock : int {
  kSkGuard = 0,  // the lever is off this frame (OffReason)
  kSkShader,     // the vertex shader has no clone (S1's refusal list: per-view branch / LOD, opcode, ...)
  kSkGpu,        // the clone is on the GPU-mismatch list (S4)
  kSkPs,         // the pixel shader needs a view-select clone it does not have (S7)
  kSkPass,       // the pass is not paired (S6's per-pass switch, deferred-context pass left stock)
  kSkState,      // pipeline state the pairing does not take (GS/HS/DS or stream-out bound, targets, viewports: S2)
  kSkStereo,     // the stereo block or the clone draw was refused (BeginStereo / CloneDrawOk)
  kSkCount
};
inline const char* StockKey(int s) {
  static const char* const n[kSkCount] = {"guard", "shader", "gpu", "ps", "pass", "state", "stereo"};
  return s >= 0 && s < kSkCount ? n[s] : "?";
}

enum SelfTestState : int { kStNotRun = 0, kStDue, kStRunning, kStPass, kStFail };
inline const char* SelfTestName(int s) {
  static const char* const n[5] = {"not run", "due", "running", "PASS", "FAIL"};
  return s >= 0 && s < 5 ? n[s] : "?";
}

// One frame's inputs, gathered by the wiring before the frame's first draw.
struct FrameIn {
  uint64_t nowMs = 0;         // a millisecond clock (GetTickCount64, or QPC in ms)
  bool keyOn = false;         // the lever's key (S6's config)
  bool engineOff = false;     // g_engineOff (Alt+Shift+F11, bench mode 11, the suite's A/B)
  bool perceptionOnly = false;
  bool quadFrame = false;     // g_quadFrame advanced since the previous BeginFrame (a culled Quad Views world frame)
  bool sortFresh = false;     // gbrec::EntryVectorFresh() (R73: a G-buffer sort since the last frame-heap reset)
  int views = 0;              // HMD views DCS culled this frame (4 with Quad Views)
  uint32_t lw = 0, lh = 0;    // left periphery render size
  uint32_t rw = 0, rh = 0;    // right periphery render size
};

// R61 / R73 as one rule: a frame drawn without a culled world frame or on vectors no sort rebuilt since the last
// frame-heap reset is the F10 map, a menu or a loading screen.
inline bool F10Like(bool quadFrame, bool sortFresh) { return !quadFrame || !sortFresh; }

using LogFn = void (*)(const char* line);

class Guard {
 public:
  // ---- the frame's verdict (render thread) ----
  bool BeginFrame(const FrameIn& in) {
    RollCounters();
    const bool gap = lastMs_ && (in.nowMs < lastMs_ || in.nowMs - lastMs_ > kGapMs);
    lastMs_ = in.nowMs;
    const bool sizeOk = in.lw && in.lh && in.lw == in.rw && in.lh == in.rh;
    bool resized = false;
    if (sizeOk && (!haveSize_ || in.lw != sizeW_ || in.lh != sizeH_)) {
      resized = haveSize_;
      haveSize_ = true;
      sizeW_ = in.lw, sizeH_ = in.lh;
      targetsGen_.fetch_add(1, std::memory_order_relaxed);
    }
    int off = kOffNone;
    const int lk = latchKind_.load(std::memory_order_acquire);
    if (lk != kOffNone) off = lk;
    else if (!in.keyOn) off = kOffKey;
    else if (in.engineOff) off = kOffKill;
    else if (in.perceptionOnly) off = kOffPerception;
    else if (F10Like(in.quadFrame, in.sortFresh)) off = kOffF10;
    else if (in.views != 4) off = kOffViews;
    else if (!sizeOk || resized) off = kOffSize;
    else if (gap) off = kOffGap;
    if (off != kOffNone) {
      okFrames_ = 0;
      // Before the self-test passed every off frame restarts the 10 s; after it, only a size change or an unknown /
      // unequal size does (also behind another reason: a resize in the F10 map still asks for the 10 s).
      if (st_ != kStPass || resized || !sizeOk) steadyArmed_ = false;
    } else {
      ++okFrames_;
      if (!steadyArmed_) steadyArmed_ = true, steadySince_ = in.nowMs;
      if (in.nowMs - steadySince_ < kSteadyMs) {
        off = kOffSteady;
      } else if (st_ == kStNotRun) {
        st_ = kStDue;
        off = kOffSelfTest;
        Say("lr periphery guard: %llu ms of steady frames, the self-test is due",
            static_cast<unsigned long long>(in.nowMs - steadySince_));
      } else if (st_ == kStDue || st_ == kStRunning) {
        off = kOffSelfTest;
      } else if (okFrames_ < kResumeFrames) {
        off = kOffResume;
      }
    }
    lastIn_ = in;
    const bool on = off == kOffNone;
    const bool was = frameOn_.load(std::memory_order_relaxed);
    frameOn_.store(on, std::memory_order_release);
    offReason_ = off;
    ++winFrames_;
    ++winOff_[off];
    if (on != was) {
      ++winTransitions_;
      if (on)
        Say("lr periphery guard: ON (%ux%u per view, target set %u)", sizeW_, sizeH_, TargetsGen());
      else
        Say("lr periphery guard: off (%s)", OffName(off));
    }
    return on;
  }
  // This frame's verdict, minus a latch since (any thread).
  bool Engaged() const {
    return frameOn_.load(std::memory_order_acquire) && latchKind_.load(std::memory_order_acquire) == kOffNone;
  }
  int OffReason() const {
    const int lk = latchKind_.load(std::memory_order_acquire);
    return lk != kOffNone ? lk : offReason_;
  }
  uint32_t GoodFrames() const { return okFrames_; }
  // Bumped whenever the periphery size is first seen or changes: the slice arrays and copies (S2) are rebuilt.
  uint32_t TargetsGen() const { return targetsGen_.load(std::memory_order_relaxed); }

  // ---- the self-test's place in it (render thread) ----
  // True when the wiring may start the self-test now (it is due and this frame is otherwise good).
  bool SelfTestDue() const { return st_ == kStDue && offReason_ == kOffSelfTest && !Latched(); }
  int SelfTestStateNow() const { return st_; }
  void SelfTestStarted() {
    if (st_ == kStDue) st_ = kStRunning;
  }
  // The verdict. A failure latches the lever off for the session.
  void SelfTestDone(bool pass, const char* detail) {
    if (st_ != kStRunning && st_ != kStDue) return;
    st_ = pass ? kStPass : kStFail;
    SayAlways("lr periphery guard: self-test %s: %s", pass ? "PASS" : "FAIL", detail ? detail : "");
    if (!pass) LatchAs(kOffLatched, "the start-up self-test failed");
  }
  // No NVIDIA adapter, no nvapi64.dll, no single-pass stereo with XYZW: off for the session.
  void SetUnsupported(const char* why) {
    if (st_ == kStDue || st_ == kStRunning) st_ = kStFail;
    LatchAs(kOffNoSps, why ? why : "no single-pass stereo");
  }

  // ---- faults (any thread) ----
  void Latch(const char* why) { LatchAs(kOffLatched, why); }
  bool Latched() const { return latchKind_.load(std::memory_order_acquire) != kOffNone; }
  const char* LatchWhy() const {
    const char* w = latchWhy_.load(std::memory_order_acquire);
    return w ? w : "";
  }

  // ---- the stereo block (render thread) ----
  void SetImmediate(const void* ctx) { immediate_ = ctx; }
  // The wiring turns single-pass stereo on only after this returns true, and off before EndStereo.
  bool BeginStereo(const void* ctx) {
    if (!Engaged() || !ctx || ctx != immediate_ || inStereo_) {
      ++stereoRefused_;
      return false;
    }
    inStereo_ = true;
    stereoCtx_ = ctx;
    return true;
  }
  void EndStereo(const void* ctx) {
    if (inStereo_ && ctx == stereoCtx_) inStereo_ = false, stereoCtx_ = nullptr;
  }
  bool InStereo() const { return inStereo_; }
  // Before every clone draw. False = draw the stock way; asking outside a stereo block on the immediate context is a
  // wiring fault and latches the lever off (a clone is never drawn with stereo off).
  bool CloneDrawOk(const void* ctx) {
    if (inStereo_ && ctx && ctx == stereoCtx_ && Engaged()) return true;
    ++cloneRefused_;
    if (!inStereo_ || ctx != stereoCtx_) LatchAs(kOffLatched, "a clone draw was asked for outside a stereo block");
    return false;
  }

  // ---- counters (any thread; summed per frame at BeginFrame) ----
  void NotePaired(uint32_t n = 1) { curPaired_.fetch_add(n, std::memory_order_relaxed); }
  void NoteStock(int why, uint32_t n = 1) {
    if (why < 0 || why >= kSkCount) why = kSkState;
    curStock_[why].fetch_add(n, std::memory_order_relaxed);
  }
  uint64_t LastPaired() const { return lastPaired_; }
  uint64_t LastStock(int why) const { return why >= 0 && why < kSkCount ? lastStock_[why] : 0; }

  // ---- text ----
  // The previous frame in one line (the status line): "lrp on | paired 812, stock 140 (shader 90, pass 50)".
  int StatusLine(char* buf, size_t n) const {
    uint64_t stock = 0;
    for (uint64_t s : lastStock_) stock += s;
    const int off = OffReason();
    int k = snprintf(buf, n, "lrp %s%s%s | paired %llu, stock %llu", off == kOffNone ? "on" : "off (",
                     off == kOffNone ? "" : OffName(off), off == kOffNone ? "" : ")",
                     static_cast<unsigned long long>(lastPaired_), static_cast<unsigned long long>(stock));
    if (k < 0 || static_cast<size_t>(k) >= n) return k;
    bool any = false;
    for (int s = 0; s < kSkCount; ++s) {
      if (!lastStock_[s]) continue;
      const int w = snprintf(buf + k, n - k, "%s%s %llu", any ? ", " : " (", StockKey(s),
                             static_cast<unsigned long long>(lastStock_[s]));
      if (w < 0 || static_cast<size_t>(k + w) >= n) return k;
      k += w, any = true;
    }
    if (any && static_cast<size_t>(k + 1) < n) buf[k++] = ')', buf[k] = 0;
    return k;
  }
  // The window since the last reset (the 10-s log line): frames on / off by reason, draws per frame by kind, the
  // self-test, the transition lines (and how many were not logged).
  int WindowLine(char* buf, size_t n, bool reset) {
    std::string s;
    char b[160];
    const double f = winFrames_ ? static_cast<double>(winFrames_) : 1.0;
    snprintf(b, sizeof(b), "lr periphery guard: on %llu of %llu frames", static_cast<unsigned long long>(winOff_[0]),
             static_cast<unsigned long long>(winFrames_));
    s += b;
    bool any = false;
    for (int o = 1; o < kOffCount; ++o) {
      if (!winOff_[o]) continue;
      snprintf(b, sizeof(b), "%s%s %llu", any ? ", " : " (off: ", OffKey(o), static_cast<unsigned long long>(winOff_[o]));
      s += b, any = true;
    }
    if (any) s += ")";
    snprintf(b, sizeof(b), "; per frame paired %.1f, stock", static_cast<double>(winPaired_) / f);
    s += b;
    for (int k = 0; k < kSkCount; ++k) {
      snprintf(b, sizeof(b), " %s %.1f", StockKey(k), static_cast<double>(winStock_[k]) / f);
      s += b;
    }
    snprintf(b, sizeof(b), "; self-test %s; stereo refused %llu, clone refused %llu; transitions %llu (%llu not logged)",
             SelfTestName(st_), static_cast<unsigned long long>(stereoRefused_),
             static_cast<unsigned long long>(cloneRefused_), static_cast<unsigned long long>(winTransitions_),
             static_cast<unsigned long long>(winSuppressed_));
    s += b;
    if (Latched()) s += std::string("; latched: ") + LatchWhy();
    if (reset) ResetWindow();
    return snprintf(buf, n, "%s", s.c_str());
  }
  // bit 0 key on (last frame), 1 engaged, 2 latched, 3 self-test passed, 4 self-test failed, 5 no single-pass
  // stereo, bits 8-15 the off reason.
  uint32_t StatusBits() const {
    const int off = OffReason();
    return (lastIn_.keyOn ? 1u : 0u) | (Engaged() ? 2u : 0u) | (Latched() ? 4u : 0u) | (st_ == kStPass ? 8u : 0u) |
           (st_ == kStFail ? 16u : 0u) | (off == kOffNoSps ? 32u : 0u) | (static_cast<uint32_t>(off) << 8);
  }
  void SetLog(LogFn f) { log_ = f; }
  uint64_t WindowFrames() const { return winFrames_; }
  uint64_t WindowOff(int o) const { return o >= 0 && o < kOffCount ? winOff_[o] : 0; }
  uint64_t WindowPaired() const { return winPaired_; }
  uint64_t WindowStock(int k) const { return k >= 0 && k < kSkCount ? winStock_[k] : 0; }
  uint64_t WindowLogged() const { return winLogged_; }
  uint64_t WindowSuppressed() const { return winSuppressed_; }

 private:
  void RollCounters() {
    lastPaired_ = curPaired_.exchange(0, std::memory_order_relaxed);
    winPaired_ += lastPaired_;
    for (int k = 0; k < kSkCount; ++k) {
      lastStock_[k] = curStock_[k].exchange(0, std::memory_order_relaxed);
      winStock_[k] += lastStock_[k];
    }
  }
  void ResetWindow() {
    winFrames_ = winPaired_ = winTransitions_ = winLogged_ = winSuppressed_ = 0;
    for (auto& o : winOff_) o = 0;
    for (auto& k : winStock_) k = 0;
  }
  void LatchAs(int kind, const char* why) {
    int expect = kOffNone;
    if (!latchKind_.compare_exchange_strong(expect, kind, std::memory_order_acq_rel)) return;  // the first reason stays
    latchWhy_.store(why, std::memory_order_release);
    SayAlways("lr periphery guard: OFF for this session (%s)", why ? why : "");
  }
  // Transition lines: at most kMaxLogPerWindow per window, the rest counted (a toggle storm cannot flood the log).
  template <class... A>
  void Say(const char* fmt, A... a) {
    if (winLogged_ >= kMaxLogPerWindow) {
      ++winSuppressed_;
      return;
    }
    ++winLogged_;
    SayAlways(fmt, a...);
  }
  // The session's verdicts (a latch, the self-test): always logged, at most a few per session.
  template <class... A>
  void SayAlways(const char* fmt, A... a) {
    if (!log_) return;
    char b[640];
    snprintf(b, sizeof(b), fmt, a...);
    log_(b);
  }

  LogFn log_ = nullptr;
  std::atomic<int> latchKind_{kOffNone};
  std::atomic<const char*> latchWhy_{nullptr};
  std::atomic<bool> frameOn_{false};
  std::atomic<uint32_t> targetsGen_{0};
  int offReason_ = kOffKey;
  int st_ = kStNotRun;
  uint64_t lastMs_ = 0, steadySince_ = 0;
  bool steadyArmed_ = false;
  uint32_t okFrames_ = 0;
  bool haveSize_ = false;
  uint32_t sizeW_ = 0, sizeH_ = 0;
  FrameIn lastIn_;
  const void* immediate_ = nullptr;
  const void* stereoCtx_ = nullptr;
  bool inStereo_ = false;
  uint64_t stereoRefused_ = 0, cloneRefused_ = 0;
  std::atomic<uint64_t> curPaired_{0};
  std::atomic<uint64_t> curStock_[kSkCount] = {};
  uint64_t lastPaired_ = 0, lastStock_[kSkCount] = {};
  uint64_t winFrames_ = 0, winPaired_ = 0, winStock_[kSkCount] = {}, winOff_[kOffCount] = {};
  uint64_t winTransitions_ = 0, winLogged_ = 0, winSuppressed_ = 0;
};

// ---------------------------------------------------------------------------
// The start-up self-test
// ---------------------------------------------------------------------------
// The known shader: DCS-shaped (TerrainContext at b11, the position from the view-projection rows 20-23, a LOD row
// picked by a clamped index, an instance offset), its pixel shader reads a per-view constant (cb0 row 0: the view's
// number lands in target 0, so a wrong view index shows). Cloned with pep::kTcViewRowsLr (the left + right row list)
// by the same patchers the pairing uses.
inline const char kSelfTestHlsl[] = R"(
cbuffer cPerFrame : register(b6) { float4 gFrame[4]; };
cbuffer TerrainContext : register(b11) { float4 tc[136]; };
cbuffer cView : register(b0) { float4 viewConst[2]; };
struct VSIn { float3 pos : POSITION; float2 uv : TEXCOORD0; uint iid : SV_InstanceID; };
struct VSOut { float4 pos : SV_Position; float3 wpos : TEXCOORD0; float2 uv : TEXCOORD1; };
VSOut vs(VSIn i) {
  VSOut o;
  int l = max(min((int)gFrame[3].z, 3), 0);
  float3 p = i.pos * gFrame[0].w + gFrame[0].xyz + tc[45 + l].xyz * (float)i.iid;
  float4 w = float4(p, 1);
  o.pos = float4(dot(w, tc[20]), dot(w, tc[21]), dot(w, tc[22]), dot(w, tc[23]));
  o.wpos = p;
  o.uv = i.uv;
  return o;
}
struct PO { uint4 o0 : SV_Target0; float4 o1 : SV_Target1; float4 o2 : SV_Target2; };
PO ps(VSOut i) {
  PO o;
  o.o0 = uint4(viewConst[0].z, 0, 0, 0xC0DE);
  o.o1 = float4(i.wpos, i.pos.w);
  o.o2 = float4(i.pos.xyz, viewConst[0].x * i.uv.x + viewConst[0].y);
  return o;
}
)";

// The left periphery's TerrainContext rows (census pair 1 of per_eye_pass_test.h, R26; the camera rows and the
// view-projection), the right one = these with the view-projection's x offset and depth row moved (eyes 64 mm apart:
// the x offset and the camera distance differ).
inline const uint32_t kStCamRows[12] = {0x3e52294c, 0x3c9da20b, 0x3f7a8083, 0x416be36c, 0x3e8161de, 0x3f770152,
                                        0xbd9367a0, 0x410ea8b0, 0x3f720e0e, 0xbe862ab3, 0xbe45cc40, 0x3f84da88};
inline const uint32_t kStVpRows[16] = {0x3f47dedb, 0x00000000, 0x3e4880cb, 0x00000000, 0x00000000, 0x3f4a678c,
                                       0x3a86d904, 0x00000000, 0x3eb0d4e8, 0xbd14a09f, 0x3f39e547, 0x413b6b8f,
                                       0x3e4d961e, 0x3f433948, 0xbd69e728, 0x40e19e5d};
inline void MakeSelfTestTc(int view, float skew, uint8_t* tc) {
  memset(tc, 0, pep::kTcBytes);
  memcpy(tc, kStCamRows, 48);
  memcpy(tc + 16 * 23, kStCamRows + 8, 16);  // the clip w row = camera row 2
  float z[4] = {0, 0, 0, 0.02f};
  memcpy(tc + 16 * 16, kStVpRows, 32);
  memcpy(tc + 16 * 20, kStVpRows + 8, 32);
  const float size[4] = {0, 0, 256.0f, 160.0f};
  memcpy(tc + 16 * 44, size, 16);
  for (int l = 0; l < 4; ++l) {
    const float lod[4] = {3.0f + l, 1.0f, 2.0f - l, 0};
    memcpy(tc + 16 * (45 + l), lod, 16);
  }
  if (view == 1) {
    float* f = reinterpret_cast<float*>(tc);
    f[20 * 4 + 3] += 1.75f + skew;  // the right eye's x offset (clip x shift)
    f[16 * 4 + 2] = -f[16 * 4 + 2];   // the mirrored projection centre
    z[3] = 0.0201f;                   // the camera distance
    for (int k = 0; k < 4; ++k) f[0 * 4 + 3] += 0.064f;  // camera row: the eye position
  }
  memcpy(tc + 16 * 22, z, 16);
}

struct SelfTestOpts {
  bool fakeSps = false;   // WARP / no NVIDIA: the paired pass drawn as two stock draws (the plumbing and the compare)
  int corrupt = 0;        // tests: 1 one byte of the paired read-back flipped, 2 a wrong right-eye context paired
  uint32_t maxPolls = 600;  // polls (frames) without the GPU's answer before the self-test fails
};

struct SelfTestResult {
  bool pass = false;
  char detail[512] = {};
  uint32_t covered[2] = {}, stockCovered[2] = {}, wrongView[2] = {};
  uint64_t diff[2] = {};    // texels with any byte different (colour 0-2, depth, stencil)
  uint32_t polls = 0;
  double issueMs = 0;       // CPU time of Issue (the render thread's cost)
};

// The adapter's vendor and user-mode driver version, from the device.
inline bool AdapterInfo(ID3D11Device* dev, uint32_t* vendor, uint16_t ver[4], wchar_t* name, size_t nameLen) {
  IDXGIDevice* dx = nullptr;
  IDXGIAdapter* ad = nullptr;
  bool ok = false;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && dx &&
      SUCCEEDED(dx->GetAdapter(&ad)) && ad) {
    DXGI_ADAPTER_DESC d = {};
    ad->GetDesc(&d);
    *vendor = d.VendorId;
    if (name && nameLen) wcsncpy_s(name, nameLen, d.Description, _TRUNCATE);
    LARGE_INTEGER umd = {};
    if (SUCCEEDED(ad->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
      ver[0] = HIWORD(umd.HighPart), ver[1] = LOWORD(umd.HighPart), ver[2] = HIWORD(umd.LowPart), ver[3] = LOWORD(umd.LowPart);
    }
    ok = true;
  }
  if (ad) ad->Release();
  if (dx) dx->Release();
  return ok;
}

// NVIDIA's single-pass stereo with a full second position on this device: binds the entry points (nvapi64.dll,
// loaded if DCS has not), queries the support. False + why: the guard's SetUnsupported. Creates no NVAPI object.
inline bool BindSps(ID3D11Device* dev, nvsps::Api& api, char* why, size_t whyLen) {
  uint32_t vendor = 0;
  uint16_t ver[4] = {};
  if (!AdapterInfo(dev, &vendor, ver, nullptr, 0) || vendor != 0x10de) {
    snprintf(why, whyLen, "not an NVIDIA adapter (vendor 0x%04x)", vendor);
    return false;
  }
  HMODULE m = GetModuleHandleW(L"nvapi64.dll");
  if (!m) m = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);  // the driver's, never DCS's folder
  const int b = nvsps::Bind(m, api);
  if (b != 0) {
    snprintf(why, whyLen, "NVAPI entry points not bound (step %d)", b);
    return false;
  }
  nvsps::QuerySps q = {nvsps::kQuerySpsVer, 0};
  const int qs = api.query(dev, &q);
  if (qs != nvsps::kOk || (q.bits & (nvsps::kSpsBit | nvsps::kSpsXyzwBit)) != (nvsps::kSpsBit | nvsps::kSpsXyzwBit)) {
    snprintf(why, whyLen, "single-pass stereo with XYZW not supported (status %d, bits 0x%x)", qs, q.bits);
    return false;
  }
  return true;
}

// d3dcompiler_47.dll's D3DCompile from the system folder (as color_pass.h).
inline pD3DCompile LoadCompiler() {
  wchar_t sys[MAX_PATH];
  if (!GetSystemDirectoryW(sys, MAX_PATH)) return nullptr;
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  return m ? reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(m, "D3DCompile"))) : nullptr;
}

// Every binding the self-test touches, saved before and put back exactly after.
struct StSaved {
  static constexpr UINT kCb = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
  static constexpr UINT kVp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
  ID3D11InputLayout* il = nullptr;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ID3D11Buffer* vb = nullptr;
  UINT vbStride = 0, vbOffset = 0;
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOffset = 0;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* dsh = nullptr;
  ID3D11Buffer *vsCb[kCb] = {}, *psCb[kCb] = {};
  UINT vsFirst[kCb] = {}, vsNum[kCb] = {}, psFirst[kCb] = {}, psNum[kCb] = {};
  bool cb1 = false;
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT sref = 0;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT mask = 0;
  ID3D11RasterizerState* rs = nullptr;
  D3D11_VIEWPORT vp[kVp] = {};
  UINT nvp = 0;
  D3D11_RECT sc[kVp] = {};
  UINT nsc = 0;
  ID3D11Predicate* pred = nullptr;
  BOOL predValue = FALSE;

  // False (nothing saved): an OM UAV or a stream-out target is bound; try at another frame boundary.
  bool Save(ID3D11DeviceContext* c) {
    ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT] = {};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, D3D11_PS_CS_UAV_REGISTER_COUNT, u);
    bool busy = false;
    for (auto*& p : u)
      if (p) busy = true, p->Release(), p = nullptr;
    ID3D11Buffer* so[D3D11_SO_BUFFER_SLOT_COUNT] = {};
    c->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT, so);
    for (auto*& p : so)
      if (p) busy = true, p->Release(), p = nullptr;
    if (busy) return false;
    c->IAGetInputLayout(&il);
    c->IAGetPrimitiveTopology(&topo);
    c->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
    c->IAGetIndexBuffer(&ib, &ibFmt, &ibOffset);
    c->VSGetShader(&vs, nullptr, nullptr);
    c->PSGetShader(&ps, nullptr, nullptr);
    c->GSGetShader(&gs, nullptr, nullptr);
    c->HSGetShader(&hs, nullptr, nullptr);
    c->DSGetShader(&dsh, nullptr, nullptr);
    ID3D11DeviceContext1* c1 = nullptr;
    if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
      cb1 = true;
      c1->VSGetConstantBuffers1(0, kCb, vsCb, vsFirst, vsNum);
      c1->PSGetConstantBuffers1(0, kCb, psCb, psFirst, psNum);
      c1->Release();
    } else {
      c->VSGetConstantBuffers(0, kCb, vsCb);
      c->PSGetConstantBuffers(0, kCb, psCb);
    }
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
    c->OMGetDepthStencilState(&dss, &sref);
    c->OMGetBlendState(&bs, bf, &mask);
    c->RSGetState(&rs);
    nvp = kVp;
    c->RSGetViewports(&nvp, vp);
    nsc = kVp;
    c->RSGetScissorRects(&nsc, sc);
    c->GetPredication(&pred, &predValue);
    return true;
  }
  // The highest bound slot + 1.
  template <class T>
  static UINT Span(T* const* a, UINT n) {
    while (n && !a[n - 1]) --n;
    return n;
  }
  void Restore(ID3D11DeviceContext* c) {
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(topo);
    c->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
    c->IASetIndexBuffer(ib, ibFmt, ibOffset);
    c->VSSetShader(vs, nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
    c->GSSetShader(gs, nullptr, 0);
    c->HSSetShader(hs, nullptr, 0);
    c->DSSetShader(dsh, nullptr, 0);
    ID3D11DeviceContext1* c1 = nullptr;
    if (cb1 && SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
      // A null slot's first / count are 0: a valid (empty) range for the call.
      c1->VSSetConstantBuffers1(0, kCb, vsCb, vsFirst, vsNum);
      c1->PSSetConstantBuffers1(0, kCb, psCb, psFirst, psNum);
      c1->Release();
    } else {
      c->VSSetConstantBuffers(0, kCb, vsCb);
      c->PSSetConstantBuffers(0, kCb, psCb);
    }
    c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
    c->OMSetDepthStencilState(dss, sref);
    c->OMSetBlendState(bs, bf, mask);
    c->RSSetState(rs);
    c->RSSetViewports(nvp, vp);
    c->RSSetScissorRects(nsc, sc);
    c->SetPredication(pred, predValue);
    Drop();
  }
  void Drop() {
    auto rel = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    rel(il), rel(vb), rel(ib), rel(vs), rel(ps), rel(gs), rel(hs), rel(dsh), rel(dsv), rel(dss), rel(bs), rel(rs), rel(pred);
    for (auto*& p : vsCb) rel(p);
    for (auto*& p : psCb) rel(p);
    for (auto*& p : rtv) rel(p);
  }
};

class SelfTest {
 public:
  static constexpr UINT kW = 256, kH = 160;  // one periphery view (both the same size, as left and right are)
  ~SelfTest() { Release(); }

  // CPU only, any thread: compile the known shaders, clone them with the left + right row list. False + why.
  bool Prepare(pD3DCompile compile, char* why, size_t whyLen) {
    vsStock_.clear(), psStock_.clear();
    if (!compile) return snprintf(why, whyLen, "no shader compiler (d3dcompiler_47.dll)"), false;
    if (!CompileOne(compile, "vs", "vs_5_0", vsStock_, why, whyLen) ||
        !CompileOne(compile, "ps", "ps_5_0", psStock_, why, whyLen))
      return false;
    pep::PatchOpts lr;
    lr.rows = pep::kTcViewRowsLr, lr.nRows = sizeof(pep::kTcViewRowsLr) / sizeof(pep::kTcViewRowsLr[0]);
    vsClone_ = pep::PatchVsDualPosition(vsStock_.data(), vsStock_.size(), lr);
    if (vsClone_.why != pep::kPwOk || vsClone_.viewVaryings != 0)
      return snprintf(why, whyLen, "the vertex-shader patcher refused the known shader (%s, view varyings 0x%x)",
                      pep::PatchWhyName(vsClone_.why), vsClone_.viewVaryings), false;
    static const pep::ViewRow kViewConstRows[] = {{0, 0xf}};
    static const pep::PsViewBuffer kViewConst[] = {{0, kViewConstRows, 1}};
    pep::PsPatchOpts pso;
    pso.bufs = kViewConst, pso.nBufs = 1;
    psClone_ = pep::PatchPsViewSelect(psStock_.data(), psStock_.size(), pso);
    if (psClone_.why != pep::kPwOk)
      return snprintf(why, whyLen, "the pixel-shader patcher refused the known shader (%s)", pep::PatchWhyName(psClone_.why)),
             false;
    prepared_ = true;
    return true;
  }
  bool Prepared() const { return prepared_; }
  const pep::PatchResult& VsClone() const { return vsClone_; }

  // Render thread, on the IMMEDIATE context, between DCS's frames (no pass open). Creates the resources and the
  // NVAPI clone (with !opts.fakeSps: api must be bound by BindSps), draws stock and paired, queues the read-back and
  // puts every binding back. 1 issued (Poll from the next frame), 0 not now (an OM UAV or stream-out bound: try at
  // the next frame boundary), -1 failed (why; the verdict is FAIL).
  int Issue(ID3D11Device* dev, ID3D11DeviceContext* ctx, const nvsps::Api* api, const SelfTestOpts& opts, char* why,
            size_t whyLen) {
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    if (issued_) return snprintf(why, whyLen, "issued twice"), -1;
    if (!prepared_) return snprintf(why, whyLen, "not prepared"), -1;
    if (!opts.fakeSps && (!api || !api->ok())) return snprintf(why, whyLen, "NVAPI not bound"), -1;
    opts_ = opts;
    StSaved sv;
    if (!sv.Save(ctx)) return snprintf(why, whyLen, "an OM UAV or stream-out target is bound"), 0;
    const int r = Draw(dev, ctx, api, why, whyLen);
    sv.Restore(ctx);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    issueMs_ = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(fq.QuadPart);
    if (r < 0) {
      Release();
      return -1;
    }
    issued_ = true;
    polls_ = 0;
    return 1;
  }

  // Each frame after Issue (render thread): 0 the GPU has not answered, 1 the verdict is in `res`.
  int Poll(ID3D11DeviceContext* ctx, SelfTestResult& res) {
    if (!issued_) return 0;
    ++polls_;
    const HRESULT q = ctx->GetData(done_, nullptr, 0, polls_ % 32 == 0 ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (q != S_OK) {
      if (polls_ < opts_.maxPolls) return 0;
      res = SelfTestResult();
      res.polls = polls_, res.issueMs = issueMs_;
      snprintf(res.detail, sizeof(res.detail), "no answer from the GPU in %u frames", polls_);
      Release();
      return 1;
    }
    Compare(ctx, res);
    res.polls = polls_, res.issueMs = issueMs_;
    Release();
    return 1;
  }

  void Release() {
    for (Set& s : set_) s.Drop();
    for (auto*& p : staging_) Rel(p);
    Rel(done_), Rel(vsStock_o_), Rel(vsClone_o_), Rel(psStock_o_), Rel(psClone_o_), Rel(layout_), Rel(vbuf_), Rel(ibuf_);
    Rel(cbL_), Rel(cbR_), Rel(cbRBad_), Rel(cbInject_), Rel(cbFrame_), Rel(cbView_), Rel(cbPsInject_), Rel(dss_), Rel(rs_);
    issued_ = false;
  }

 private:
  template <class T>
  static void Rel(T*& p) {
    if (p) p->Release();
    p = nullptr;
  }
  static bool CompileOne(pD3DCompile compile, const char* entry, const char* target, std::vector<uint8_t>& out, char* why,
                         size_t whyLen) {
    ID3DBlob *code = nullptr, *err = nullptr;
    const HRESULT hr = compile(kSelfTestHlsl, sizeof(kSelfTestHlsl) - 1, "lrp_selftest", nullptr, nullptr, entry, target, 0,
                               0, &code, &err);
    if (FAILED(hr) || !code) {
      snprintf(why, whyLen, "the known %s shader does not compile: %s", entry,
               err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
    out.assign(p, p + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
    return true;
  }

  // Three colour targets (DCS's G-buffer formats: uint, float) and DCS's depth (R32G8X24, depth + stencil), two
  // slices each; RTV / DSV per slice and for both.
  struct Set {
    ID3D11Texture2D* tex[4] = {};
    ID3D11RenderTargetView* all[3] = {};
    ID3D11RenderTargetView* slice[2][3] = {};
    ID3D11DepthStencilView* dsvAll = nullptr;
    ID3D11DepthStencilView* dsvSlice[2] = {};
    void Drop() {
      for (auto*& p : tex) Rel(p);
      for (auto*& p : all) Rel(p);
      for (auto& s : slice)
        for (auto*& p : s) Rel(p);
      Rel(dsvAll);
      for (auto*& p : dsvSlice) Rel(p);
    }
  };
  static constexpr DXGI_FORMAT kFmt[3] = {DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                          DXGI_FORMAT_R32G32B32A32_FLOAT};
  static bool MakeSet(ID3D11Device* dev, Set& t) {
    for (int c = 0; c < 3; ++c) {
      D3D11_TEXTURE2D_DESC d = {kW, kH, 1, 2, kFmt[c], {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.tex[c]))) return false;
      D3D11_RENDER_TARGET_VIEW_DESC rv = {};
      rv.Format = kFmt[c];
      rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      rv.Texture2DArray.ArraySize = 2;
      if (FAILED(dev->CreateRenderTargetView(t.tex[c], &rv, &t.all[c]))) return false;
      for (UINT s = 0; s < 2; ++s) {
        rv.Texture2DArray.FirstArraySlice = s;
        rv.Texture2DArray.ArraySize = 1;
        if (FAILED(dev->CreateRenderTargetView(t.tex[c], &rv, &t.slice[s][c]))) return false;
      }
    }
    D3D11_TEXTURE2D_DESC d = {kW, kH, 1, 2, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT,
                              D3D11_BIND_DEPTH_STENCIL, 0, 0};
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.tex[3]))) return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    dv.Texture2DArray.ArraySize = 2;
    if (FAILED(dev->CreateDepthStencilView(t.tex[3], &dv, &t.dsvAll))) return false;
    for (UINT s = 0; s < 2; ++s) {
      dv.Texture2DArray.FirstArraySlice = s;
      dv.Texture2DArray.ArraySize = 1;
      if (FAILED(dev->CreateDepthStencilView(t.tex[3], &dv, &t.dsvSlice[s]))) return false;
    }
    return true;
  }

  int Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const nvsps::Api* api, char* why, size_t whyLen) {
    auto buffer = [&](UINT bytes, UINT bind, const void* data) {
      D3D11_BUFFER_DESC bd = {bytes, D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
      D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
      ID3D11Buffer* b = nullptr;
      dev->CreateBuffer(&bd, data ? &sd : nullptr, &b);
      return b;
    };
    // A grid in front of the camera: view coordinates (x, y, depth) taken back to the world (camera rows transposed).
    float cam[12];
    memcpy(cam, kStCamRows, 48);
    constexpr int kN = 32;
    std::vector<float> vb;
    std::vector<uint16_t> ib;
    for (int y = 0; y <= kN; ++y)
      for (int x = 0; x <= kN; ++x) {
        const float u = -1.0f + 2.0f * x / kN, w = -1.0f + 2.0f * y / kN;
        const float view[3] = {u * 12.0f - cam[3], w * 12.0f - cam[7], 20.0f + 8.0f * ((x * 7 + y * 13) % 11) / 11.0f - cam[11]};
        float vtx[5] = {0, 0, 0, static_cast<float>(x) / kN, static_cast<float>(y) / kN};
        for (int k = 0; k < 3; ++k) vtx[k] = cam[k] * view[0] + cam[4 + k] * view[1] + cam[8 + k] * view[2];
        vb.insert(vb.end(), vtx, vtx + 5);
      }
    for (int y = 0; y < kN; ++y)
      for (int x = 0; x < kN; ++x) {
        const uint16_t a = static_cast<uint16_t>(y * (kN + 1) + x), b = a + 1, c = static_cast<uint16_t>(a + kN + 1), d = c + 1;
        const uint16_t tri[6] = {a, b, c, b, d, c};
        ib.insert(ib.end(), tri, tri + 6);
      }
    uint8_t tcL[pep::kTcBytes], tcR[pep::kTcBytes], tcRBad[pep::kTcBytes];
    MakeSelfTestTc(0, 0.0f, tcL);
    MakeSelfTestTc(1, 0.0f, tcR);
    MakeSelfTestTc(1, 0.004f, tcRBad);  // corrupt 2: a right eye the paired pass did not get
    std::vector<float> inject((vsClone_.rows.size() + 1) * 4, 0.0f);  // row i = the right eye's row rows[i]; last x = mask
    const uint8_t* tcPaired = opts_.corrupt == 2 ? tcRBad : tcR;
    for (size_t i = 0; i < vsClone_.rows.size(); ++i) memcpy(&inject[i * 4], tcPaired + 16 * vsClone_.rows[i], 16);
    const uint32_t vmask = pep::PackViewportMasks(1, 2);
    memcpy(&inject[vsClone_.rows.size() * 4], &vmask, 4);
    const float frame[16] = {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2.0f, 0};
    const float vcL[8] = {0.25f, 1.5f, 0.0f, 0.0f, 0, 0, 0, 0}, vcR[8] = {0.75f, -2.0f, 1.0f, 0.0f, 0, 0, 0, 0};
    std::vector<float> psInject(psClone_.rows.size() * 8, 0.0f);  // rows 2i / 2i+1: view 0 / view 1 of (cb, row)
    for (size_t i = 0; i < psClone_.rows.size(); ++i) {
      const uint32_t row = psClone_.rows[i].second;
      if (psClone_.rows[i].first != 0 || row > 1) return snprintf(why, whyLen, "pixel-shader clone reads an unknown row"), -1;
      memcpy(&psInject[i * 8], vcL + 4 * row, 16);
      memcpy(&psInject[i * 8 + 4], vcR + 4 * row, 16);
    }

    vbuf_ = buffer(static_cast<UINT>(vb.size() * 4), D3D11_BIND_VERTEX_BUFFER, vb.data());
    ibuf_ = buffer(static_cast<UINT>(ib.size() * 2), D3D11_BIND_INDEX_BUFFER, ib.data());
    cbL_ = buffer(pep::kTcBytes, D3D11_BIND_CONSTANT_BUFFER, tcL);
    cbR_ = buffer(pep::kTcBytes, D3D11_BIND_CONSTANT_BUFFER, tcR);
    cbRBad_ = buffer(pep::kTcBytes, D3D11_BIND_CONSTANT_BUFFER, tcRBad);
    cbInject_ = buffer(static_cast<UINT>(inject.size() * 4), D3D11_BIND_CONSTANT_BUFFER, inject.data());
    cbFrame_ = buffer(64, D3D11_BIND_CONSTANT_BUFFER, frame);
    cbView_ = buffer(32, D3D11_BIND_CONSTANT_BUFFER, vcL);
    cbPsInject_ = psInject.empty() ? nullptr : buffer(static_cast<UINT>(psInject.size() * 4), D3D11_BIND_CONSTANT_BUFFER, psInject.data());
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;  // DCS's reversed depth
    dsd.StencilEnable = TRUE;
    dsd.StencilReadMask = dsd.StencilWriteMask = 0xff;
    dsd.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    dsd.BackFace = dsd.FrontFace;
    dev->CreateDepthStencilState(&dsd, &dss_);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    dev->CreateRasterizerState(&rd, &rs_);
    const D3D11_INPUT_ELEMENT_DESC il[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                           {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev->CreateInputLayout(il, 2, vsStock_.data(), vsStock_.size(), &layout_);
    dev->CreateVertexShader(vsStock_.data(), vsStock_.size(), nullptr, &vsStock_o_);
    dev->CreatePixelShader(psStock_.data(), psStock_.size(), nullptr, &psStock_o_);
    if (!opts_.fakeSps) {
      dev->CreatePixelShader(psClone_.blob.data(), psClone_.blob.size(), nullptr, &psClone_o_);
      nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                      nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
      nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
      const int cs = api->createVsEx(dev, vsClone_.blob.data(), vsClone_.blob.size(), nullptr, &args, &vsClone_o_);
      if (cs != nvsps::kOk || !vsClone_o_) return snprintf(why, whyLen, "CreateVertexShaderEx refused the clone (status %d)", cs), -1;
      if (!psClone_o_) return snprintf(why, whyLen, "the pixel-shader clone was not created"), -1;
    }
    D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    dev->CreateQuery(&qd, &done_);
    if (!MakeSet(dev, set_[0]) || !MakeSet(dev, set_[1]) || !vbuf_ || !ibuf_ || !cbL_ || !cbR_ || !cbRBad_ || !cbInject_ ||
        !cbFrame_ || !cbView_ || !dss_ || !rs_ || !layout_ || !vsStock_o_ || !psStock_o_ || !done_)
      return snprintf(why, whyLen, "the self-test's resources were not created"), -1;
    for (int s = 0; s < 2; ++s)
      for (int c = 0; c < 4; ++c) {
        D3D11_TEXTURE2D_DESC d;
        set_[s].tex[c]->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &staging_[s * 4 + c])))
          return snprintf(why, whyLen, "the read-back textures were not created"), -1;
      }

    // Our own pipeline from here (Issue saved DCS's and puts it back).
    ID3D11Buffer* nullCb[StSaved::kCb] = {};
    ctx->VSSetConstantBuffers(0, StSaved::kCb, nullCb);
    ctx->PSSetConstantBuffers(0, StSaved::kCb, nullCb);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->SetPredication(nullptr, FALSE);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    const float zero[4] = {0, 0, 0, 0};
    for (Set& t : set_) {
      for (int c = 0; c < 3; ++c) ctx->ClearRenderTargetView(t.all[c], zero);
      ctx->ClearDepthStencilView(t.dsvAll, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
    }
    const UINT stride = 20, off = 0;
    ctx->IASetInputLayout(layout_);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, &vbuf_, &stride, &off);
    ctx->IASetIndexBuffer(ibuf_, DXGI_FORMAT_R16_UINT, 0);
    ctx->VSSetConstantBuffers(6, 1, &cbFrame_);
    ctx->PSSetConstantBuffers(0, 1, &cbView_);
    ctx->OMSetDepthStencilState(dss_, 0x45);
    ctx->RSSetState(rs_);
    const D3D11_VIEWPORT vp[2] = {{0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1},
                                  {0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1}};
    const D3D11_RECT sc[2] = {{0, 0, static_cast<LONG>(kW), static_cast<LONG>(kH)}, {0, 0, static_cast<LONG>(kW), static_cast<LONG>(kH)}};
    const UINT nIdx = static_cast<UINT>(ib.size());
    auto stockPass = [&](Set& t, ID3D11Buffer* right) {  // one view at a time, the stock shaders
      for (int view = 0; view < 2; ++view) {
        ctx->UpdateSubresource(cbView_, 0, nullptr, view ? vcR : vcL, 0, 0);
        ctx->VSSetConstantBuffers(11, 1, view ? &right : &cbL_);
        ctx->OMSetRenderTargets(3, t.slice[view], t.dsvSlice[view]);
        ctx->RSSetViewports(1, &vp[view]);
        ctx->RSSetScissorRects(1, &sc[view]);
        ctx->VSSetShader(vsStock_o_, nullptr, 0);
        ctx->PSSetShader(psStock_o_, nullptr, 0);
        ctx->DrawIndexedInstanced(nIdx, 2, 0, 0, 0);
      }
    };
    stockPass(set_[1], cbR_);  // the reference
    int verdict = 1;
    if (opts_.fakeSps) {
      stockPass(set_[0], opts_.corrupt == 2 ? cbRBad_ : cbR_);
    } else {
      // The paired draw: the clone, the left eye's context, the right eye's rows injected; the stereo state only
      // around it, the clone unbound before stereo goes off.
      ctx->UpdateSubresource(cbView_, 0, nullptr, vcL, 0, 0);
      if (cbPsInject_) ctx->PSSetConstantBuffers(psClone_.slot, 1, &cbPsInject_);
      ctx->VSSetConstantBuffers(11, 1, &cbL_);
      ctx->VSSetConstantBuffers(vsClone_.slot, 1, &cbInject_);
      ctx->OMSetRenderTargets(3, set_[0].all, set_[0].dsvAll);
      ctx->RSSetViewports(2, vp);
      ctx->RSSetScissorRects(2, sc);
      const int on = api->setMode(ctx, 2, 1, 1);
      if (on == nvsps::kOk) {
        ctx->VSSetShader(vsClone_o_, nullptr, 0);
        ctx->PSSetShader(psClone_o_, nullptr, 0);
        ctx->DrawIndexedInstanced(nIdx, 2, 0, 0, 0);
        ctx->VSSetShader(vsStock_o_, nullptr, 0);
      }
      const int offS = api->setMode(ctx, 1, 0, 0);
      if (on != nvsps::kOk || offS != nvsps::kOk) {
        snprintf(why, whyLen, "SetSinglePassStereoMode on %d, off %d", on, offS);
        verdict = -1;
      }
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (verdict > 0) {
      for (int s = 0; s < 2; ++s)
        for (int c = 0; c < 4; ++c) ctx->CopyResource(staging_[s * 4 + c], set_[s].tex[c]);
      ctx->End(done_);
      ctx->Flush();
    }
    return verdict;
  }

  void Compare(ID3D11DeviceContext* ctx, SelfTestResult& res) {
    res = SelfTestResult();
    D3D11_MAPPED_SUBRESOURCE m[8][2] = {};
    bool mapped = true;
    for (int i = 0; i < 8; ++i)
      for (UINT s = 0; s < 2; ++s)
        if (FAILED(ctx->Map(staging_[i], s, D3D11_MAP_READ, 0, &m[i][s]))) mapped = false, m[i][s].pData = nullptr;
    if (mapped) {
      for (UINT s = 0; s < 2; ++s) {
        for (UINT y = 0; y < kH; ++y) {
          const uint8_t* row[8];
          for (int i = 0; i < 8; ++i) row[i] = static_cast<const uint8_t*>(m[i][s].pData) + static_cast<size_t>(y) * m[i][s].RowPitch;
          for (UINT x = 0; x < kW; ++x) {
            uint32_t a0[4], b0[4];
            memcpy(a0, row[0] + x * 16, 16);
            memcpy(b0, row[4] + x * 16, 16);
            const bool cov = a0[3] == 0xC0DE, rcov = b0[3] == 0xC0DE;
            res.covered[s] += cov, res.stockCovered[s] += rcov;
            res.wrongView[s] += cov && a0[0] != s;
            bool same = cov == rcov && memcmp(a0, b0, 16) == 0;
            for (int c = 1; c < 3 && same; ++c) same = memcmp(row[c] + x * 16, row[4 + c] + x * 16, 16) == 0;
            // Depth: the 32-bit float and the stencil byte (the 24 bits after it are undefined).
            if (same) same = memcmp(row[3] + x * 8, row[7] + x * 8, 5) == 0;
            if (opts_.corrupt == 1 && s == 1 && y == kH / 2 && x == kW / 2) same = false;  // the flipped byte
            res.diff[s] += !same;
          }
        }
      }
    }
    for (int i = 0; i < 8; ++i)
      for (UINT s = 0; s < 2; ++s)
        if (m[i][s].pData) ctx->Unmap(staging_[i], s);
    res.pass = mapped;
    for (int s = 0; s < 2; ++s)
      res.pass = res.pass && res.covered[s] > 0 && res.covered[s] == res.stockCovered[s] && !res.diff[s] && !res.wrongView[s];
    snprintf(res.detail, sizeof(res.detail),
             "%s%s: paired = two stock draws %s | left covered %u (stock %u) differ %llu wrong view %u | right covered %u "
             "(stock %u) differ %llu wrong view %u | issue %.2f ms, answer after %u frames",
             opts_.fakeSps ? "plumbing (no stereo)" : "single-pass stereo", mapped ? "" : " (read-back failed)",
             res.pass ? "byte for byte" : "NOT EQUAL", res.covered[0], res.stockCovered[0],
             static_cast<unsigned long long>(res.diff[0]), res.wrongView[0], res.covered[1], res.stockCovered[1],
             static_cast<unsigned long long>(res.diff[1]), res.wrongView[1], issueMs_, polls_);
  }

  bool prepared_ = false, issued_ = false;
  SelfTestOpts opts_;
  std::vector<uint8_t> vsStock_, psStock_;
  pep::PatchResult vsClone_;
  pep::PsPatchResult psClone_;
  Set set_[2];  // 0 paired, 1 stock reference
  ID3D11Texture2D* staging_[8] = {};
  ID3D11Query* done_ = nullptr;
  ID3D11VertexShader *vsStock_o_ = nullptr, *vsClone_o_ = nullptr;
  ID3D11PixelShader *psStock_o_ = nullptr, *psClone_o_ = nullptr;
  ID3D11InputLayout* layout_ = nullptr;
  ID3D11Buffer *vbuf_ = nullptr, *ibuf_ = nullptr, *cbL_ = nullptr, *cbR_ = nullptr, *cbRBad_ = nullptr, *cbInject_ = nullptr;
  ID3D11Buffer *cbFrame_ = nullptr, *cbView_ = nullptr, *cbPsInject_ = nullptr;
  ID3D11DepthStencilState* dss_ = nullptr;
  ID3D11RasterizerState* rs_ = nullptr;
  uint32_t polls_ = 0;
  double issueMs_ = 0;
};

// The session's guard (the wiring's: S9).
inline Guard g_guard;

}  // namespace lrpguard
