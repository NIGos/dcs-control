// Stable pass identity for the measurement reports (audit 2026-12-14: Fable PART1-TOOLS T1, Codex CODEX-REPORT 1.6 A).
//
// The GPU and CPU pass reports (gpu_pass_timing.h, gap_attrib.h, pass_timing.h, measure_kit.h) used to store the pass
// object's pointer per event and read its RTTI name when the report was built, seconds later. DCS frees and recycles
// pass objects (mission change, transient render graphs), so a pointer read then names nothing (a blank row: up to
// 17.85 ms of GPU in the 2026-12-12 cockpit map) or another pass. Here the identity is captured while the pass
// executes, when its object is valid, and the reports name the captured identity only. They never read a pass object.
//
// IdOf(pass), on the thread that runs the pass: reads the vtable and the words at +8..+0x2f (the inline pass name's
// length at +8 and up to 32 characters at +0x10, as diag_kit.h InlineNameRaw) under SEH, then looks them up in a
// per-thread cache keyed by the object's address and checked against those words (diag_kit.h BucketOf's rule: an
// address reused by another kind misses and is identified again). On a miss the (vtable, inline name) pair is interned
// under a lock: its RTTI type name is read from the vtable's complete object locator (module image, never unloaded)
// and kept as a string, so no report path decodes anything later. The returned id is a small integer, stable for the
// session.
//
// Kinds whose short name unrelated passes share (PassData, SimplePassData: gpu_pass_timing.h lists them per call) get
// one identity per object, with a snapshot of the object's first 0x200 bytes and of the first word each pointer in it
// points to (read only when VirtualQuery says that memory is readable). The per-call list describes the snapshot
// (module+RVA of the code pointers and vtables found), not the object. At most kMaxDescribed objects are snapshotted;
// later ones share their kind's identity (counted).
//
// Cost: on a hit, 6 guarded loads and a short probe in a thread-local table; only while a measurement runs (every
// caller is a measurement path). On a miss (first sight of an object, or an address now holding another identity),
// a lock, a map lookup and, the first time a kind is seen, its RTTI string.
//
// Included from main/views.inc right after pass_timing.h (it uses ptiming::RttiRawVt / ShortName).
#pragma once

namespace pident {

constexpr uint32_t kUnreadable = 0;  // the pass object could not be read when it ran
constexpr uint32_t kTableFull = 1;   // the identity table was full
constexpr uint32_t kFirstId = 2;
constexpr uint32_t kMaxIds = 16384;
constexpr uint32_t kMaxDescribed = 512;
constexpr int kSnapWords = 64;  // 0x200 bytes, as gpu_pass_timing.h's per-call description always read

// What IdOf reads from a pass object.
struct Raw {
  void* vt = nullptr;
  uint64_t w[5] = {};  // +8: inline name length; +0x10..+0x2f: up to 32 inline name characters
  bool words = false;
};

// 0: nothing readable; 1: the vtable only; 2: the vtable and the words.
inline int ReadRaw(const void* pass, Raw* r) {
  __try {
    r->vt = *static_cast<void* const*>(pass);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
  __try {
    const uint64_t* q = reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(pass) + 8);
    for (int i = 0; i < 5; ++i) r->w[i] = q[i];
    r->words = true;
    return 2;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    for (uint64_t& x : r->w) x = 0;
    r->words = false;
    return 1;
  }
}

// The inline pass name in the words read (pure): length 1..32, printable ASCII; else empty. out: 33 chars.
inline int InlineOf(const Raw& r, char* out) {
  out[0] = 0;
  if (!r.words) return 0;
  const uint64_t n = r.w[0];
  if (n == 0 || n > 32) return 0;
  const char* b = reinterpret_cast<const char*>(&r.w[1]);
  for (uint64_t i = 0; i < n; ++i)
    if (b[i] < 0x20 || b[i] > 0x7e) return 0;
  memcpy(out, b, static_cast<size_t>(n));
  out[n] = 0;
  return static_cast<int>(n);
}

// "Module.dll+0x1234" for an address inside a loaded image (false: none). Looks the address up; reads nothing there.
inline bool ModRva(const void* p, char* out, size_t cap) {
  HMODULE m = nullptr;
  if (reinterpret_cast<uintptr_t>(p) < 0x10000 ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(p), &m) ||
      !m)
    return false;
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(m, path, MAX_PATH);
  const wchar_t* base = wcsrchr(path, L'\\');
  base = base ? base + 1 : path;
  snprintf(out, cap, "%ls+0x%llx", base,
           static_cast<unsigned long long>(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(m)));
  return true;
}

