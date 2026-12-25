// Compaction (both recorders); the texture classes and the texture table
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Compaction (render thread; both recorders)
// ---------------------------------------------------------------------------
// Entries are copied whole: their atomics are plain lock-free words (the
// source is no longer written but for lastUse, which a running job of the old
// tables may still store), then every held reference is taken again, so each
// table releases its own references when it is freed.
static_assert(sizeof(std::atomic<void*>) == sizeof(void*) && std::atomic<void*>::is_always_lock_free &&
                  sizeof(std::atomic<int>) == sizeof(int) && std::atomic<uint32_t>::is_always_lock_free,
              "table entries are copied as plain words");
template <class E>
void CopyEntry(E& d, const E& s) {
  memcpy(static_cast<void*>(&d), static_cast<const void*>(&s), sizeof(E));
}
inline void AddRefIf(IUnknown* p) {
  if (p) p->AddRef();
}

struct CompactStats {
  uint32_t keysIn = 0, keysOut = 0, meshesIn = 0, meshesOut = 0, readsIn = 0, readsOut = 0;
  // Dropped: unused for kEvictAge, retired keys past their cooldown, superseded meshes past theirs.
  uint32_t aged = 0, retired = 0, stale = 0;
  double ms = 0;
};

// When a compaction is due (CompactDue) and what the last one left.
struct CompactPlan {
  uint32_t nextKeys = kKeyTable / 2, nextMeshes = kMeshTable / 2, nextReads = ~0u;
  uint64_t fullAt = 0;  // the table-full count at the last compaction
  uint32_t lastAt = 0;
  bool ran = false;
};
inline bool CompactDue(const CompactPlan& p, uint32_t keys, uint32_t meshes, uint32_t reads, uint64_t full,
                       uint32_t now) {
  if (keys >= p.nextKeys || meshes >= p.nextMeshes || reads >= p.nextReads) return true;
  return full != p.fullAt && (!p.ran || now - p.lastAt >= kCompactRetry);
}
inline uint32_t NextAt(uint32_t used, uint32_t size) {
  const uint32_t a = used + size / 16;
  return a > size / 2 ? a : size / 2;
}
inline void CompactDone(CompactPlan& p, uint32_t keys, uint32_t keySize, uint32_t meshes, uint64_t full,
                        uint32_t now) {
  p.nextKeys = NextAt(keys, keySize);
  p.nextMeshes = NextAt(meshes, static_cast<uint32_t>(kMeshTable));
  p.fullAt = full;
  p.lastAt = now;
  p.ran = true;
}

// The meshes worth keeping of `from`, into `to` (allocated, empty): looked up
// in the last `age` render entries, or superseded within kMeshCooldown.
void CompactMeshes(const Tables& from, Tables& to, uint32_t now, uint32_t age, CompactStats& cs) {
  if (!from.meshes) return;
  for (size_t i = 0; i < kMeshTable; ++i) {
    const MeshEntry& e = from.meshes[i];
    void* key = e.mesh.load(std::memory_order_acquire);
    if (!key) continue;
    ++cs.meshesIn;
    if (e.state.load(std::memory_order_acquire) == kStale) {
      if (now + 1 - e.staleAt >= kMeshCooldown) {
        ++cs.stale;
        continue;
      }
    } else if (!Young(now, e.lastUse.load(std::memory_order_relaxed), age)) {
      ++cs.aged;
      continue;
    }
    MeshEntry* d = NewMesh(to, key, e.shader, e.tech);
    if (!d) {
      ++cs.aged;
      continue;
    }
    CopyEntry(*d, e);
    AddRefIf(d->il);
    PublishMesh(to, *d, key);
    ++cs.meshesOut;
  }
}

void AddRefKey(KeyEntry& k) {
  AddRefIf(k.vs), AddRefIf(k.dss), AddRefIf(k.bs), AddRefIf(k.rs), AddRefIf(k.ps);
  for (ID3D11SamplerState* q : k.psSamp) AddRefIf(q);
}

