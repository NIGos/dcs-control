// Depth boost's low-altitude gate (docs/PERCEPTION.md, MinAglM): the ownship's height above the ground, from the Lua
// hook (Export LoGetAltitudeAboveGroundLevel in onSimulationFrame, every 0.2 s, through the loader's DcsQvCull_Agl),
// published in Local\DcsVrAltitude_v1 (dcsvr_perception_shm.h Altitude) for the pupil shift layer.
//
// [Perception] AltitudeExport=1 (the app writes it with Depth boost and a MinAglM above 0; default 0). Off: the hook asks
// DCS nothing (DcsQvCull_AglWanted is false) and no block is mapped. Not an optimization: outside the kill switch.
//
// Threads: Configure runs on the worker (every second), Note on DCS's Lua thread. The block pointer is published with
// release order once it is mapped and never unmapped while the payload runs (a later off only stops the writes), so
// Note needs no lock: one writer (the Lua thread), the seqlock for the reader.
// Included from features.inc after fixation_depth.h (perc_sfx and Log are known there).
#pragma once

namespace qvagl {

namespace psh = ::dcsvr_perception;  // main.cpp includes dcsvr_perception_shm.h at file scope

std::atomic<bool> g_wanted{false};                 // AltitudeExport now: DcsQvPayload_AglWanted
std::atomic<psh::Altitude*> g_block{nullptr};      // mapped once, kept for the payload's life
psh::SharedBlock<psh::Altitude> g_mapping;         // worker only
std::atomic<uint64_t> g_samples{0};

// A height DCS gave, written as is (negative values, under the ground at a crash, clamp to 0). Not finite: ignored.
inline void Note(double aglM) {
  if (!g_wanted.load(std::memory_order_relaxed)) return;
  psh::Altitude* b = g_block.load(std::memory_order_acquire);
  if (!b || !(aglM == aglM) || aglM > 1e7 || aglM < -1e7) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  psh::Altitude v{};
  v.flags = psh::altitude_flags::valid;
  v.aglM = static_cast<float>(aglM < 0 ? 0 : aglM);
  v.qpc = q.QuadPart;
  v.samples = g_samples.fetch_add(1, std::memory_order_relaxed) + 1;
  psh::seqlock_write(b, v);
}

// Worker, every second: on maps the block (retried while it fails), off stops asking the hook.
inline void Configure(bool on) {
  static bool logged = false, loggedFail = false;
  if (on && !g_block.load(std::memory_order_relaxed)) {
    const std::wstring name = perc_sfx::Name(psh::altitude_block_name);
    // SharedBlock::open takes the base name and a suffix; the suffix rule is perc_sfx's (R79).
    if (g_mapping.open(psh::altitude_block_name, perc_sfx::SuffixW().c_str())) {
      g_block.store(g_mapping.get(), std::memory_order_release);
    } else if (!loggedFail) {
      loggedFail = true;
      Log("altitude: %ls not mapped (%lu); Depth boost's low-altitude gate gets no height", name.c_str(), GetLastError());
    }
  }
  const bool wanted = on && g_block.load(std::memory_order_relaxed);
  if (wanted != g_wanted.exchange(wanted) || !logged) {
    logged = true;
    if (wanted || on) Log("altitude: [Perception] AltitudeExport=%d (height above the ground for Depth boost's gate)%s", on ? 1 : 0,
                          wanted ? "" : "; block not mapped");
  }
}

}  // namespace qvagl