// Committed, readable, not a guard page (a guard page must never be touched: it is a thread's stack growth).
inline bool Readable(const void* p) {
  MEMORY_BASIC_INFORMATION mbi{};
  return reinterpret_cast<uintptr_t>(p) >= 0x10000 && VirtualQuery(p, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
         !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

struct Snap {
  uint64_t w[kSnapWords] = {};
  uint64_t inner[kSnapWords] = {};  // the first word w[i] points to, when that was readable (else 0)
  int n = 0;                        // words read
};

struct Rec {
  void* vt = nullptr;
  char inl[33] = {};
  const void* obj = nullptr;  // per-object identities only: the address it had (compared only, never read)
  std::string name;           // short name (ptiming::ShortName of the RTTI), or a label when there is no RTTI
  std::string rtti;           // full RTTI type name
  bool shared = false;        // a kind whose short name unrelated passes share: identities per object
  std::unique_ptr<Snap> snap;
};

struct Key {
  void* vt;
  const void* obj;
  char inl[33];
  bool operator==(const Key& o) const { return vt == o.vt && obj == o.obj && strcmp(inl, o.inl) == 0; }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) {
      for (int i = 0; i < 8; ++i) {
        h ^= (v >> (8 * i)) & 0xff;
        h *= 1099511628211ull;
      }
    };
    mix(reinterpret_cast<uintptr_t>(k.vt));
    mix(reinterpret_cast<uintptr_t>(k.obj));
    for (const char* c = k.inl; *c; ++c) {
      h ^= static_cast<uint8_t>(*c);
      h *= 1099511628211ull;
    }
    return static_cast<size_t>(h);
  }
};

SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<Rec>* g_recs = nullptr;  // id - kFirstId; reserved for kMaxIds once, so never reallocated
std::unordered_map<Key, uint32_t, KeyHash>* g_map = nullptr;
uint32_t g_described = 0;  // under g_lock
// Counters (relaxed): misses, objects found holding another identity than the one cached for their address (a freed
// pass object's memory reused by another pass), unreadable objects, identities refused (table full), objects of a
// shared kind not described (over kMaxDescribed).
std::atomic<uint64_t> g_misses{0}, g_rebinds{0}, g_unreadable{0}, g_full{0}, g_overCap{0};

bool IsSharedKind(const std::string& shortName) {
  return shortName == "PassData" || shortName == "SimplePassData";
}

