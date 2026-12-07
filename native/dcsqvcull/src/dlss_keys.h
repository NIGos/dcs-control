// The [DLSS] keys of the edge repair and the injection (dlss_repair.h, dlss_masks.h): name, default and range in one
// table, and the one holder of their values (Values). main/config.inc holds them in Config::dlss, main/config_load.inc
// reads every key through Values::Set (the one clamp), the worker hands that same Values to dlssv::Tick
// (dlss_repair_tick.h RepairConfig) and the passes' tuning snapshot is one too (dlss_repair.h Tuning). Pure (no
// include: main.cpp includes the standard headers before its namespace).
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
  kEdgeRepairFlatFrames,   // 0 off (the default since the 2026-12-02 day A/B): the long window on flat backgrounds (24 was the old default)
  kEdgeRepairLights,       // percent, 0 off: the light clamp after DLSS
  kEdgeRepairLightMask,    // dev key: every mask of DCS's draws (emitter, alpha effect, glass); 0 none is drawn
  kEdgeRepairInjectReach,  // render px along the emitter mask at the reference width
  kEdgeRepairInject,       // 0 off (no injection), else the brightness fallback's ratio, percent
  kEdgeRepairLightMotion,  // 0 off, 1 on: lights and afterburner flames take their object's motion
  kEdgeRepairParticles,    // percent opacity, 0 off
  kEdgeRepairGlass,        // percent transmittance step, 0 off
  kEdgeRepairLowLight,     // 0 always, 1 low light only: the repair after DLSS runs only while the scene is dark (dlss_repair.h gate)
  kEdgeRepairLowLightLevel,  // dev key: the scene level (log-average luminance x 100000) below which the low-light gate opens
  kEdgeRepairParkAfter,    // f7 VRAM: closed-gate evaluations of a view before its repair textures are freed; 0 never (the old behaviour)
  kCount
};
inline constexpr Key kKeys[kCount] = {
    {L"EdgeRepair", 0, 0, 3, kRange},
    {L"EdgeRepairFrames", 6, 1, 60, kRange},
    {L"EdgeRepairStrength", 100, 0, 100, kRange},
    {L"EdgeRepairDepthRatio", 150, 105, 1000, kRange},
    {L"EdgeRepairFlatFrames", 0, 0, 120, kRange},
    {L"EdgeRepairLights", 200, 0, 1000, kRange},
    {L"EdgeRepairLightMask", 1, 0, 1, kBool},
    {L"EdgeRepairInjectReach", 64, 8, 256, kRange},
    {L"EdgeRepairInject", 300, 110, 2000, kOffOrRange},
    {L"EdgeRepairLightMotion", 0, 0, 1, kBool},
    {L"EdgeRepairParticles", 0, 0, 100, kRange},
    {L"EdgeRepairGlass", 0, 0, 100, kRange},
    {L"EdgeRepairLowLight", 0, 0, 1, kBool},
    {L"EdgeRepairLowLightLevel", 1000, 10, 100000, kRange},
    {L"EdgeRepairParkAfter", 600, 1, 1000000, kOffOrRange},
};
constexpr int Def(Id k) { return kKeys[k].def; }
// Whether key k's name is n (config_load.inc names every key literally, as scripts/check-written-keys.ps1 reads it, and
// checks each name against this table at compile time).
constexpr bool NameIs(Id k, const wchar_t* n) {
  const wchar_t* a = kKeys[k].name;
  while (*a && *a == *n) ++a, ++n;
  return *a == *n;
}
// The setting of an ini value of key k (the only clamp: Values::Set).
constexpr int Clamp(Id k, int v) {
  const Key& d = kKeys[k];
  if (d.kind == kBool) return v != 0 ? 1 : 0;
  if (d.kind == kOffOrRange && v <= 0) return 0;
  return v < d.min ? d.min : v > d.max ? d.max : v;
}
constexpr bool DefaultsInRange() {
  for (int i = 0; i < kCount; ++i)
    if (Clamp(static_cast<Id>(i), kKeys[i].def) != kKeys[i].def) return false;
  return true;
}
static_assert(DefaultsInRange(), "every [DLSS] default is a value its key can hold");
static_assert(Clamp(kEdgeRepairInject, 0) == 0 && Clamp(kEdgeRepairInject, 50) == 110 && Clamp(kEdgeRepairInject, 9999) == 2000,
              "EdgeRepairInject: 0 off, else 110..2000");
static_assert(Clamp(kEdgeRepairLightMask, -3) == 1 && Clamp(kEdgeRepairLightMotion, -7) == 1, "switch keys: any non-zero is on");

// The [DLSS] values, indexed by Id, from the table's defaults. Every value goes in through Set, which clamps it into its
// key's range: a value read back never needs clamping again.
class Values {
 public:
  constexpr Values() : v_{} {
    for (int i = 0; i < kCount; ++i) v_[i] = kKeys[i].def;
  }
  constexpr int operator[](Id k) const { return v_[k]; }
  constexpr bool On(Id k) const { return v_[k] != 0; }
  constexpr Values& Set(Id k, int v) {
    v_[k] = Clamp(k, v);
    return *this;
  }
  constexpr bool operator==(const Values& o) const {
    for (int i = 0; i < kCount; ++i)
      if (v_[i] != o.v_[i]) return false;
    return true;
  }
  constexpr bool operator!=(const Values& o) const { return !(*this == o); }

 private:
  int v_[kCount];
};

}  // namespace dkeys