// The keys and meshes worth keeping of `from`, into `to` (allocated, empty).
// Keys: looked up in the last `age` render entries; retired ones while they
// cool down (KeyCooling). No reader of `to` exists yet.
void CompactInto(const Tables& from, Tables& to, uint32_t now, uint32_t age, CompactStats& cs) {
  if (from.keys)
    for (size_t i = 0; i < kKeyTable; ++i) {
      const KeyEntry& e = from.keys[i];
      void* key = e.shader.load(std::memory_order_acquire);
      if (!key) continue;
      ++cs.keysIn;
      if (e.state.load(std::memory_order_acquire) == kRetired) {
        if (now + 1 - e.retiredAt >= kKeyCooldown) {
          ++cs.retired;
          continue;
        }
      } else if (!Young(now, e.lastUse.load(std::memory_order_relaxed), age)) {
        ++cs.aged;
        continue;
      }
      KeyEntry* d = NewKey(to, key, e.tech, e.flags);
      if (!d) {
        ++cs.aged;
        continue;
      }
      CopyEntry(*d, e);
      AddRefKey(*d);
      PublishKey(to, *d, key);
      ++cs.keysOut;
    }
  CompactMeshes(from, to, now, age, cs);
}

// A job snapshot `a` still points at one of `old`'s arrays.
inline bool SharesArrays(const Tables& a, const Tables& old) {
  return (old.keys && a.keys == old.keys) || (old.meshes && a.meshes == old.meshes);
}

inline std::string CompactText(const CompactStats& c) {
  char b[320];
  snprintf(b, sizeof(b),
           "keys %u -> %u, meshes %u -> %u%s; dropped %u unused for %u render entries, %u retired keys and %u "
           "superseded meshes past their cooldown; %.2f ms",
           c.keysIn, c.keysOut, c.meshesIn, c.meshesOut,
           c.readsIn ? (", read sets " + std::to_string(c.readsIn) + " -> " + std::to_string(c.readsOut)).c_str()
                     : "",
           c.aged, kEvictAge, c.retired, c.stale, c.ms);
  return b;
}

// ---------------------------------------------------------------------------
// Textures (S4)
// ---------------------------------------------------------------------------
// DX11Texture with an inner class whose vt[18]/getDesc need no replay
// (shadow_tex.h exactness part 2): the classes slot 26 and SkipSet handle
// without side effects but the streaming request.
inline bool InnerOk(const gbbatch::TexEnv& env, const void* iv);  // below (texture table)
inline bool TexClassOk(const gbbatch::TexEnv& env, const uint8_t* tex) {
  if (*reinterpret_cast<void* const*>(tex) != env.texVtbl) return false;
  const void* inner = *reinterpret_cast<void* const*>(tex + 0x10);
  const void* iv = inner ? *static_cast<void* const*>(inner) : nullptr;
  return InnerOk(env, iv);
}

// getSRV would swap the streamed mip sets (SkipSet's condition, shadow_tex.h).
inline bool SwapDue(const uint8_t* tex, int64_t aux) {
  if (aux != -1 || *reinterpret_cast<void* const*>(tex + 0x190)) return false;
  const uint8_t* back = *reinterpret_cast<uint8_t* const*>(tex + 0x1a0);
  return !back || gbbatch::SetReady(back);
}

using Tex23Fn = uint64_t(__fastcall*)(void* tex, uint64_t packedSize);

