// The [DLSS] keys of the edge repair and the injection (dlss_repair.h, dlss_masks.h): name, default and range in one
// table. main/config.inc takes its Config defaults from it, main/config_load.inc reads and clamps every key through it,
// dlss_views.h's RepairConfig and dlss_repair.h's tuning start from its defaults, and the tests check all of them
// against it. Pure (no include: main.cpp includes the standard headers before its namespace).
#pragma once

namespace dkeys {

// How a key's ini value becomes its setting: kRange clamps into [min, max]; kOffOrRange keeps 0 (and below) as 0 (off)
// and clamps any other value into [min, max]; kBool is 1 for any value other than 0.
enum Kind : int { kRange = 0, kOffOrRange = 1, kBool = 2 };
struct Key {
  const wchar_t* name;  // in [DLSS]
  int def, min, max;
  Kind kind;
};
enum Id : int {
  kEdgeRepair,             // 0 off, 1 replace, 2 paint (diagnosis), 3 clip
  kEdgeRepairFrames,       // frames an uncovered pixel is repaired, fading
  kEdgeRepairStrength,     // percent
  kEdgeRepairDepthRatio,   // percent: in front = nearer by this factor
  kEdgeRepairFlatFrames,   // 0 off: the long window on flat backgrounds
  kEdgeRepairLights,       // percent, 0 off: the light clamp after DLSS
  kEdgeRepairLightMask,    // the exact masks of DCS's emitter, alpha-effect and glass draws
  kEdgeRepairInjectReach,  // render px along the emitter mask at the reference width
  kEdgeRepairInject,       // 0 off (no injection), else the brightness fallback's ratio, percent
  kEdgeRepairLightMotion,  // 0 off, 1 on, -1 as EdgeRepair
  kEdgeRepairParticles,    // percent opacity, 0 off
  kEdgeRepairGlass,        // percent transmittance step, 0 off
  kHistoryFix,             // 0 off, 1 on: uncovered texels' motion pointed beside the occluder (developer prototype)
  kCount
};
inline constexpr Key kKeys[kCount] = {
    {L"EdgeRepair", 0, 0, 3, kRange},
    {L"EdgeRepairFrames", 6, 1, 60, kRange},
    {L"EdgeRepairStrength", 100, 0, 100, kRange},
    {L"EdgeRepairDepthRatio", 150, 105, 1000, kRange},
    {L"EdgeRepairFlatFrames", 24, 0, 120, kRange},
    {L"EdgeRepairLights", 200, 0, 1000, kRange},
    {L"EdgeRepairLightMask", 1, 0, 1, kBool},
    {L"EdgeRepairInjectReach", 64, 8, 256, kRange},
    {L"EdgeRepairInject", 300, 110, 2000, kOffOrRange},
    {L"EdgeRepairLightMotion", -1, -1, 1, kRange},
    {L"EdgeRepairParticles", 0, 0, 100, kRange},
    {L"EdgeRepairGlass", 0, 0, 100, kRange},
    {L"HistoryFix", 0, 0, 1, kBool},
};
constexpr int Def(Id k) { return kKeys[k].def; }
// Whether key k's name is n (config_load.inc names every key literally, as scripts/check-written-keys.ps1 reads it, and
// checks each name against this table at compile time).
constexpr bool NameIs(Id k, const wchar_t* n) {
  const wchar_t* a = kKeys[k].name;
  while (*a && *a == *n) ++a, ++n;
  return *a == *n;
}
// The setting of an ini value of key k.
constexpr int Clamp(Id k, int v) {
  const Key& d = kKeys[k];
  if (d.kind == kBool) return v != 0 ? 1 : 0;
  if (d.kind == kOffOrRange && v <= 0) return 0;
  return v < d.min ? d.min : v > d.max ? d.max : v;
}
static_assert(Clamp(kEdgeRepairInject, 0) == 0 && Clamp(kEdgeRepairInject, 50) == 110 && Clamp(kEdgeRepairInject, 9999) == 2000,
              "EdgeRepairInject: 0 off, else 110..2000");
static_assert(Clamp(kEdgeRepairLightMask, -3) == 1 && Clamp(kEdgeRepairLightMotion, -7) == -1, "bool / signed keys");

}  // namespace dkeys
