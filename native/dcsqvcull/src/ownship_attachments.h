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
constexpr size_t kMaxOwnKeys = 128;  // models mounted on the ownship (pylons, racks, stores, crew)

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
//  - Reference: up to kRefs items of the airframe (spread apart), each frame the first one that is still rigid with
//    another (a moving flap, canopy or gear leg is never the reference); no rigid pair: nothing is decided.
//  - Radius: the largest distance of an airframe item from the airframe's centre seen so far, plus kRadiusMargin.
//    A wingman in close formation is a separate airframe beyond it (and its far items are, whatever its nearest one).
//  - Evidence: only frames in which the airframe moved (kMoveMin / kTurnMin) count; parked, everything near looks
//    rigid. kJoinFrames consecutive rigid moving frames join; kLeaveMisses non-rigid (or out of radius) frames leave (a
//    released store falls away within a few frames); a key unseen for kForgetFrames is forgotten (a freed slot).
//  - Reused slot: a key that turns up elsewhere is not rigid with its last relative pose: it leaves, starts over.
//  - Only the items in view count: a model seen once with an item beyond the radius (a wingman whose far wing was out
//    of view in the other frames, a released store falling away) is excluded until it is forgotten.
//  - Recall (live 2026-11-28: the stores of the wing the head turned away from were forgotten after kForgetFrames and
//    took kJoinFrames, about half a second at DCS's 45 fps, to join again when the head came back, drawn from DCS's
//    camera meanwhile): a joined key that is forgotten keeps its relative pose for kRecallFrames; seen again with its
//    tracked item at that same pose (kPosTol / kRotTol) and inside the radius, it joins in that frame. Any other pose
//    (a released store, a freed instance reused by another model) drops the memory and the key starts over.
//  - Review 2026-11-28: forgetting and memory expiry run on every frame, also one without a rigid reference pair (L2),
//    and the references are picked again after kRepickFrames frames without a pair; evidence counts only while the
//    airframe moves faster than kJoinSpeed (a carrier deck at up to ~15 m/s carries its props rigidly with a parked
//    aircraft, L3; with dt unknown the old per-frame rule applies); a joined key whose pose jumps (kJumpPos /
//    kJumpRot in one frame: a freed instance reused by another model inside the radius) leaves at once (L5).
//  - Cost: one pass over the frame's observations, at most kKeys tracked keys, linear lookups.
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
  static constexpr int kKeys = 64, kRefs = 3;
  static constexpr int kJoinFrames = 20, kLeaveMisses = 3, kForgetFrames = 90, kRecallFrames = 2700;
  static constexpr double kPosTol = 0.02, kRotTol = 0.01;      // m, matrix element (about 0.6 deg)
  static constexpr double kMoveMin = 0.005, kTurnMin = 0.0005;  // per frame: m, matrix element
  static constexpr double kRadiusMargin = 1.5, kRadiusMin = 3.0, kRadiusMax = 25.0;
  static constexpr int kRepickFrames = 90;
  static constexpr double kJoinSpeed = 20.0;               // m/s
  static constexpr double kJumpPos = 0.25, kJumpRot = 0.2;  // m, matrix element (about 11 deg) in one frame
  // Review 2026-11-29 (4): a key seen for kItemRepickFrames frames without its tracked item (a LOD change swaps the
  // items, a freed key reused by another model) tracks an item it shows now, from a first pose: its rigid checks run
  // again (a store released after a LOD change leaves; a reused key that is not rigid leaves).
  static constexpr int kItemRepickFrames = 10;
  uint64_t joins = 0, leaves = 0, skipped = 0, forgotten = 0, recalled = 0, repicks = 0, jumps = 0, itemRepicks = 0;

  void Reset() { *this = RigidTracker{}; }
  double Radius() const { return radius_; }
  bool IsJoined(const void* key) const {
    for (int i = 0; i < n_; ++i)
      if (e_[i].key == key) return e_[i].joined;
    return false;
  }
  // The key was forgotten while joined and is remembered for a recall (the caller's log line).
  bool Remembers(const void* key) const {
    for (int i = 0; i < m_n_; ++i)
      if (m_[i].key == key) return true;
    return false;
  }
  // The key joined in this frame by a recall.
  bool RecalledAt(const void* key, uint64_t frame) const {
    for (int i = 0; i < n_; ++i)
      if (e_[i].key == key) return e_[i].recalledAt == frame && frame != 0;
    return false;
  }
  int Tracked() const { return n_; }
  int Joined(const void** out, int max) const {
    int n = 0;
    for (int i = 0; i < n_ && n < max; ++i)
      if (e_[i].joined) out[n++] = e_[i].key;
    return n;
  }

  // dt: seconds since the previous frame (0: unknown, the per-frame motion rule alone).
  void Frame(uint64_t frame, const RigidObs* root, int nRoot, const RigidObs* other, int nOther, double dt = 0) {
    FrameBody(frame, root, nRoot, other, nOther, dt);
    Expire(frame);
  }

 private:
  void FrameBody(uint64_t frame, const RigidObs* root, int nRoot, const RigidObs* other, int nOther, double dt) {
    if (!nRoot) return;
    if (!refN_) PickRefs(root, nRoot);
    const RigidObs* ref[kRefs] = {};
    for (int k = 0; k < refN_; ++k)
      for (int i = 0; i < nRoot && !ref[k]; ++i)
        if (root[i].id == refId_[k]) ref[k] = &root[i];
    // The frame's reference: a reference item still rigid with another one since the last frame.
    int f = -1;
    bool measured = false;
    for (int a = 0; a < refN_ && f < 0; ++a) {
      if (!ref[a]) continue;
      for (int b = 0; b < refN_; ++b) {
        if (b == a || !ref[b] || !refHave_[a][b]) continue;
        measured = true;
        if (Rigid(refRel_[a][b], Rel(ref[a]->xf, ref[b]->xf))) {
          f = a;
          break;
        }
      }
    }
    for (int a = 0; a < refN_; ++a)
      for (int b = 0; b < refN_; ++b)
        if (a != b && ref[a] && ref[b]) refRel_[a][b] = Rel(ref[a]->xf, ref[b]->xf), refHave_[a][b] = true;
    if (f < 0) {
      if (measured) ++skipped;  // every reference moved against the others: no decision this frame
      for (int a = 0; a < refN_ && !measured; ++a)
        if (ref[a]) lastRef_ = ref[a]->xf, lastRefId_ = refId_[a];
      if (++noPair_ >= kRepickFrames) {  // the references are gone or all move: pick them again
        refN_ = 0;
        noPair_ = 0;
        for (auto& row : refHave_)
          for (bool& h : row) h = false;
        ++repicks;
      }
      return;
    }
    noPair_ = 0;
    const RigidXf& F = ref[f]->xf;
    // The airframe's centre (its items' mean origin): the radius and the stores' extent are measured from it.
    double c[3] = {};
    for (int i = 0; i < nRoot; ++i)
      for (int k = 0; k < 3; ++k) c[k] += root[i].xf.p[k] / nRoot;
    double extent = 0;
    for (int i = 0; i < nRoot; ++i) extent = std::max(extent, Dist(root[i].xf.p, c));
    radius_ = std::max(radius_, std::clamp(extent + kRadiusMargin, kRadiusMin, kRadiusMax));
    const double step = Dist(F.p, lastRef_.p);
    const bool sameRef = lastRefId_ == refId_[f];  // poses relative to the same item as last frame's
    const bool moved = sameRef && (step > kMoveMin || RotDiff(F.r, lastRef_.r) > kTurnMin) &&
                       (!(dt > 0) || step > kJoinSpeed * dt);
    lastRef_ = F;
    lastRefId_ = refId_[f];
    // Per key: its farthest item from the reference, and its tracked item's pose relative to the reference.
    for (int i = 0; i < n_; ++i) e_[i].extent = -1, e_[i].hasNow = false, e_[i].hasAny = false;
    for (int i = 0; i < nOther; ++i) {
      const RigidObs& o = other[i];
      if (!o.key || o.key == root[0].key) continue;
      Entry* e = Find(o.key, true);
      if (!e) continue;
      if (!e->id) {  // a remembered key tracks the item it was remembered by
        const Memo* m = FindMemo(o.key);
        e->id = m ? m->id : o.id;
      }
      e->extent = std::max(e->extent, Dist(o.xf.p, c));
      if (o.id == e->id && !e->hasNow) e->now = Rel(F, o.xf), e->hasNow = true;
      if (!e->hasAny) e->anyId = o.id, e->anyNow = Rel(F, o.xf), e->hasAny = true;
    }
    for (int i = 0; i < n_; ++i) {
      Entry& e = e_[i];
      if (e.extent < 0) continue;  // not seen this frame
      e.seen = frame;
      if (e.hasNow) {
        e.noNow = 0;
      } else if (e.hasAny && ++e.noNow >= kItemRepickFrames) {
        e.id = e.anyId;
        e.now = e.anyNow;
        e.hasNow = true;
        e.hasLast = false;
        e.noNow = 0;
        ++itemRepicks;
      }
      const bool inside = e.extent <= radius_;
      const bool hadLast = e.hasLast;
      bool rigid = false;
      if (inside && e.hasNow && hadLast) rigid = Rigid(e.last, e.now);
      if (e.joined && e.hasNow && hadLast && sameRef &&
          (Dist(e.last.p, e.now.p) > kJumpPos || RotDiff(e.last.r, e.now.r) > kJumpRot)) {
        Leave(e);  // a jump: another model under a reused key, not a store sliding off its rail
        ++jumps;
      }
      if (!hadLast && e.hasNow) {  // first pose of a key: a recall when it was forgotten while joined, at this pose
        if (Memo* m = FindMemo(e.key)) {
          if (inside && !e.outside && !e.joined && m->id == e.id && Rigid(m->rel, e.now)) {
            e.joined = true;
            e.streak = kJoinFrames;
            e.recalledAt = frame;
            ++joins;
            ++recalled;
          }
          *m = m_[--m_n_];
        }
      }
      if (e.hasNow) e.last = e.now, e.hasLast = true;
      if (!inside) {  // sticky: a model ever seen reaching beyond the radius never joins, and leaves at once
        e.outside = true;
        if (e.joined) Leave(e);
      }
      if (!inside || (e.hasNow && hadLast && !rigid)) {
        e.streak = 0;
        if (e.joined && ++e.misses >= kLeaveMisses) Leave(e);
      } else if (rigid) {
        e.misses = 0;
        if (!e.joined && !e.outside && moved && ++e.streak >= kJoinFrames) {
          e.joined = true;
          ++joins;
        }
      }
    }
  }

  // Forgetting and memory expiry: every frame, whatever was decided (review L2).
  void Expire(uint64_t frame) {
    // Forget keys not seen for a while (a freed model instance; its pointer may come back as another model).
    for (int i = 0; i < n_;) {
      if (frame > e_[i].seen + kForgetFrames) {
        if (e_[i].joined) {
          ++leaves;
          ++forgotten;
          if (e_[i].hasLast) Remember(e_[i], frame);
        }
        e_[i] = e_[--n_];
      } else {
        ++i;
      }
    }
    for (int i = 0; i < m_n_;) {
      if (frame > m_[i].at + kRecallFrames) m_[i] = m_[--m_n_];
      else ++i;
    }
  }

 public:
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
  struct Entry {
    const void* key = nullptr;
    uint64_t id = 0, seen = 0;
    RigidXf last, now;
    bool hasLast = false, hasNow = false, joined = false, outside = false;
    int streak = 0, misses = 0;
    double extent = -1;
    uint64_t recalledAt = 0;
    int noNow = 0;           // consecutive seen frames without the tracked item
    uint64_t anyId = 0;      // this frame: the first item seen of the key, and its pose
    RigidXf anyNow;
    bool hasAny = false;
  };
  struct Memo {  // a joined key forgotten while unseen: its tracked item's last pose relative to the reference
    const void* key = nullptr;
    uint64_t id = 0, at = 0;
    RigidXf rel;
  };
  Entry e_[kKeys];
  int n_ = 0;
  Memo m_[kKeys];
  int m_n_ = 0;
  uint64_t refId_[kRefs] = {};
  int refN_ = 0;
  RigidXf refRel_[kRefs][kRefs];
  bool refHave_[kRefs][kRefs] = {};
  RigidXf lastRef_;
  uint64_t lastRefId_ = 0;
  int noPair_ = 0;
  double radius_ = 0;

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
  void PickRefs(const RigidObs* root, int n) {
    // The first item, then the item farthest from the chosen ones (a spread of the airframe), distinct ids.
    refId_[refN_++] = root[0].id;
    while (refN_ < kRefs) {
      int best = -1;
      double bestD = 0.5;
      for (int i = 0; i < n; ++i) {
        bool used = false;
        for (int k = 0; k < refN_; ++k) used = used || root[i].id == refId_[k];
        if (used) continue;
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
  Memo* FindMemo(const void* key) {
    for (int i = 0; i < m_n_; ++i)
      if (m_[i].key == key) return &m_[i];
    return nullptr;
  }
  void Remember(const Entry& e, uint64_t frame) {
    Memo* m = FindMemo(e.key);
    if (!m) {
      if (m_n_ == kKeys) {  // full: the oldest goes
        int o = 0;
        for (int i = 1; i < m_n_; ++i)
          if (m_[i].at < m_[o].at) o = i;
        m_[o] = m_[--m_n_];
      }
      m = &m_[m_n_++];
    }
    *m = Memo{e.key, e.id, frame, e.last};
  }
  Entry* Find(const void* key, bool add) {
    for (int i = 0; i < n_; ++i)
      if (e_[i].key == key) return &e_[i];
    if (!add || n_ == kKeys) return nullptr;
    e_[n_] = Entry{};
    e_[n_].key = key;
    return &e_[n_++];
  }
  void Leave(Entry& e) {
    e.joined = false;
    e.streak = 0;
    e.misses = 0;
    ++leaves;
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