// ---------------------------------------------------------------------------
// The render-target inner class (DX11TextureInternalImpl, dx11backend
// 0xb28d8) [V dx11backend 2.9.30]: getDesc's inner vt[4] 0x111a0 is a plain
// getter (mov eax, [rcx+0x50]); slot 26's tex vt[18] -> inner vt[8] 0x33f70
// generates the mips once after the target was drawn to: if !byte [inner+0x54]
// and the texture's flags [[inner+8]+0x44] & 0x10, immediate context
// GenerateMips([tex+0x190]) and the byte set to 1. Its view is [tex+0x190]
// (getSRV's +0x190 path). Supported by replaying vt[18] on the render thread
// at the exec entry, after the checks and before the list: the draws before
// the texture's first use in the list do not use it, so the mips are the ones
// that first use would have generated [I].
// Update-robust (wave 1, S4): the vtable by its RTTI name and slot 8 by its
// whole .pdata extent and masked hash (resolve/manifest_gen.h kLeverInnerRt),
// slot 4 by its four position-free bytes: on any build where they are
// unchanged. kInnerRtVtbl / kInnerRtSlot8 are the analysed build's (oracles).
// ---------------------------------------------------------------------------
constexpr uint32_t kInnerRtVtbl = 0xb28d8;
constexpr uint8_t kInnerRtSlot4[] = {0x8b, 0x41, 0x50, 0xc3};
constexpr uint8_t kInnerRtSlot8[] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x80, 0x79, 0x54, 0x00, 0x48, 0x8b, 0xd9, 0x75, 0x56, 0x48, 0x8b, 0x41,
    0x08, 0xf6, 0x40, 0x44, 0x10, 0x74, 0x4c, 0x48, 0x83, 0xb8, 0x88, 0x01, 0x00, 0x00, 0x00, 0x75, 0x18, 0x4c,
    0x8d, 0x05, 0x66, 0x1c, 0x08, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x0d, 0xda, 0xca, 0x07, 0x00,
    0xe8, 0x85, 0x0f, 0xfd, 0xff, 0x48, 0x8b, 0x53, 0x08, 0x48, 0x8b, 0x82, 0x88, 0x01, 0x00, 0x00, 0x48, 0x8b,
    0x92, 0x90, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x88, 0xf8, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x49, 0x30, 0x48, 0x8b,
    0x01, 0xff, 0x90, 0xb0, 0x01, 0x00, 0x00, 0xc6, 0x43, 0x54, 0x01, 0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3};
const void* g_innerRt = nullptr;  // its vtable once verified (both recorders' installs)

// The class in dx11backend image `dx` through Engine `e` (production: the
// payload's; tests: a private one): its vtable RVA, 0 when refused.
uint32_t InnerRtIn(resolve::Engine& e, const uint8_t* dx) {
  namespace rg = resolve::gen;
  if (!dx) return 0;
  e.ResolveModule(rg::kdx11backend, dx);
  if (!e.Lever(rg::kLeverInnerRt).ready) return 0;
  const uint32_t vt = e.Dep(rg::DX_innerRtVtbl).rva;
  void* const* slot4 = reinterpret_cast<void* const*>(dx + vt) + 4;
  void* p4 = resolve::g_slotRead ? resolve::g_slotRead(const_cast<void**>(slot4)) : *slot4;
  const uint32_t r4 = resolve::pe::PtrToRva(dx, reinterpret_cast<uint64_t>(p4));
  if (!r4 || !resolve::pe::InCode(dx, r4, sizeof(kInnerRtSlot4)) ||
      memcmp(dx + r4, kInnerRtSlot4, sizeof(kInnerRtSlot4)) != 0)
    return 0;
  return vt;
}

// Finds and verifies the class in dx11backend (base dx) by content. False:
// not supported (refused as before).
bool InitInnerRt(uint8_t* dx) {
  if (g_innerRt) return true;
  if (!dx) return false;
  uint32_t vt = 0;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    vt = InnerRtIn(resolve::payload::Get(), dx);
  }
  if (!vt) return false;
  g_innerRt = dx + vt;
  return true;
}

// The replicated inner classes: file, array, dummy, and the render target once verified.
inline bool InnerOk(const gbbatch::TexEnv& env, const void* iv) {
  return iv && (iv == env.inner[0] || iv == env.inner[1] || iv == env.inner[2] || (g_innerRt && iv == g_innerRt));
}

// Slot 26's vt[18] for a texture (render thread; plain: callers hold SEH).
using Tex18Fn = void(__fastcall*)(void* tex);
inline void ReplayVt18(uint8_t* tex) { (*reinterpret_cast<Tex18Fn**>(tex))[18](tex); }

