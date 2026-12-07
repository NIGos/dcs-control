// Extended IPD dormancy (fable audit 2026-12-07 A5, F6): [D3D] CockpitIpdLearnSparse, default 0 (nothing changes).
//
// At boost scale 1 (h 0) the R128 dormant frames still arm the overlay learner one frame in four (OvlLearnFrameH0):
// its observer compares every symbology record between the two eyes and costs ~0.19 ms in such a frame on the live
// F-16, ~0.05 ms per frame on average. Once every key in the learner's table is committed (T or B, frozen counted as
// B) and the table has not changed (keys, classes, flips, mixed keys, contradictions) for kSparseStable learner
// frames in a row, this keeps one in four of those learner frames (one frame in 16): ~0.036 ms per h-0 frame saved.
// Any change in the table (a new record seen in a replay adds a key at once, a commit, a flip, a mission reset) goes
// back to one in four on the next learner frame, so a new record is learned at the old rate.
//
// Not exact by construction: a committed key whose class would flip (DCS changes how a record is drawn without a new
// key) is re-measured 4x less often, so a boost starting inside that window draws that record at the old class for
// up to ~2 s longer. Hence off by default until a live A/B (the cost line's learner passes and the "cockpit ipd
// learner:" lines). Records seen (the keys' lifetime, Seen in the replays) do not depend on the learner's arm.
// Included from cockpit_ipd.h inside namespace fixdepth::ckipd, right after OvlLearnFrameH0 (ovl_cpu.h's ocpu above).
#pragma once

std::atomic<bool> g_cfgLearnSparse{false};
inline void SetLearnSparse(bool on) { g_cfgLearnSparse.store(on, std::memory_order_relaxed); }

constexpr uint32_t kSparseStable = 512;  // learner frames (~2048 frames, ~23 s at 90 fps) with the table unchanged

struct LearnSparseState {
  uint64_t frame = ~0ull;  // the frame last decided (OvlBegin runs per overlay pass: decided once per frame)
  bool keep = true;        // this frame's decision
  int used = -1, keysT = -1, keysB = -1;
  uint64_t commits = ~0ull, flips = ~0ull, mixed = ~0ull, contradictions = ~0ull, resets = ~0ull;
  uint32_t stable = 0;
  bool sparse = false;
  std::atomic<uint64_t> thinned{0}, kept{0}, toSparse{0}, toDense{0};  // session (the log lines)
};
LearnSparseState g_ls;  // render thread

// The learner frame decision with the table's state as arguments (pure apart from g_ls; the tests drive it).
inline bool LearnSparseStep(uint64_t frame, bool on, int used, int keysT, int keysB, uint64_t commits, uint64_t flips,
                            uint64_t mixed, uint64_t contradictions, uint64_t resets) {
  LearnSparseState& s = g_ls;
  if (frame == s.frame) return s.keep;
  s.frame = frame;
  const bool same = used == s.used && keysT == s.keysT && keysB == s.keysB && commits == s.commits &&
                    flips == s.flips && mixed == s.mixed && contradictions == s.contradictions && resets == s.resets;
  s.used = used, s.keysT = keysT, s.keysB = keysB, s.commits = commits, s.flips = flips, s.mixed = mixed;
  s.contradictions = contradictions, s.resets = resets;
  const bool complete = used > 0 && used == keysT + keysB;
  s.stable = on && same && complete ? (s.stable < 0xffffffffu ? s.stable + 1 : s.stable) : 0;
  const bool sparse = on && s.stable >= kSparseStable;
  if (sparse != s.sparse) {
    s.sparse = sparse;
    (sparse ? s.toSparse : s.toDense).fetch_add(1, std::memory_order_relaxed);
    Log("cockpit ipd learner: %s (keys %d: T %d, B %d; learner frames thinned so far %llu, kept %llu)",
        sparse ? "sparse, one frame in 16 ([D3D] CockpitIpdLearnSparse=1: table complete and unchanged for 512 "
                 "learner frames)"
               : (on ? "one frame in 4 again (the learner's table changed)" : "one frame in 4 (CockpitIpdLearnSparse off)"),
        used, keysT, keysB, static_cast<unsigned long long>(s.thinned.load()),
        static_cast<unsigned long long>(s.kept.load()));
  }
  // A second hash, independent of OvlLearnFrameH0's: keeps one in four of its frames.
  s.keep = !sparse || ((frame * 0xc2b2ae3d27d4eb4full) >> 62) == 0;
  (s.keep ? s.kept : s.thinned).fetch_add(1, std::memory_order_relaxed);
  return s.keep;
}

// Replaces OvlLearnFrameH0 at its two call sites (OvlBegin): the same frames with the key off.
inline bool LearnFrameH0(uint64_t frame) {
  if (!OvlLearnFrameH0(frame)) return false;
  const bool on = g_cfgLearnSparse.load(std::memory_order_relaxed);
  if (!on && !g_ls.sparse && g_ls.stable == 0) return true;  // off: no bookkeeping
  const auto& L = ocpu::g_learn;
  return LearnSparseStep(frame, on, L.used, L.keysT, L.keysB, L.commits, L.flips, L.mixed, L.contradictions, L.resets);
}