inline bool ReadWord(const void* p, uint64_t* v) {
  __try {
    *v = *static_cast<const uint64_t*>(p);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The object's first words and what its pointers point to (first sight of a shared-kind object, its own thread).
void CaptureSnap(const void* pass, Snap* s) {
  s->n = 0;
  const uint64_t* q = static_cast<const uint64_t*>(pass);
  for (int i = 0; i < kSnapWords && ReadWord(q + i, &s->w[i]); ++i) s->n = i + 1;
  for (int i = 0; i < s->n; ++i) {
    s->inner[i] = 0;
    const uint64_t v = s->w[i];
    // Canonical user-mode, 8-aligned: anything else is data, not a pointer (keeps the VirtualQuery calls few).
    if (v < 0x10000 || v > 0x7FFFFFFFFFFFull || (v & 7)) continue;
    const void* p = reinterpret_cast<const void*>(static_cast<uintptr_t>(v));
    if (Readable(p)) ReadWord(p, &s->inner[i]);
  }
}

// Under g_lock (exclusive).
uint32_t AddLocked(const Key& k, Rec&& r) {
  if (!g_recs) {
    g_recs = new std::vector<Rec>();
    g_recs->reserve(kMaxIds);
    g_map = new std::unordered_map<Key, uint32_t, KeyHash>();
  }
  if (g_recs->size() >= kMaxIds - kFirstId) {
    g_full.fetch_add(1, std::memory_order_relaxed);
    return kTableFull;
  }
  const uint32_t id = kFirstId + static_cast<uint32_t>(g_recs->size());
  g_recs->push_back(std::move(r));
  g_map->emplace(k, id);
  return id;
}

// The identity of (vtable, inline name), and of the object itself for a shared kind.
uint32_t Intern(const void* pass, const Raw& raw) {
  g_misses.fetch_add(1, std::memory_order_relaxed);
  Key k{raw.vt, nullptr, {}};
  InlineOf(raw, k.inl);
  AcquireSRWLockExclusive(&g_lock);
  uint32_t base = kTableFull;
  bool shared = false, found = false;
  if (g_map) {
    auto it = g_map->find(k);
    if (it != g_map->end()) {
      found = true;
      base = it->second;
      shared = (*g_recs)[base - kFirstId].shared;
    }
  }
  {
    if (!found) {
      Rec r;
      r.vt = raw.vt;
      memcpy(r.inl, k.inl, sizeof(r.inl));
      char buf[512] = {};
      ptiming::RttiRawVt(static_cast<void* const*>(raw.vt), buf, sizeof(buf));
      r.rtti = buf;
      r.name = ptiming::ShortName(r.rtti);
      if (r.name.empty()) r.name = "(no RTTI)";
      r.shared = shared = IsSharedKind(r.name);
      base = AddLocked(k, std::move(r));
      if (base == kTableFull) shared = false;
    }
  }
  uint32_t id = base;
  if (shared) {
    Key ko = k;
    ko.obj = pass;
    auto it = g_map->find(ko);
    if (it != g_map->end()) {
      id = it->second;
    } else if (g_described < kMaxDescribed) {
      const Rec& b = (*g_recs)[base - kFirstId];
      Rec r;
      r.vt = b.vt;
      memcpy(r.inl, b.inl, sizeof(r.inl));
      r.obj = pass;
      r.name = b.name;
      r.rtti = b.rtti;
      r.shared = true;
      r.snap = std::make_unique<Snap>();
      CaptureSnap(pass, r.snap.get());
      const uint32_t o = AddLocked(ko, std::move(r));
      if (o != kTableFull) {
        id = o;
        ++g_described;
      }
    } else {
      g_overCap.fetch_add(1, std::memory_order_relaxed);
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  return id;
}

struct CacheEntry {
  const void* pass;
  void* vt;
  uint64_t w[5];
  uint32_t id;
};
constexpr uint32_t kCacheSlots = 2048;
struct Cache {
  CacheEntry e[kCacheSlots];
};
thread_local Cache* t_cache = nullptr;  // allocated on a thread's first measured pass (kept: few threads run passes)

uint32_t IdOf(const void* pass) {
  Raw r;
  if (!ReadRaw(pass, &r)) {
    g_unreadable.fetch_add(1, std::memory_order_relaxed);
    return kUnreadable;
  }
  Cache* c = t_cache;
  if (!c) {
    c = new (std::nothrow) Cache();
    t_cache = c;
    if (!c) return Intern(pass, r);
  }
  const uint32_t h = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(pass) >> 4) * 2654435761u) & (kCacheSlots - 1);
  CacheEntry* slot = nullptr;
  for (uint32_t i = 0; i < 8; ++i) {
    CacheEntry& e = c->e[(h + i) & (kCacheSlots - 1)];
    if (e.pass == pass) {
      if (e.vt == r.vt && memcmp(e.w, r.w, sizeof(e.w)) == 0) return e.id;
      const uint32_t id = Intern(pass, r);
      if (id != e.id) g_rebinds.fetch_add(1, std::memory_order_relaxed);
      e.vt = r.vt;
      memcpy(e.w, r.w, sizeof(e.w));
      e.id = id;
      return id;
    }
    if (!e.pass && !slot) slot = &e;
  }
  if (!slot) slot = &c->e[h];  // probe run full: the home slot is replaced
  const uint32_t id = Intern(pass, r);
  slot->pass = pass;
  slot->vt = r.vt;
  memcpy(slot->w, r.w, sizeof(slot->w));
  slot->id = id;
  return id;
}

// The report name of an identity: the short RTTI name captured at first sight (as ptiming::RttiName gave for a live
// object), or a label.
std::string NameOf(uint32_t id) {
  if (id == kUnreadable) return "(pass object not readable)";
  if (id == kTableFull) return "(pass identity table full)";
  std::string s = "(unknown pass identity)";
  AcquireSRWLockShared(&g_lock);
  if (g_recs && id - kFirstId < g_recs->size()) s = (*g_recs)[id - kFirstId].name;
  ReleaseSRWLockShared(&g_lock);
  return s;
}

std::string InlineNameOf(uint32_t id) {
  std::string s;
  AcquireSRWLockShared(&g_lock);
  if (id >= kFirstId && g_recs && id - kFirstId < g_recs->size()) s = (*g_recs)[id - kFirstId].inl;
  ReleaseSRWLockShared(&g_lock);
  return s;
}

// gpu_pass_timing.h's per-call identification, from the identity's snapshot: full RTTI name, inline name, then up to
// 6 module pointers among the object's first 0x200 bytes as +offset=module+RVA, and the vtables of the objects it
// pointed to as +offset->module+RVA (std::function targets, callbacks). Reads no pass object.
std::string Describe(uint32_t id) {
  if (id < kFirstId) return NameOf(id);
  std::string rtti, inl;
  Snap snap;
  bool has = false, known = false, shared = false;
  AcquireSRWLockShared(&g_lock);
  if (g_recs && id - kFirstId < g_recs->size()) {
    const Rec& r = (*g_recs)[id - kFirstId];
    known = true;
    shared = r.shared;
    rtti = r.rtti.empty() ? r.name : r.rtti;
    inl = r.inl;
    if (r.snap) {
      snap = *r.snap;
      has = true;
    }
  }
  ReleaseSRWLockShared(&g_lock);
  if (!known) return NameOf(id);
  std::string out = rtti;
  char m[200], buf[260];
  if (!inl.empty()) out += " name \"" + inl + "\"";
  if (!has) return shared ? out + " (not described: per-object identities over the limit)" : out;
  int hits = 0;
  for (int i = 0; i < snap.n && hits < 6; ++i) {
    if (ModRva(reinterpret_cast<const void*>(static_cast<uintptr_t>(snap.w[i])), m, sizeof(m))) {
      snprintf(buf, sizeof(buf), " +0x%x=%s", i * 8, m);
      out += buf;
      ++hits;
    } else if (snap.inner[i] &&
               ModRva(reinterpret_cast<const void*>(static_cast<uintptr_t>(snap.inner[i])), m, sizeof(m))) {
      snprintf(buf, sizeof(buf), " +0x%x->%s", i * 8, m);
      out += buf;
      ++hits;
    }
  }
  return out;
}

struct Counters {
  uint64_t ids = 0, described = 0, misses = 0, rebinds = 0, unreadable = 0, full = 0, overCap = 0;
};
Counters Now() {
  Counters c;
  AcquireSRWLockShared(&g_lock);
  c.ids = g_recs ? g_recs->size() : 0;
  c.described = g_described;
  ReleaseSRWLockShared(&g_lock);
  c.misses = g_misses.load();
  c.rebinds = g_rebinds.load();
  c.unreadable = g_unreadable.load();
  c.full = g_full.load();
  c.overCap = g_overCap.load();
  return c;
}

// One line for a report: identities in the table, and what happened since `from` (the phase's start).
void LogSince(const Counters& from, const char* who) {
  const Counters n = Now();
  Log("  %s: pass identities captured at execute time: %llu kinds and objects known (%llu objects described for the "
      "call lists), this phase %llu pass objects found holding another identity than before (memory reused), %llu "
      "unreadable, %llu over the table, %llu not described (over %u)",
      who, static_cast<unsigned long long>(n.ids), static_cast<unsigned long long>(n.described),
      static_cast<unsigned long long>(n.rebinds - from.rebinds),
      static_cast<unsigned long long>(n.unreadable - from.unreadable),
      static_cast<unsigned long long>(n.full - from.full), static_cast<unsigned long long>(n.overCap - from.overCap),
      kMaxDescribed);
}

}  // namespace pident

namespace ptiming {
std::string IdentityName(uint32_t id) { return pident::NameOf(id); }
}  // namespace ptiming