// ---------------------------------------------------------------------------
// Texture table (R18 3.3): DCS's getSRV inputs per (texture, aux, type)
// (both recorders: each has its own table and lock)
// ---------------------------------------------------------------------------
// getSRV 0x47c60 and slot 26 0x1fd70 [V, gb_batch.h PredictView]: compat
// false -> null view; [tex+0x678] set: type 0x20/0x21 use size 0, others are
// not replicated; aux != -1 -> [[tex+0x90] + aux*24 + 0x10]; [tex+0x190] set
// -> it; P = [tex+0x1a0] ready -> swap (not replicated: unusable now); S =
// [tex+0x198] not ready -> [tex+0x1b8] ?: [tex+0x80]; else the first view i
// with area >= thr[i] (area = int32(size.x * size.y)), views[0] when none.
constexpr int kTexViews = 14;
enum : uint8_t { kTeEmpty = 0, kTeLive = 1, kTeTomb = 2 };
enum : uint8_t { kTmFixed = 0, kTmAreas = 1 };
enum TexWhy : uint8_t { kTwOk = 0, kTwClass, kTw678, kTwMipSet, kTwSwap, kTwFault, kTwCount };
const char* const kTexWhyName[kTwCount] = {"usable", "texture class", "tex+0x678 path", "mip-set shape",
                                           "swap due", "fault"};

#ifndef GBREC_FAULT
#define GBREC_FAULT(k) false  // test/gb_rec_test.h plants faults here
#endif

struct TexEntry {
  std::atomic<uint8_t> slot{kTeEmpty};
  uint8_t usable = 0, mode = kTmFixed, t678 = 0, compatNull = 0, sReady = 0, nviews = 0, nthr = 0;
  uint8_t rt = 0;  // render-target inner class: slot 26's vt[18] may generate mips (replayed at exec)
  uint8_t why = kTwOk;
  std::atomic<uint8_t> dirty{0};
  std::atomic<uint32_t> lastUse{0};
  // Bumped by every rebuild, eviction and wipe: a job's lists are valid only
  // for the versions it recorded with (another slot's maintenance may rebuild
  // an entry between that job's recording and its pass).
  std::atomic<uint32_t> version{0};
  uint32_t id = 0;  // another number once another texture takes the entry (TexInsert)
  uint8_t* tex = nullptr;
  int64_t aux = -1;
  int32_t type = 0;
  // What the views were derived from (TexCheck compares them with the live texture).
  void* gVt = nullptr;
  void* gInnerVt = nullptr;
  void* g678 = nullptr;
  void* gAux = nullptr;
  void* g190 = nullptr;
  uint8_t* gS = nullptr;
  uint8_t* gP = nullptr;
  void* g1b8 = nullptr;
  void* g80 = nullptr;
  void* gVb = nullptr;
  void* gVe = nullptr;
  void* gTb = nullptr;
  void* gTe = nullptr;
  ID3D11ShaderResourceView* views[kTexViews] = {};  // one reference each (null allowed)
  int32_t thr[kTexViews] = {};
};

// The texture a job read is still the one in the entry (an upkeep runs after the pass: a wipe may have given the entry to
// another job's texture since, whose lifetime this job knows nothing about).
inline bool TexSame(const TexEntry& e, uint32_t id) { return e.id == id || GBREC_FAULT(3); }

struct TexTable {
  TexEntry* e = nullptr;  // kTexTable
  uint32_t size = 0;
  uint32_t live = 0, tomb = 0, cursor = 0;
  uint64_t built = 0, refreshed = 0, evicted = 0, wipes = 0;
};

inline size_t TexHash(const uint8_t* tex, int64_t aux, int32_t type) {
  return Mix(reinterpret_cast<uintptr_t>(tex) * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(aux) * 0xC2B2AE3D27D4EB4Full ^
             static_cast<uint64_t>(static_cast<uint32_t>(type)) * 0x165667B19E3779F9ull);
}

// Lock-free for readers that hold the table's lock shared.
const TexEntry* TexFind(const TexTable& t, const uint8_t* tex, int64_t aux, int32_t type) {
  if (!t.e) return nullptr;
  size_t i = TexHash(tex, aux, type) & (t.size - 1);
  for (uint32_t p = 0; p < t.size; ++p, i = (i + 1) & (t.size - 1)) {
    const TexEntry& e = t.e[i];
    const uint8_t s = e.slot.load(std::memory_order_acquire);
    if (s == kTeEmpty) return nullptr;
    if (s == kTeLive && e.tex == tex && e.aux == aux && e.type == type) return &e;
  }
  return nullptr;
}

