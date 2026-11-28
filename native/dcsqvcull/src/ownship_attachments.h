// The scene graph owns parentage. The draw lists only carry a model instance's texture key.
// Join the two while NGModel emits the draw lists, and retire that join when their frame heap is recycled.
// Only the watched root (the locked ownship), its descendants and keys seen as its members before take the lock
// (Observe): every other model instance of the scene costs its parent walk only, and the table holds the ownship's
// models alone (it no longer fills up in a dense scene, which dropped the whole group).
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

  bool Contains(const void* key) const {
    return key && (key == root || std::find(children, children + count, key) != children + count);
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
std::atomic<bool> g_enabled{false};
std::atomic<const void*> g_watchedRoot{nullptr};
// NGModel's SceneRenderable vtable, published by the render thread with the watched root (no module lookup per parse).
std::atomic<const void*> g_sceneVt{nullptr};
// The watched root's scene node (written by the parse thread that sees the root; stable while that root is watched)
// and the root it belongs to, so a node is never paired with a later root.
std::atomic<const void*> g_watchedNode{nullptr};
std::atomic<const void*> g_watchedNodeRoot{nullptr};
// Keys recorded as descendants of the root (a 64-bit Bloom mask): such a key observed without the root among its
// parents (a detach between two collects) still reaches Record, which marks it ambiguous.
std::atomic<uint64_t> g_memberBloom{0};
// Statistics: lock-taking observations, groups truncated by the cap (dropped to the root alone), groups asked for
// while the recorded epoch is older than the current frame heap, the last and largest group size.
std::atomic<uint64_t> g_records{0}, g_capped{0}, g_staleEpoch{0};
// Root observations whose scene node came from DCS's layout (kNodeToModel), not from RTTI: the airframe's class has
// no readable RTTI (live 2026-11-28, AH-64D: 0 observations recorded with the ownship locked; DCS's World.dll, which
// holds the aircraft classes, carries no RTTI names at all).
std::atomic<uint64_t> g_rootByLayout{0};
std::atomic<uint32_t> g_lastCount{0}, g_maxCount{0};
inline uint64_t BloomBit(const void* key) {
  return 1ull << ((reinterpret_cast<uintptr_t>(key) >> 4) * 0x9e3779b97f4a7c15ull >> 58);
}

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
    if (epoch != g_epoch) {
      g_epoch = epoch;
      g_linkedCount = 0;
      g_overflow = false;
    }
    if (!g_overflow) {
      const size_t slot = FindSlot(key, epoch);
      if (slot == kMaxDrawKeys) {
        g_overflow = true;
      } else {
        Entry& e = g_entries[slot];
        if (e.epoch != epoch) {
          e = {epoch, key, ancestry, false};
          if (ancestry.count) {
            if (g_linkedCount == kMaxLinkedKeys) g_overflow = true;
            else g_linked[g_linkedCount++] = slot;
          }
        } else if (e.ancestry.node != ancestry.node || e.ancestry.count != ancestry.count ||
                   !std::equal(ancestry.parents, ancestry.parents + ancestry.count, e.ancestry.parents)) {
          // A reused key or two observations on opposite sides of a detach cannot prove ownership.
          e.ambiguous = true;
        }
      }
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
}

Group ForRoot(const void* root) {
  Group group{root};
  if (!root || !g_enabled.load(std::memory_order_relaxed)) return group;
  bool capped = false;
  AcquireSRWLockShared(&g_lock);
  if (g_linkedCount && g_epoch != g_frameHeapGen.load(std::memory_order_acquire))
    g_staleEpoch.fetch_add(1, std::memory_order_relaxed);
  if (!g_overflow && g_linkedCount && g_epoch == g_frameHeapGen.load(std::memory_order_acquire)) {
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
  ReleaseSRWLockShared(&g_lock);
  if (capped) g_capped.fetch_add(1, std::memory_order_relaxed);
  const auto n = static_cast<uint32_t>(group.count);
  g_lastCount.store(n, std::memory_order_relaxed);
  if (n > g_maxCount.load(std::memory_order_relaxed)) g_maxCount.store(n, std::memory_order_relaxed);
  std::sort(group.children, group.children + group.count, std::less<const void*>{});
  return group;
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

bool ReadAncestry(void* instance, Ancestry* result) {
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
  if (!ReadAncestry(instance, &a)) {
    if (key != root) return;
    a = Ancestry{};
    a.node = static_cast<const uint8_t*>(instance) - kNodeToModel;
    g_rootByLayout.fetch_add(1, std::memory_order_relaxed);
  }
  if (key == root) {
    if (g_watchedNodeRoot.load(std::memory_order_acquire) != root) {
      g_memberBloom.store(0, std::memory_order_relaxed);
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
    const uint64_t bit = BloomBit(key);
    const bool known = (g_memberBloom.load(std::memory_order_relaxed) & bit) != 0;
    if (!child && !known) return;
    if (child && !known) g_memberBloom.fetch_or(bit, std::memory_order_relaxed);
  }
  Record(epoch, key, a);
}

}  // namespace ownattach
