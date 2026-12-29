// The scene graph owns parentage. The draw lists only carry a model instance's texture key.
// Join the two while NGModel emits the draw lists, and retire that join when their frame heap is recycled.
// Only the watched root (the locked ownship), its descendants and keys recorded as its descendants before (an exact
// set, MemberSet) take the lock (Observe): every other model instance of the scene costs its parent walk only, and
// the table holds the ownship's models (a dense scene does not fill it, which would drop the whole group).
#pragma once

namespace ownattach {

constexpr size_t kMaxParents = 8;
constexpr size_t kMaxDrawKeys = 16384;
constexpr size_t kMaxLinkedKeys = 4096;
constexpr size_t kMaxOwnKeys = 256;  // models mounted on the ownship (scene graph and rigid-follow together)

struct Ancestry {
  const void* node = nullptr;
  const void* parents[kMaxParents] = {};
  size_t count = 0;
};

struct Group {
  const void* root = nullptr;
  const void* children[kMaxOwnKeys] = {};
  size_t count = 0;

  // children are sorted (ForRoot): a binary search per draw, the root first.
  bool Contains(const void* key) const {
    if (!key) return false;
    if (key == root) return true;
    return std::binary_search(children, children + count, key, std::less<const void*>{});
  }

  bool operator==(const Group& other) const {
    return root == other.root && count == other.count &&
           std::equal(children, children + count, other.children);
  }
};

struct Entry {
  uint64_t epoch = 0;
  const void* key = nullptr;
  Ancestry ancestry;
  bool ambiguous = false;
};

SRWLOCK g_lock = SRWLOCK_INIT;
Entry g_entries[kMaxDrawKeys];
size_t g_linked[kMaxLinkedKeys];
size_t g_linkedCount = 0;
uint64_t g_epoch = 0;
bool g_overflow = false;
// Bumped whenever what ForRoot returns may change (a record, an epoch, the rigid keys): ForRootCached's key.
std::atomic<uint64_t> g_groupGen{1};
std::atomic<bool> g_enabled{false};
std::atomic<const void*> g_watchedRoot{nullptr};
// NGModel's SceneRenderable vtable, published by the render thread with the watched root (no module lookup per parse).
std::atomic<const void*> g_sceneVt{nullptr};
// The watched root's scene node (written by the parse thread that sees the root; stable while that root is watched)
// and the root it belongs to, so a node is never paired with a later root.
std::atomic<const void*> g_watchedNode{nullptr};
std::atomic<const void*> g_watchedNodeRoot{nullptr};
// Keys recorded as descendants of the watched root, exactly (an open-addressing set of kMemberSlots, lock-free reads):
// such a key observed without the root among its parents (a detach between two collects) still reaches Record, which
// marks it ambiguous. A 64-bit Bloom mask before (review 2026-11-28): after about 30 members a third of unrelated
// models tested "known", took the exclusive lock, filled g_linked and set g_overflow (the group fell back to the
// root alone). Cleared when the watched root changes and when the ownship unlocks (ClearMembers). Full: a further
// member is still recorded while it is a descendant (child), only its detach goes unnoticed.
constexpr size_t kMemberSlots = 2 * kMaxOwnKeys;
std::atomic<const void*> g_members[kMemberSlots] = {};
std::atomic<uint32_t> g_memberCount{0};
inline size_t MemberHash(const void* key) {
  return static_cast<size_t>((reinterpret_cast<uintptr_t>(key) >> 3) * 0x9e3779b97f4a7c15ull >> 40) &
         (kMemberSlots - 1);
}
inline bool IsMember(const void* key) {
  if (!key) return false;
  size_t i = MemberHash(key);
  for (size_t n = 0; n < kMemberSlots; ++n, i = (i + 1) & (kMemberSlots - 1)) {
    const void* k = g_members[i].load(std::memory_order_acquire);
    if (k == key) return true;
    if (!k) return false;
  }
  return false;
}
inline void AddMember(const void* key) {
  if (!key || g_memberCount.load(std::memory_order_relaxed) >= kMaxOwnKeys) return;
  size_t i = MemberHash(key);
  for (size_t n = 0; n < kMemberSlots; ++n, i = (i + 1) & (kMemberSlots - 1)) {
    const void* expected = nullptr;
    if (g_members[i].compare_exchange_strong(expected, key, std::memory_order_acq_rel)) {
      g_memberCount.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (expected == key) return;
  }
}
inline void ClearMembers() {
  for (auto& m : g_members) m.store(nullptr, std::memory_order_relaxed);
  g_memberCount.store(0, std::memory_order_release);
}
// Statistics: lock-taking observations, groups truncated by the cap (dropped to the root alone), groups asked for
// while the recorded epoch is older than the current frame heap, the last and largest group size.
std::atomic<uint64_t> g_records{0}, g_capped{0}, g_staleEpoch{0};
// Root observations whose scene node came from DCS's layout (kNodeToModel), not from RTTI: the airframe's class has
// no readable RTTI (live 2026-11-28, AH-64D: 0 observations recorded with the ownship locked; DCS's World.dll, which
// holds the aircraft classes, carries no RTTI names at all).
std::atomic<uint64_t> g_rootByLayout{0};
std::atomic<uint32_t> g_lastCount{0}, g_maxCount{0};

size_t FindSlot(const void* key, uint64_t epoch) {
  size_t slot = ((reinterpret_cast<uintptr_t>(key) >> 3) * 0x9e3779b97f4a7c15ull >> 50) & (kMaxDrawKeys - 1);
  for (size_t n = 0; n < kMaxDrawKeys; ++n, slot = (slot + 1) & (kMaxDrawKeys - 1))
    if (g_entries[slot].epoch != epoch || g_entries[slot].key == key) return slot;
  return kMaxDrawKeys;
}

void Record(uint64_t epoch, const void* key, const Ancestry& ancestry) {
  if (!key || !ancestry.node || ancestry.count > kMaxParents) return;
  g_records.fetch_add(1, std::memory_order_relaxed);
  AcquireSRWLockExclusive(&g_lock);
  if (epoch == g_frameHeapGen.load(std::memory_order_acquire) && epoch != 0) {
    // g_groupGen moves only when what ForRoot reads changed (review 2026-11-29 nit: bumped at every record, the
    // per-thread cache rebuilt the group almost every frame): a new epoch, a new entry, the overflow, a new ambiguity.
    bool changed = false;
    if (epoch != g_epoch) {
      g_epoch = epoch;
      g_linkedCount = 0;
      g_overflow = false;
      changed = true;
    }
    if (!g_overflow) {
      const size_t slot = FindSlot(key, epoch);
      if (slot == kMaxDrawKeys) {
        g_overflow = true;
        changed = true;
      } else {
        Entry& e = g_entries[slot];
        if (e.epoch != epoch) {
          e = {epoch, key, ancestry, false};
          changed = true;
          if (ancestry.count) {
            if (g_linkedCount == kMaxLinkedKeys) g_overflow = true;
            else g_linked[g_linkedCount++] = slot;
          }
        } else if (!e.ambiguous &&
                   (e.ancestry.node != ancestry.node || e.ancestry.count != ancestry.count ||
                    !std::equal(ancestry.parents, ancestry.parents + ancestry.count, e.ancestry.parents))) {
          // A reused key or two observations on opposite sides of a detach cannot prove ownership.
          e.ambiguous = true;
          changed = true;
        }
      }
    }
    if (changed) g_groupGen.fetch_add(1, std::memory_order_relaxed);
  }
  ReleaseSRWLockExclusive(&g_lock);
}


// ---------------------------------------------------------------------------------------------------------------------
// Rigid-follow matching: the fallback for stores the scene graph does not tie to the airframe (live 2026-11-28, F-16C:
// the 370 gal tank is a model of its own whose parent chain never reaches the airframe's node). Generic for every
// loadout and aircraft: a model joins the ownship group when its transform stays fixed relative to the airframe while
// the airframe moves, and every one of its items lies within the airframe's radius. Pure (no DCS memory): the render
// thread feeds one frame of observations from view 0's world vector (OwnNearCount) and publishes the joined keys.
//  - References: up to kRefs items of the airframe, spread apart. A model's pose is kept against each of them and is
//    the same when it is the same against any (a turning sensor, a flap or a gear leg can be one of them). A frame in
//    which no two references are rigid with each other decides nothing.
//  - Radius: the largest distance of an airframe item from the airframe's centre seen so far, plus kRadiusMargin.
//    A wingman in close formation is a separate airframe beyond it (and its far items are, whatever its nearest one).
//    A model seen once with an item beyond it is excluded until it has been out of view for kForgetFrames.
//  - Joining: rigid for kJoinFrames frames in which the airframe moves faster than kJoinSpeed. Slower than that a
//    carrier deck (up to ~15 m/s) carries its props as rigidly as a parked aircraft its stores; there a model joins
//    when it is where it was on the airframe after a motion no deck makes (Aloft): a turn of 60 degrees within kTurnPath
//    metres of travel (a pedal turn, a taxiway corner; a ship needs its turning radius, hundreds of metres), or
//    kClimb metres of height (a lift moves about 12, a deck's end heaves by less than 10 either way). Both are
//    geometry, so a paused or accelerated simulation cannot fake them, and the model may be out of view in between.
//  - Leaving: kLeaveMisses non-rigid frames, an item beyond the radius, or one jump (kJumpPos / kJumpRot: a freed
//    instance reused by another model).
//  - Out of view: a key unseen for kForgetFrames leaves, but its place is kept until the events that Reset (or until a
//    full table needs the slot). Seen again with its item within kPlacePos / kPlaceRot of it, it joins in that frame
//    (wide enough for a pylon that moved a few degrees; the next frame is judged by the tight limits again). After
//    kPlaceLooks looks elsewhere the place is given up and the key starts over.
//  - A key seen for kItemRepickFrames frames without its tracked item (a LOD change, a reused key) tracks one it shows.
struct RigidXf {
  double r[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // rows: the model's axes in world space
  double p[3] = {};
};
struct RigidObs {
  const void* key = nullptr;  // the model instance ([item+0x18])
  uint64_t id = 0;            // the item within it (material and mesh): stable across frames
  RigidXf xf;
};
class RigidTracker {
 public:
  static constexpr int kKeys = 128, kRefs = 3;  // (an AH-64D with four rocket pods: 80 models)
  static constexpr int kJoinFrames = 20, kLeaveMisses = 3, kForgetFrames = 90;
  static constexpr int kRepickFrames = 30;  // well before kForgetFrames: a store in view is judged again in time
  static constexpr int kItemRepickFrames = 10, kPlaceLooks = 90;
  static constexpr double kPosTol = 0.02, kRotTol = 0.01;       // m, matrix element (about 0.6 deg), frame to frame
  static constexpr double kPlacePos = 0.10, kPlaceRot = 0.10;   // m, matrix element (about 6 deg), against its place
  static constexpr double kJumpPos = 0.25, kJumpRot = 0.2;      // m, matrix element (about 11 deg) in one frame
  static constexpr double kMoveMin = 0.005, kTurnMin = 0.0005;  // per frame: m, matrix element
  static constexpr double kRadiusMargin = 1.5, kRadiusMin = 3.0, kRadiusMax = 25.0;
  static constexpr double kJoinSpeed = 20.0;                    // m/s
  static constexpr double kTurnPath = 40.0, kClimb = 40.0;      // m
  static constexpr double kStepMax = 30.0;                      // m in one frame: DCS moved its origin, no flight
  uint64_t joins = 0, leaves = 0, skipped = 0, forgotten = 0, recalled = 0, aloft = 0, repicks = 0, jumps = 0,
           itemRepicks = 0;

  void Reset() { new (this) RigidTracker{}; }  // (in place: too large for a temporary on DCS's stack)
  double Radius() const { return radius_; }
  int Tracked() const { return n_; }
  bool IsJoined(const void* key) const {
    const int i = IndexOf(key);
    return i >= 0 && e_[i].joined;
  }
  // The key was joined and is waited for at its place (the caller's log line).
  bool Remembers(const void* key) const {
    const int i = IndexOf(key);
    return i >= 0 && e_[i].Awaited();
  }
  // The key joined in this frame by a recall.
  bool RecalledAt(const void* key, uint64_t frame) const {
    const int i = IndexOf(key);
    return i >= 0 && frame != 0 && e_[i].recalledAt == frame;
  }
  int Joined(const void** out, int max) const {
    int n = 0;
    for (int i = 0; i < n_ && n < max; ++i)
      if (e_[i].joined) out[n++] = keys_[i];
    return n;
  }

  // dt: seconds since the previous frame (0: unknown, the per-frame motion rule alone). originMoved: the space of the
  // transforms has another origin than in the previous frame.
  void Frame(uint64_t frame, const RigidObs* root, int nRoot, const RigidObs* other, int nOther, double dt = 0,
             bool originMoved = false) {
    if (originMoved) VoidGround();
    if (nRoot) Decide(frame, root, nRoot, other, nOther, dt, originMoved);
    Expire(frame);
  }

  static RigidXf Rel(const RigidXf& ref, const RigidXf& x) {  // x expressed in ref's frame
    RigidXf r;
    double ax[3][3];
    for (int i = 0; i < 3; ++i) {
      const double n = std::sqrt(ref.r[i][0] * ref.r[i][0] + ref.r[i][1] * ref.r[i][1] + ref.r[i][2] * ref.r[i][2]);
      for (int k = 0; k < 3; ++k) ax[i][k] = n > 1e-9 ? ref.r[i][k] / n : 0;
    }
    for (int i = 0; i < 3; ++i) {
      r.p[i] = 0;
      for (int k = 0; k < 3; ++k) r.p[i] += ax[i][k] * (x.p[k] - ref.p[k]);
      const double n = std::sqrt(x.r[i][0] * x.r[i][0] + x.r[i][1] * x.r[i][1] + x.r[i][2] * x.r[i][2]);
      for (int j = 0; j < 3; ++j) {
        r.r[i][j] = 0;
        for (int k = 0; k < 3; ++k) r.r[i][j] += (n > 1e-9 ? x.r[i][k] / n : 0) * ax[j][k];
      }
    }
    return r;
  }

 private:
  struct Pose {  // against one reference
    uint64_t ref = 0;  // its item id (0: none)
    RigidXf rel;
  };
  struct Entry {
    uint64_t id = 0, seen = 0, recalledAt = 0;
    bool joined = false, mounted = false, outside = false, away = false;  // mounted: joined, or joined when last in view
    int streak = 0, misses = 0;
    int noItem = 0;  // consecutive looks without the tracked item
    int looks = 0;   // looks at an awaited key that was elsewhere
    Pose last[kRefs];
    // Awaited: where it was mounted. Else where it was first seen, with the references' own transforms then (ground)
    // and the airframe's travel at that time (path).
    Pose place[kRefs];
    RigidXf ground[kRefs];
    double path = 0;

    bool Awaited() const { return mounted && !joined; }
  };
  struct Look {  // one key's items in this frame
    double extent = -1;  // the farthest from the airframe's centre (-1: not seen)
    const RigidObs *item = nullptr, *any = nullptr;  // the tracked one, the first one
  };
  using Refs = const RigidObs* [kRefs];
  const void* keys_[kKeys] = {};  // (apart from the entries: searched for every item)
  Entry e_[kKeys];
  int n_ = 0;
  const RigidObs* root_ = nullptr;  // the airframe's items of the frame being decided
  int nRoot_ = 0;
  uint64_t refId_[kRefs] = {};
  int refN_ = 0;
  RigidXf refRel_[kRefs][kRefs];
  bool refHave_[kRefs][kRefs] = {};
  RigidXf lastRef_;
  uint64_t lastRefId_ = 0, lastFrame_ = 0;
  double path_ = 0;  // the airframe's travel, m
  int noPair_ = 0;
  double radius_ = 0;

  void Decide(uint64_t frame, const RigidObs* root, int nRoot, const RigidObs* other, int nOther, double dt,
              bool originMoved) {
    root_ = root, nRoot_ = nRoot;
    if (!refN_) PickRefs(root, nRoot);
    Refs ref = {};
    for (int k = 0; k < refN_; ++k) ref[k] = InView(refId_[k]);
    const int f = RigidRef(ref);
    if (f < 0) return;
    const bool moved = Advance(frame, ref[f]->xf, refId_[f], dt) && !originMoved;
    double c[3] = {};  // the airframe's centre: its items' mean origin
    for (int i = 0; i < nRoot; ++i)
      for (int k = 0; k < 3; ++k) c[k] += root[i].xf.p[k] / nRoot;
    double extent = 0;
    for (int i = 0; i < nRoot; ++i) extent = std::max(extent, Dist(root[i].xf.p, c));
    radius_ = std::max(radius_, std::clamp(extent + kRadiusMargin, kRadiusMin, kRadiusMax));
    Look look[kKeys];
    int at = -1;  // items of one key follow each other
    bool noted = false;
    for (int i = 0; i < nOther; ++i) {
      const RigidObs& o = other[i];
      if (!o.key || o.key == root[0].key) continue;
      if (at < 0 || keys_[at] != o.key) {
        at = IndexOf(o.key);
        if (at < 0 && n_ == kKeys && !noted) {  // a slot is about to go to another key: none of a key seen in this frame
          for (int j = 0; j < nOther; ++j)
            if (const int back = IndexOf(other[j].key); back >= 0) e_[back].away = false;
          noted = true;
        }
        if (at < 0) at = NewSlot(o.key);
      }
      if (at < 0) continue;
      if (!e_[at].id) e_[at].id = o.id;
      Look& l = look[at];
      l.extent = std::max(l.extent, Dist(o.xf.p, c));
      if (!l.any) l.any = &o;
      if (!l.item && o.id == e_[at].id) l.item = &o;
    }
    for (int i = 0; i < n_; ++i)
      if (look[i].any) Judge(e_[i], look[i], ref, moved, frame);
  }

  // The first reference still rigid with another one since the last frame; -1: none, this frame decides nothing.
  int RigidRef(const Refs& ref) {
    int f = -1;
    bool measured = false;
    for (int a = 0; a < refN_; ++a)
      for (int b = 0; b < refN_; ++b) {
        if (a == b || !ref[a] || !ref[b]) continue;
        const RigidXf rel = Rel(ref[a]->xf, ref[b]->xf);
        if (refHave_[a][b]) {
          measured = true;
          if (f < 0 && Rigid(refRel_[a][b], rel)) f = a;
        }
        refRel_[a][b] = rel;
        refHave_[a][b] = true;
      }
    if (f >= 0) {
      noPair_ = 0;
      return f;
    }
    if (measured) ++skipped;  // every reference moved against the others
    if (++noPair_ >= kRepickFrames) {  // the references are gone or all move: pick them again
      refN_ = 0;
      noPair_ = 0;
      for (auto& row : refHave_)
        for (bool& h : row) h = false;
      ++repicks;
    }
    return -1;
  }

  // The airframe's motion since the last decided frame; true: it counts as evidence.
  bool Advance(uint64_t frame, const RigidXf& now, uint64_t id, double dt) {
    const double step = Dist(now.p, lastRef_.p);
    const double turn = id == lastRefId_ ? RotDiff(now.r, lastRef_.r) : 0;
    // Unknown in between, or no motion of an aircraft (another origin, a ship put on another heading by the network).
    if (step > kStepMax || turn > kJumpRot || frame > lastFrame_ + kForgetFrames) VoidGround();
    const bool moved = id == lastRefId_ && step <= kStepMax && (step > kMoveMin || turn > kTurnMin) &&
                       (!(dt > 0) || step > kJoinSpeed * dt);
    path_ += step;
    lastRef_ = now;
    lastRefId_ = id;
    lastFrame_ = frame;
    return moved;
  }

  void Judge(Entry& e, const Look& l, const Refs& ref, bool moved, uint64_t frame) {
    e.seen = frame;
    e.away = false;
    if (l.extent > radius_) {
      e.outside = true;
      e.streak = 0;
      if (e.joined) Leave(e);
    }
    if (!l.item) {
      if (++e.noItem >= (e.Awaited() ? kPlaceLooks : kItemRepickFrames)) Retrack(e, l.any->id);
      return;
    }
    e.noItem = 0;
    Pose now[kRefs];
    for (int k = 0; k < refN_; ++k)
      if (ref[k]) now[k] = Pose{refId_[k], Rel(ref[k]->xf, l.item->xf)};
    bool rigid = false, known = false, jumped = true;
    for (const Pose& p : now)
      if (const Pose* was = Against(e.last, p.ref)) {
        known = true;
        rigid = rigid || Rigid(was->rel, p.rel);
        jumped = jumped && (Dist(was->rel.p, p.rel.p) > kJumpPos || RotDiff(was->rel.r, p.rel.r) > kJumpRot);
      }
    if (e.joined && known && jumped) {
      Leave(e);
      ++jumps;
    } else if (known && !rigid) {
      e.streak = 0;
      if (e.joined && ++e.misses >= kLeaveMisses) Leave(e);
    } else if (rigid) {
      e.misses = 0;
    }
    if (!e.joined && !e.outside) TryJoin(e, l.item->xf, now, ref, rigid, rigid && moved, frame);
    for (int k = 0; k < kRefs; ++k)
      if (now[k].ref) e.last[k] = now[k];
  }

  void TryJoin(Entry& e, const RigidXf& item, const Pose (&now)[kRefs], const Refs& ref, bool rigid, bool evidence, uint64_t frame) {
    if (e.Awaited()) {
      if (AtPlace(e, now) || AtOldPlace(e, item)) {
        e.recalledAt = frame;
        ++recalled;
        return Join(e);
      }
      if (++e.looks >= kPlaceLooks) e.mounted = false;
    }
    if (evidence && ++e.streak >= kJoinFrames) return Join(e);
    if (!e.Awaited() && Aloft(e, now, ref) && rigid) {
      ++aloft;
      Join(e);
    }
  }

  // The key is where it was on the airframe after a motion that no deck makes. Its place is taken anew when it is not
  // there any more; the turn starts over when the travel is used up.
  bool Aloft(Entry& e, const Pose (&now)[kRefs], const Refs& ref) {
    const bool there = AtPlace(e, now), turnOpen = path_ - e.path <= kTurnPath;
    if (there)
      for (int k = 0; k < kRefs; ++k) {
        const Pose* was = Against(e.place, now[k].ref);
        if (!was || !Near(was->rel, now[k].rel)) continue;
        const RigidXf& then = e.ground[was - e.place];
        if (std::fabs(ref[k]->xf.p[1] - then.p[1]) > kClimb || (turnOpen && Turned(then, ref[k]->xf))) return true;
      }
    if (there && turnOpen) return false;
    RigidXf ground[kRefs];
    for (int k = 0; k < kRefs; ++k) {
      if (!now[k].ref) continue;
      ground[k] = ref[k]->xf;
      const Pose* was = there ? Against(e.place, now[k].ref) : nullptr;
      if (was) ground[k].p[1] = e.ground[was - e.place].p[1];  // the height counts from the first look
    }
    std::copy(now, now + kRefs, e.place);
    std::copy(ground, ground + kRefs, e.ground);
    e.path = path_;
    return false;
  }

  // Out of view for kForgetFrames (every frame, whatever was decided): the key leaves, its place is kept.
  void Expire(uint64_t frame) {
    for (int i = 0; i < n_;) {
      Entry& e = e_[i];
      if (e.away || frame <= e.seen + kForgetFrames) {
        ++i;
        continue;
      }
      if (e.joined) {
        ++leaves;
        ++forgotten;
        e.joined = false;
        e.looks = 0;
        std::copy(e.last, e.last + kRefs, e.place);
      }
      if (e.outside) {  // no store: forgotten altogether
        --n_;
        e = e_[n_];
        keys_[i] = keys_[n_];
        continue;
      }
      e.away = true;
      e.streak = e.misses = e.noItem = 0;
      ++i;
    }
  }

  static double Dist(const double a[3], const double b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
  }
  static double RotDiff(const double a[3][3], const double b[3][3]) {
    double m = 0;
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) m = std::max(m, std::fabs(a[i][j] - b[i][j]));
    return m;
  }
  static bool Rigid(const RigidXf& a, const RigidXf& b) {
    return Dist(a.p, b.p) < kPosTol && RotDiff(a.r, b.r) < kRotTol;
  }
  static bool Near(const RigidXf& a, const RigidXf& b) {
    return Dist(a.p, b.p) < kPlacePos && RotDiff(a.r, b.r) < kPlaceRot;
  }
  static bool Turned(const RigidXf& a, const RigidXf& b) {  // by 60 degrees or more: trace = 1 + 2 cos(angle)
    const RigidXf d = Rel(a, b);
    return d.r[0][0] + d.r[1][1] + d.r[2][2] <= 2.0;
  }
  static const Pose* Against(const Pose (&poses)[kRefs], uint64_t ref) {
    for (const Pose& p : poses)
      if (ref && p.ref == ref) return &p;
    return nullptr;
  }
  static bool AtPlace(const Entry& e, const Pose (&now)[kRefs]) {
    for (const Pose& p : now)
      if (const Pose* was = Against(e.place, p.ref); was && Near(was->rel, p.rel)) return true;
    return false;
  }
  // The place was taken against references that have been picked again since: they are looked up in the airframe itself.
  bool AtOldPlace(const Entry& e, const RigidXf& item) const {
    for (const Pose& was : e.place) {
      const RigidObs* ref = was.ref ? InView(was.ref) : nullptr;
      if (ref && Near(was.rel, Rel(ref->xf, item))) return true;
    }
    return false;
  }
  // The airframe's item in this frame; null: not in view, or its axes are no frame to measure in (a part scaled to nothing).
  const RigidObs* InView(uint64_t id) const {
    for (int i = 0; i < nRoot_; ++i)
      if (root_[i].id == id) return IsFrame(root_[i].xf) ? &root_[i] : nullptr;
    return nullptr;
  }
  static bool IsFrame(const RigidXf& x) {  // three axes with a length, square to each other
    for (int i = 0; i < 3; ++i) {
      const double *a = x.r[i], *b = x.r[(i + 1) % 3];
      const double aa = a[0] * a[0] + a[1] * a[1] + a[2] * a[2], bb = b[0] * b[0] + b[1] * b[1] + b[2] * b[2];
      const double ab = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
      if (!(aa > 1e-6 && std::isfinite(aa)) || !(ab * ab < 0.01 * aa * bb)) return false;
    }
    return true;
  }
  void VoidGround() {
    for (int i = 0; i < n_; ++i)
      if (!e_[i].Awaited())
        for (Pose& p : e_[i].place) p.ref = 0;
  }
  void PickRefs(const RigidObs* root, int n) {
    // The first item, then the item farthest from the chosen ones (a spread of the airframe), distinct ids.
    for (int i = 0; i < n && !refN_; ++i)
      if (IsFrame(root[i].xf)) refId_[refN_++] = root[i].id;
    if (!refN_) return;
    while (refN_ < kRefs) {
      int best = -1;
      double bestD = 0.5;
      for (int i = 0; i < n; ++i) {
        bool used = false;
        for (int k = 0; k < refN_; ++k) used = used || root[i].id == refId_[k];
        if (used || !IsFrame(root[i].xf)) continue;
        double d = 1e18;
        for (int k = 0; k < refN_; ++k)
          for (int j = 0; j < n; ++j)
            if (root[j].id == refId_[k]) d = std::min(d, Dist(root[i].xf.p, root[j].xf.p));
        if (d > bestD) bestD = d, best = i;
      }
      if (best < 0) break;
      refId_[refN_++] = root[best].id;
    }
  }
  int IndexOf(const void* key) const {
    const auto* end = keys_ + n_;
    const auto* at = std::find(keys_, end, key);
    return at == end ? -1 : static_cast<int>(at - keys_);
  }
  // A new entry for the key; -1: every slot is of a model in view.
  int NewSlot(const void* key) {
    const int i = n_ < kKeys ? n_++ : LongestAway();
    if (i < 0) return -1;
    keys_[i] = key;
    e_[i] = Entry{};
    return i;
  }
  int LongestAway() const {  // never joined ones first
    int o = -1;
    for (int i = 0; i < n_; ++i)
      if (e_[i].away && (o < 0 || (e_[i].mounted != e_[o].mounted ? e_[o].mounted : e_[i].seen < e_[o].seen))) o = i;
    return o;
  }
  void Join(Entry& e) {
    e.joined = e.mounted = true;
    e.misses = 0;
    ++joins;
  }
  void Leave(Entry& e) {
    e.joined = e.mounted = false;
    e.streak = e.misses = 0;
    for (Pose& p : e.place) p.ref = 0;
    ++leaves;
  }
  void Retrack(Entry& e, uint64_t id) {  // the poses were the old item's
    e.id = id;
    e.noItem = 0;
    e.mounted = e.joined;
    for (Pose& p : e.last) p.ref = 0;
    for (Pose& p : e.place) p.ref = 0;
    ++itemRepicks;
  }
};

// The joined keys for the watched root, published by the render thread once per frame (lock step) under g_lock.
const void* g_rigidRoot = nullptr;
const void* g_rigidKeys[RigidTracker::kKeys] = {};
int g_rigidCount = 0;
std::atomic<uint32_t> g_rigidLast{0}, g_rigidMax{0};
void PublishRigid(const void* root, const void* const* keys, int n) {
  AcquireSRWLockExclusive(&g_lock);
  bool same = g_rigidRoot == root && g_rigidCount == std::min(n, RigidTracker::kKeys);
  for (int i = 0; same && i < g_rigidCount; ++i) same = g_rigidKeys[i] == keys[i];
  g_rigidRoot = root;
  g_rigidCount = std::min(n, RigidTracker::kKeys);
  for (int i = 0; i < g_rigidCount; ++i) g_rigidKeys[i] = keys[i];
  if (!same) g_groupGen.fetch_add(1, std::memory_order_relaxed);
  ReleaseSRWLockExclusive(&g_lock);
  g_rigidLast.store(static_cast<uint32_t>(g_rigidCount), std::memory_order_relaxed);
  if (static_cast<uint32_t>(g_rigidCount) > g_rigidMax.load(std::memory_order_relaxed))
    g_rigidMax.store(static_cast<uint32_t>(g_rigidCount), std::memory_order_relaxed);
}

Group ForRoot(const void* root) {
  Group group{root};
  if (!root) return group;
  const bool graph = g_enabled.load(std::memory_order_relaxed);
  bool capped = false;
  AcquireSRWLockShared(&g_lock);
  if (g_linkedCount && g_epoch != g_frameHeapGen.load(std::memory_order_acquire))
    g_staleEpoch.fetch_add(1, std::memory_order_relaxed);
  if (graph && !g_overflow && g_linkedCount && g_epoch == g_frameHeapGen.load(std::memory_order_acquire)) {
    const size_t rootSlot = FindSlot(root, g_epoch);
    if (rootSlot < kMaxDrawKeys && g_entries[rootSlot].epoch == g_epoch && !g_entries[rootSlot].ambiguous) {
      const void* node = g_entries[rootSlot].ancestry.node;
      for (size_t i = 0; i < g_linkedCount; ++i) {
        const Entry& child = g_entries[g_linked[i]];
        const auto& a = child.ancestry;
        if (child.key == root || child.ambiguous ||
            std::find(a.parents, a.parents + a.count, node) == a.parents + a.count)
          continue;
        if (group.count == kMaxOwnKeys) {  // never a partial group: all of it or the root alone
          group.count = 0;
          capped = true;
          break;
        }
        group.children[group.count++] = child.key;
      }
    }
  }
  // The rigid-follow keys of this root (stores the scene graph does not parent), each once.
  if (!capped && g_rigidRoot == root)
    for (int i = 0; i < g_rigidCount; ++i) {
      const void* key = g_rigidKeys[i];
      if (!key || key == root || std::find(group.children, group.children + group.count, key) !=
                                     group.children + group.count)
        continue;
      if (group.count == kMaxOwnKeys) {
        group.count = 0;
        capped = true;
        break;
      }
      group.children[group.count++] = key;
    }
  ReleaseSRWLockShared(&g_lock);
  if (capped) g_capped.fetch_add(1, std::memory_order_relaxed);
  const auto n = static_cast<uint32_t>(group.count);
  g_lastCount.store(n, std::memory_order_relaxed);
  if (n > g_maxCount.load(std::memory_order_relaxed)) g_maxCount.store(n, std::memory_order_relaxed);
  std::sort(group.children, group.children + group.count, std::less<const void*>{});
  return group;
}

// ForRoot for per-pass callers (the recorder's RunPass, the stage-1 swap; review M3): the group built once per change
// of the records, the frame heap or the rigid keys, per thread.
Group ForRootCached(const void* root) {
  struct Cache { const void* root = nullptr; uint64_t gen = 0, heap = 0; bool enabled = false; Group group; };
  thread_local Cache c;
  const uint64_t gen = g_groupGen.load(std::memory_order_acquire);
  const uint64_t heap = g_frameHeapGen.load(std::memory_order_acquire);
  const bool enabled = g_enabled.load(std::memory_order_relaxed);
  if (c.gen == gen && c.heap == heap && c.enabled == enabled && c.root == root && root) return c.group;
  c.group = ForRoot(root);
  c.root = root;
  c.gen = gen;
  c.heap = heap;
  c.enabled = enabled;
  return c.group;
}

// MSVC's image-relative RTTI gives the non-virtual adjustment from ModelInstance to viObjectNode.
// Some render-only instances have no scene node. Unknown layouts never contribute to the join.
constexpr ptrdiff_t kNoNode = 4096;
ptrdiff_t NodeAdjustment(void* const* vt) {
  struct Hierarchy { uint32_t signature, attributes, count, bases; };
  struct Base { uint32_t type, contained; int32_t member, vbtable, vbase; };
  __try {
    const auto* col = static_cast<const sigscan::Col*>(vt[-1]);
    if (col->signature != 1 || col->cdOffset != 0 || col->offset >= kNoNode) return kNoNode;
    const auto* image = reinterpret_cast<const uint8_t*>(col) - col->self;
    if (!sigscan::InImage(image, col, sizeof(*col))) return kNoNode;
    const auto* h = reinterpret_cast<const Hierarchy*>(image + col->classDescriptor);
    if (!sigscan::InImage(image, h, sizeof(*h)) || h->count > 128) return kNoNode;
    const auto* bases = reinterpret_cast<const uint32_t*>(image + h->bases);
    if (!sigscan::InImage(image, bases, h->count * sizeof(*bases))) return kNoNode;
    ptrdiff_t result = kNoNode;
    bool hasModel = false;
    for (uint32_t i = 0; i < h->count; ++i) {
      const auto* b = reinterpret_cast<const Base*>(image + bases[i]);
      if (!sigscan::InImage(image, b, sizeof(*b))) return kNoNode;
      if (b->vbtable != -1 || b->member < 0 || b->member >= kNoNode) continue;
      const char* name = reinterpret_cast<const char*>(image + b->type + 16);
      if (!sigscan::InImage(image, name, sizeof(".?AVModelInstance@Graphics@@"))) continue;
      if (strcmp(name, ".?AVModelInstance@Graphics@@") == 0 && b->member == static_cast<int>(col->offset))
        hasModel = true;
      if (strcmp(name, ".?AVviObjectNode@@") == 0) {
        const ptrdiff_t offset = b->member - static_cast<ptrdiff_t>(col->offset);
        if (result != kNoNode && result != offset) return kNoNode;
        result = offset;
      }
    }
    return hasModel ? result : kNoNode;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kNoNode;
  }
}

using ParentFn = void*(__fastcall*)(const void*);
std::atomic<ParentFn> g_parent{nullptr};

// stop: the watched root's node; the walk ends at it (nothing above it changes the decision, review L1).
bool ReadAncestry(void* instance, Ancestry* result, const void* stop = nullptr) {
  auto parent = g_parent.load(std::memory_order_relaxed);
  if (!instance || !parent) return false;
  struct CacheEntry { void* const* vt = nullptr; ptrdiff_t adjustment = kNoNode; };
  thread_local CacheEntry cache[256];
  __try {
    auto* vt = *static_cast<void***>(instance);
    if (!vt) return false;
    CacheEntry& entry = cache[(reinterpret_cast<uintptr_t>(vt) >> 3) & 255];
    if (entry.vt != vt) entry = {vt, NodeAdjustment(vt)};
    if (entry.adjustment == kNoNode) return false;
    result->node = static_cast<const uint8_t*>(instance) + entry.adjustment;
    // The nearest kMaxParents ancestors: a store sits a few levels below the airframe, whatever lies above it (a
    // deeper chain is truncated, not refused: refusing dropped every model of an aircraft placed deep in the graph).
    for (const void* p = parent(result->node); p && result->count < kMaxParents; p = parent(p)) {
      if (p == result->node ||
          std::find(result->parents, result->parents + result->count, p) != result->parents + result->count)
        return false;  // a cycle: not a scene graph we understand
      result->parents[result->count++] = p;
      if (p == stop) break;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Every class of DCS 2.9.32 that derives from both viObjectNode and Graphics::ModelInstance has the ModelInstance base
// 48 bytes after the viObjectNode one (RTTI of edObjects, Terrain, Transport, Weapons, WeaponsBase, WeaponBlocks,
// Visualizer and animator_logic: lLandObject, viMovingObject, woCar, wMissileOnPilon, ... at 0 / 48;
// CrewMemberAttachmentNode at 152 / 200). A root whose class has no readable RTTI takes its node from that layout: it
// is used only as the value children's RTTI-checked parent chains must contain, so a wrong guess matches nothing.
constexpr ptrdiff_t kNodeToModel = 48;
bool ReadVt(const void* instance, const void** vt) {
  __try {
    *vt = *static_cast<void* const*>(instance);
    return *vt != nullptr;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// Diagnostics (CockpitTrueIpdLog): the airframe's instance and its scene-graph chain, and for up to kProbes model
// instances the render thread names (other models near the eyes) their instance, vtable, viObjectNode adjustment and
// full parent chain with each parent's vtable. Filled by the parse threads, read under g_diagLock.
constexpr int kProbes = 8;
struct Diag {
  const void* key = nullptr;
  const void* inst = nullptr;
  const void* vt = nullptr;
  ptrdiff_t adj = kNoNode;
  const void* node = nullptr;
  const void* parents[kMaxParents] = {};
  const void* parentVt[kMaxParents] = {};
  int count = 0;
  bool chainOk = false;  // the parent walk ended normally (null parent or depth limit), no fault
  uint64_t epoch = 0;
};
SRWLOCK g_diagLock = SRWLOCK_INIT;
std::atomic<bool> g_diagOn{false};
std::atomic<const void*> g_probeKeys[kProbes] = {};
Diag g_probeOut[kProbes];
Diag g_rootDiag;
void ChainOf(const void* node, Diag* d) {
  auto parent = g_parent.load(std::memory_order_relaxed);
  d->node = node;
  d->count = 0;
  d->chainOk = false;
  if (!parent || !node) return;
  __try {
    for (const void* p = parent(node); p && d->count < static_cast<int>(kMaxParents); p = parent(p)) {
      d->parents[d->count] = p;
      d->parentVt[d->count] = *static_cast<void* const*>(p);
      ++d->count;
    }
    d->chainOk = true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}
void DiagObserve(uint64_t epoch, const void* root, const void* key, void* instance) {
  if (!g_diagOn.load(std::memory_order_relaxed)) return;
  int slot = -1;
  if (key != root)
    for (int i = 0; i < kProbes; ++i)
      if (g_probeKeys[i].load(std::memory_order_relaxed) == key) slot = i;
  if (key != root && slot < 0) return;
  Diag d;
  d.key = key;
  d.inst = instance;
  d.epoch = epoch;
  if (!ReadVt(instance, &d.vt)) return;
  d.adj = NodeAdjustment(static_cast<void* const*>(d.vt));
  const void* node = d.adj != kNoNode ? static_cast<const uint8_t*>(instance) + d.adj
                                      : static_cast<const uint8_t*>(instance) - kNodeToModel;
  ChainOf(node, &d);
  AcquireSRWLockExclusive(&g_diagLock);
  if (key == root) g_rootDiag = d;
  else g_probeOut[slot] = d;
  ReleaseSRWLockExclusive(&g_diagLock);
}

// Parse thread: one model instance's observation for the watched root. The root publishes its node; another model
// is recorded only when the root's node is among its parents or its key was recorded as a member before.
void Observe(uint64_t epoch, const void* root, const void* key, void* instance) {
  if (!root || !key || !instance) return;
  DiagObserve(epoch, root, key, instance);
  Ancestry a;
  const void* stop = key != root && g_watchedNodeRoot.load(std::memory_order_acquire) == root
                         ? g_watchedNode.load(std::memory_order_relaxed)
                         : nullptr;
  if (!ReadAncestry(instance, &a, stop)) {
    if (key != root) return;
    a = Ancestry{};
    a.node = static_cast<const uint8_t*>(instance) - kNodeToModel;
    g_rootByLayout.fetch_add(1, std::memory_order_relaxed);
  }
  if (key == root) {
    if (g_watchedNodeRoot.load(std::memory_order_acquire) != root) {
      ClearMembers();
      g_watchedNode.store(a.node, std::memory_order_relaxed);
      g_watchedNodeRoot.store(root, std::memory_order_release);
    } else if (g_watchedNode.load(std::memory_order_relaxed) != a.node) {
      g_watchedNode.store(a.node, std::memory_order_relaxed);
    }
  } else {
    const void* node = g_watchedNodeRoot.load(std::memory_order_acquire) == root
                           ? g_watchedNode.load(std::memory_order_relaxed)
                           : nullptr;
    const bool child = node && std::find(a.parents, a.parents + a.count, node) != a.parents + a.count;
    const bool known = IsMember(key);
    if (!child && !known) return;
    if (child && !known) AddMember(key);
  }
  Record(epoch, key, a);
}

}  // namespace ownattach