void TexReleaseViews(TexEntry& e) {
  for (auto*& v : e.views) SafeRel(v);
  e.nviews = e.nthr = 0;
  e.version.fetch_add(1, std::memory_order_relaxed);
}

// The entry of (tex, aux, type), inserted when absent (exclusive holder only);
// nullptr when the table is full.
TexEntry* TexInsert(TexTable& t, uint8_t* tex, int64_t aux, int32_t type, bool* fresh) {
  if (!t.e) return nullptr;
  *fresh = false;
  size_t i = TexHash(tex, aux, type) & (t.size - 1);
  TexEntry* tomb = nullptr;
  for (uint32_t p = 0; p < t.size; ++p, i = (i + 1) & (t.size - 1)) {
    TexEntry& e = t.e[i];
    const uint8_t s = e.slot.load(std::memory_order_relaxed);
    if (s == kTeLive && e.tex == tex && e.aux == aux && e.type == type) return &e;
    if (s == kTeTomb && !tomb) tomb = &e;
    if (s == kTeEmpty) {
      if (t.live + t.tomb >= t.size * 3 / 4 && !tomb) return nullptr;
      TexEntry* d = tomb ? tomb : &e;
      if (tomb) --t.tomb;
      if (d->tex != tex || d->aux != aux || d->type != type) ++d->id;
      d->tex = tex;
      d->aux = aux;
      d->type = type;
      d->usable = 0;
      d->dirty.store(1, std::memory_order_relaxed);
      d->lastUse.store(0, std::memory_order_relaxed);
      d->slot.store(kTeLive, std::memory_order_release);
      ++t.live;
      *fresh = true;
      return d;
    }
  }
  return nullptr;
}

