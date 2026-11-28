// Depth boost's low-altitude gate, the engine side (altitude_export.h): [Perception] AltitudeExport maps
// Local\DcsVrAltitude_v1 and the Lua hook's heights reach it; off asks for none and writes none.
#pragma once

namespace agltest {

void Run() {
  wchar_t saved[64] = {};
  const DWORD had = GetEnvironmentVariableW(perc_sfx::kVariable, saved, 64);
  wchar_t suffix[40];
  swprintf_s(suffix, L"_agltest_%lu", GetCurrentProcessId());
  SetEnvironmentVariableW(perc_sfx::kVariable, suffix);
  qvagl::Configure(true);
  ::dcsvr_perception::SharedBlock<::dcsvr_perception::Altitude> reader;
  const bool mapped = reader.open(::dcsvr_perception::altitude_block_name, suffix);
  const bool wanted = DcsQvPayload_AglWanted() == 1;
  DcsQvPayload_Agl(123.5);
  DcsQvPayload_Agl(std::nan(""));  // ignored
  ::dcsvr_perception::Altitude a{};
  const bool read = mapped && ::dcsvr_perception::seqlock_read(reader.get(), a);
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  const bool fresh = read && a.qpc > 0 && a.qpc <= now.QuadPart;
  Check(wanted && read && fresh && (a.flags & ::dcsvr_perception::altitude_flags::valid) && a.aglM == 123.5f && a.samples >= 1,
        "altitude: AltitudeExport=1 asks the hook for the height and publishes it in Local\\DcsVrAltitude_v1 (NaN ignored)");
  DcsQvPayload_Agl(-4.0);
  ::dcsvr_perception::Altitude below{};
  Check(::dcsvr_perception::seqlock_read(reader.get(), below) && below.aglM == 0.0f && below.samples == a.samples + 1,
        "altitude: a height under the ground (a crash) is written as 0");
  qvagl::Configure(false);
  DcsQvPayload_Agl(500.0);
  ::dcsvr_perception::Altitude off{};
  Check(DcsQvPayload_AglWanted() == 0 && ::dcsvr_perception::seqlock_read(reader.get(), off) && off.aglM == 0.0f &&
            off.samples == below.samples,
        "altitude: AltitudeExport=0 asks for no height and writes none");
  SetEnvironmentVariableW(perc_sfx::kVariable, had && had < 64 ? saved : nullptr);
}

}  // namespace agltest
