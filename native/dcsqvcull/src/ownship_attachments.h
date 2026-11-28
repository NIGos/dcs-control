// The scene graph owns parentage. The draw lists only carry a model instance's texture key.
// Join the two while NGModel emits the draw lists, and retire that join when their frame heap is recycled.
#pragma once

namespace ownattach {

constexpr size_t kMaxParents = 8;
constexpr size_t kMaxDrawKeys = 16384;
constexpr size_t kMaxLinkedKeys = 4096;
constexpr size_t kMaxOwnKeys = 64;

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

size_t FindSlot(const void* key, uint64_t epoch) {
  size_t slot = ((reinterpret_cast<uintptr_t>(key) >> 3) * 0x9e3779b97f4a7c15ull >> 50) & (kMaxDrawKeys - 1);
  for (size_t n = 0; n < kMaxDrawKeys; ++n, slot = (slot + 1) & (kMaxDrawKeys - 1))
    if (g_entries[slot].epoch != epoch || g_entries[slot].key == key) return slot;
  return kMaxDrawKeys;
}

void Record(uint64_t epoch, const void* key, const Ancestry& ancestry) {
  if (!key || !ancestry.node || ancestry.count > kMaxParents) return;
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
  AcquireSRWLockShared(&g_lock);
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
        if (group.count == kMaxOwnKeys) {
          group.count = 0;
          break;
        }
        group.children[group.count++] = child.key;
      }
    }
  }
  ReleaseSRWLockShared(&g_lock);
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
using SceneVtblFn = const void*(*)();
std::atomic<ParentFn> g_parent{nullptr};
std::atomic<SceneVtblFn> g_sceneVtbl{nullptr};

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
    for (const void* p = parent(result->node); p; p = parent(p)) {
      if (p == result->node || result->count == kMaxParents ||
          std::find(result->parents, result->parents + result->count, p) != result->parents + result->count)
        return false;
      result->parents[result->count++] = p;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

}  // namespace ownattach