// DCS's getSRV inputs read into e (render thread; plain: callers hold SEH).
// Views get one reference each. kTwOk when the worker may pick from it.
uint8_t TexBuildRaw(const gbbatch::TexEnv& env, TexEntry& e, ClassCensus* census = nullptr) {
  TexReleaseViews(e);
  e.usable = 0;
  e.mode = kTmFixed;
  e.t678 = e.compatNull = e.sReady = e.rt = 0;
  e.g678 = e.gAux = e.g190 = e.g1b8 = e.g80 = e.gVb = e.gVe = e.gTb = e.gTe = nullptr;
  e.gS = e.gP = nullptr;
  uint8_t* tex = e.tex;
  e.gVt = *reinterpret_cast<void**>(tex);
  if (e.gVt != env.texVtbl) {  // another class: its +0x10 is not read
    if (census) CensusAdd(*census, e.gVt, nullptr);
    return e.why = kTwClass;
  }
  void* inner = *reinterpret_cast<void**>(tex + 0x10);
  e.gInnerVt = inner ? *static_cast<void**>(inner) : nullptr;
  if (!InnerOk(env, e.gInnerVt)) {
    if (census) CensusAdd(*census, e.gVt, e.gInnerVt);
    return e.why = kTwClass;
  }
  e.rt = e.gInnerVt == g_innerRt ? 1 : 0;
  e.g678 = *reinterpret_cast<void**>(tex + 0x678);
  const uint8_t* desc = env.getDesc(tex);
  if (!env.compat(e.type, *reinterpret_cast<const int32_t*>(desc + 0x20))) {
    e.compatNull = 1;
    e.usable = 1;
    return e.why = kTwOk;  // slot 26: SetResource(0)
  }
  if (e.g678) {
    if (e.type != 0x20 && e.type != 0x21) return e.why = kTw678;
    e.t678 = 1;
  }
  ID3D11ShaderResourceView* v0 = nullptr;
  if (e.aux != -1) {
    e.gAux = *reinterpret_cast<void**>(tex + 0x90);
    v0 = *reinterpret_cast<ID3D11ShaderResourceView* const*>(static_cast<uint8_t*>(e.gAux) + e.aux * 24 + 0x10);
  } else if ((e.g190 = *reinterpret_cast<void**>(tex + 0x190)) != nullptr) {
    v0 = static_cast<ID3D11ShaderResourceView*>(e.g190);
  } else {
    e.gS = *reinterpret_cast<uint8_t**>(tex + 0x198);
    e.gP = *reinterpret_cast<uint8_t**>(tex + 0x1a0);
    if (!e.gS || !e.gP) return e.why = kTwMipSet;
    if (gbbatch::SetReady(e.gP)) return e.why = kTwSwap;
    e.sReady = gbbatch::SetReady(e.gS) ? 1 : 0;
    if (!e.sReady) {
      e.g1b8 = *reinterpret_cast<void**>(tex + 0x1b8);
      e.g80 = *reinterpret_cast<void**>(tex + 0x80);
      v0 = static_cast<ID3D11ShaderResourceView*>(e.g1b8 ? e.g1b8 : e.g80);
    } else {
      e.gVb = *reinterpret_cast<void**>(e.gS + 8);
      e.gVe = *reinterpret_cast<void**>(e.gS + 0x10);
      e.gTb = *reinterpret_cast<void**>(e.gS + 0x28);
      e.gTe = *reinterpret_cast<void**>(e.gS + 0x30);
      const intptr_t nv = (static_cast<uint8_t*>(e.gVe) - static_cast<uint8_t*>(e.gVb)) / 8;
      const intptr_t nt = (static_cast<uint8_t*>(e.gTe) - static_cast<uint8_t*>(e.gTb)) / 4;
      if (nv == 0) {
        v0 = nullptr;  // empty view vector: getSRV returns null
      } else {
        if (nv < 0 || nt < 0 || nt > 256 || nv > kTexViews || nt > kTexViews) return e.why = kTwMipSet;
        e.mode = kTmAreas;
        e.nviews = static_cast<uint8_t>(nv);
        e.nthr = static_cast<uint8_t>(nt);
        // A view enters e.views only after its AddRef: a fault in the copies
        // or an AddRef used to leave unreferenced (or garbage) pointers in
        // e.views, which TexReleaseViews then Released, dropping DCS's own
        // reference (use after free in DCS) or faulting on the render thread.
        ID3D11ShaderResourceView* src[kTexViews];
        memcpy(src, e.gVb, static_cast<size_t>(nv) * 8);
        memcpy(e.thr, e.gTb, static_cast<size_t>(nt) * 4);
        for (int k = 0; k < e.nviews; ++k) {
          if (src[k]) src[k]->AddRef();
          e.views[k] = src[k];
        }
        e.usable = 1;
        return e.why = kTwOk;
      }
    }
  }
  e.nviews = 1;
  if (v0) v0->AddRef();  // before it enters e.views (see the multi-view case)
  e.views[0] = v0;
  e.usable = 1;
  return e.why = kTwOk;
}

uint8_t TexBuildGuarded(const gbbatch::TexEnv& env, TexEntry& e, ClassCensus* census = nullptr) {
  __try {
    return TexBuildRaw(env, e, census);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    // Only views already referenced are in e.views: released with the entry.
    e.usable = 0;
    return e.why = kTwFault;
  }
}

// The live texture still gives the entry's views (render thread, at the
// exec entry, after the streaming replay). Plain (callers hold SEH).
bool TexCheckRaw(const gbbatch::TexEnv& env, const TexEntry& e) {
  if (!e.usable) return false;
  const uint8_t* tex = e.tex;
  if (*reinterpret_cast<void* const*>(tex) != e.gVt) return false;
  const void* inner = *reinterpret_cast<void* const*>(tex + 0x10);
  if (!inner || *static_cast<void* const*>(inner) != e.gInnerVt) return false;
  (void)env;
  if (*reinterpret_cast<void* const*>(tex + 0x678) != e.g678) return false;
  if (e.compatNull) return true;
  if (e.aux != -1) {
    void* a = *reinterpret_cast<void* const*>(tex + 0x90);
    return a == e.gAux &&
           *reinterpret_cast<void* const*>(static_cast<uint8_t*>(a) + e.aux * 24 + 0x10) == e.views[0];
  }
  void* v190 = *reinterpret_cast<void* const*>(tex + 0x190);
  if (v190 != e.g190) return false;
  if (e.g190) return true;
  const uint8_t* s = *reinterpret_cast<uint8_t* const*>(tex + 0x198);
  const uint8_t* p = *reinterpret_cast<uint8_t* const*>(tex + 0x1a0);
  if (s != e.gS || p != e.gP || gbbatch::SetReady(p)) return false;
  const uint8_t ready = gbbatch::SetReady(s) ? 1 : 0;
  if (ready != e.sReady) return false;
  if (!ready) {
    void* a = *reinterpret_cast<void* const*>(tex + 0x1b8);
    void* b = *reinterpret_cast<void* const*>(tex + 0x80);
    return a == e.g1b8 && b == e.g80;
  }
  if (*reinterpret_cast<void* const*>(s + 8) != e.gVb || *reinterpret_cast<void* const*>(s + 0x10) != e.gVe ||
      *reinterpret_cast<void* const*>(s + 0x28) != e.gTb || *reinterpret_cast<void* const*>(s + 0x30) != e.gTe)
    return false;
  if (e.mode != kTmAreas) return e.gVb == e.gVe;
  return memcmp(e.gVb, e.views, static_cast<size_t>(e.nviews) * 8) == 0 &&
         memcmp(e.gTb, e.thr, static_cast<size_t>(e.nthr) * 4) == 0;
}
bool TexFitsGuarded(const gbbatch::TexEnv& env, const TexEntry& e) {
  __try {
    return TexCheckRaw(env, e);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Small render-thread round, kSrTexPrefetch (config.inc): the texture checks walk scattered memory (our entries, then
// DCS's texture objects: the profile's TexCheckRaw is load latency). A loop over entries prefetches, kTexPfEnt entries
// ahead, the entry's three lines (slot / version / tex / the g* fields / views[0]) and, kTexPfTex entries ahead, the
// texture's lines TexCheckRaw reads (+0 vtable and inner, +0x80/+0x90, +0x180..+0x1bf, +0x678). Prefetches only: DCS's
// memory is never loaded by them (a texture freed since cannot fault here), and the entry's tex pointer is our own
// memory. Nothing a check returns or writes changes.
constexpr uint32_t kTexPfEnt = 16, kTexPfTex = 8;
inline void TexPfEntry(const void* e) {
  const char* p = static_cast<const char*>(e);
  _mm_prefetch(p, _MM_HINT_T0);
  _mm_prefetch(p + 64, _MM_HINT_T0);
  _mm_prefetch(p + 128, _MM_HINT_T0);
}
inline void TexPfTex(const TexEntry* e) {
  const char* t = reinterpret_cast<const char*>(e->tex);
  if (!t) return;
  _mm_prefetch(t, _MM_HINT_T0);
  _mm_prefetch(t + 0x80, _MM_HINT_T0);
  _mm_prefetch(t + 0x180, _MM_HINT_T0);
  _mm_prefetch(t + 0x678, _MM_HINT_T0);
}
// Before checking ents[k] of [k, end): the two prefetch stages for the entries ahead.
inline void TexPfAhead(const TexEntry* const* ents, uint32_t k, uint32_t end) {
  if (k + kTexPfEnt < end) TexPfEntry(ents[k + kTexPfEnt]);
  if (k + kTexPfTex < end) TexPfTex(ents[k + kTexPfTex]);
}
// The first kTexPfTex entries' textures (their entries are loaded right away).
inline void TexPfStart(const TexEntry* const* ents, uint32_t first, uint32_t end) {
  for (uint32_t k = first; k < end && k < first + kTexPfEnt; ++k) TexPfEntry(ents[k]);
  for (uint32_t k = first; k < end && k < first + kTexPfTex; ++k) TexPfTex(ents[k]);
}

// getSRV's choice for this size from the entry (pure). False: the view index
// is outside the view vector (DCS would read past it).
inline bool TexPick(const TexEntry& e, uint64_t size, ID3D11ShaderResourceView** v) {
  if (e.compatNull) {
    *v = nullptr;
    return true;
  }
  if (e.mode == kTmFixed) {
    *v = e.views[0];
    return true;
  }
  const uint64_t sz = e.t678 ? 0 : size;
  const int32_t area = static_cast<int32_t>(static_cast<uint32_t>(sz) * static_cast<uint32_t>(sz >> 32));
  for (int i = 0; i < e.nthr; ++i)
    if (area >= e.thr[i]) {
      if (i >= e.nviews) return false;
      *v = e.views[i];
      return true;
    }
  *v = e.views[0];
  return true;
}

// A swap would be due now (worker, read only; the exec check decides).
inline bool TexSwapDueNow(const TexEntry& e) {
  return e.gP && !e.compatNull && e.aux == -1 && !e.g190 && gbbatch::SetReady(e.gP);
}

bool TexSwapDueGuarded(const TexEntry& e) {
  __try {
    return TexSwapDueNow(e);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return true;
  }
}

void TexWipe(TexTable& t) {
  if (!t.e) return;
  for (uint32_t i = 0; i < t.size; ++i) {
    TexEntry& e = t.e[i];
    if (e.slot.load(std::memory_order_relaxed) == kTeLive) TexReleaseViews(e);
    e.slot.store(kTeEmpty, std::memory_order_relaxed);
  }
  t.live = t.tomb = t.cursor = 0;
  ++t.wipes;
}

// Evicts entries unused since gen - age, `count` slots per call (exclusive holder).
void TexEvict(TexTable& t, uint32_t gen, uint32_t age, uint32_t count) {
  if (!t.e || !t.live) return;
  for (uint32_t k = 0; k < count; ++k) {
    TexEntry& e = t.e[t.cursor];
    t.cursor = (t.cursor + 1) & (t.size - 1);
    if (e.slot.load(std::memory_order_relaxed) != kTeLive) continue;
    const uint32_t used = e.lastUse.load(std::memory_order_relaxed);
    if (Young(gen, used, age)) continue;  // a job armed later may carry a higher number than this upkeep's
    TexReleaseViews(e);
    e.slot.store(kTeTomb, std::memory_order_relaxed);
    --t.live;
    ++t.tomb;
    ++t.evicted;
  }
}

bool AllocTex(TexTable& t, uint32_t size) {
  if (t.e) return true;
  t.e = new (std::nothrow) TexEntry[size];
  t.size = t.e ? size : 0;
  return t.e != nullptr;
}

void FreeTex(TexTable& t) {
  TexWipe(t);
  delete[] t.e;
  t = TexTable();
}

// R77: the texture table's references on DCS's views were released only by our jobs' upkeep (eviction after a job,
// the 3/4 wipe), so with the recorder idle (off, paused, F10 map, the menu, a mission or map load) they pinned the
// previous scene's textures in VRAM until recording had run ~600-1500 entries on the next one. Wiped (render thread,
// exclusive lock, so no job reads it) at the first entry after a mission event and after the recorder goes inactive.
struct TexIdle {
  std::atomic<uint32_t> eventGen{0};  // bumped by NoteMissionEvent (any thread)
  uint32_t seen = 0;
  bool pending = false, wasActive = false;
  uint64_t wipes = 0;
};
// Render thread, at its entry; true when the table was wiped now or held nothing (a busy lock retries at the next entry).
inline bool TexIdleStep(TexTable& t, SRWLOCK& lock, TexIdle& s, bool active) {
  if (const uint32_t g = s.eventGen.load(std::memory_order_acquire); g != s.seen) s.seen = g, s.pending = true;
  if (s.wasActive && !active) s.pending = true;
  s.wasActive = active;
  if (!s.pending) return false;
  if (!t.e || !t.live) {
    s.pending = false;
    return true;
  }
  if (!TryAcquireSRWLockExclusive(&lock)) return false;
  TexWipe(t);
  ReleaseSRWLockExclusive(&lock);
  s.pending = false;
  ++s.wipes;
  return true;
}
