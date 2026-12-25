// The disk cache of compiled keys ([Model] ShaderCacheDir)
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Disk cache of compiled keys: [Model] ShaderCacheDir (DCS Control's state
// folder, which Back to stock DCS keeps), else <module dir>\cache\ (Saved
// Games\DCS\Scripts\DcsQvCull\cache; shader_cache_dir.h), one file per (kind,
// key, defines, techniques, live pass counts). A hit fills the KeyResult without D3DCompile; the VS objects are
// still created on DCS's device as after a compile. Read and written by the
// compile workers only (never the render thread); a missing or read-only
// folder just means no cache.
//
// File: 32-byte header
//   char magic[8] "QVSICACH", u32 format (kCacheFormat), u32 edit version
//   (kCacheEditVersion), u64 payload size, u64 FNV-1a 64 of the payload;
// payload (u32 lengths/counts, little endian):
//   identity: kind, key, path, defines (name, value, keyValue), both
//     technique names + live pass counts (byte-compared with the snapshot);
//   environment: target, flags, both instancing define names, d3dcompiler_47
//     size + FNV hash (byte-compared);
//   sources: every file read (rel path, size, hash), every include probe
//     that found no file (re-checked on load);
//   result: everything KeyResult needs but the VS objects and the timings:
//     why, ok, (b) VS bytecode + check results per distinct VS, techniques
//     (pass -> VS index, G-buffer gates and per-pass read sets), shadow
//     texture read sets, the effect's variable names.
// Invalidation: any header, identity, environment or source mismatch, a bad
// checksum or a malformed payload rejects the file; the key is compiled and
// the file rewritten (temp file + MoveFileEx, atomic).
// ---------------------------------------------------------------------------

constexpr char kCacheMagic[8] = {'Q', 'V', 'S', 'I', 'C', 'A', 'C', 'H'};
constexpr uint32_t kCacheFormat = 1;  // file layout
// Bump whenever anything that shapes a KeyResult changes: the in-memory source
// edits, the static checks (CompareVariants, CompareDisasm), the gate, the
// texture-read analysis, or the result fields.
// 2: per-pass G-buffer read sets (PassGate::reads*) and the G-buffer keys'
//    variable names (R14 lead 3 counter).
constexpr uint32_t kCacheEditVersion = 2;
constexpr size_t kCacheHeader = 32;

std::mutex g_cacheMutex;  // everything below
std::wstring g_cacheDir;  // trailing backslash; empty = no cache
bool g_cacheConfigured = false;
uint32_t g_cacheEditVersion = kCacheEditVersion;
uint64_t g_cacheCompilerSize = 0, g_cacheCompilerHash = 0;
bool g_cacheWritable = false;
uint32_t g_cacheHits = 0, g_cacheCompiled = 0, g_cacheRejected = 0, g_cacheWriteFails = 0;
uint32_t g_cacheLoggedAt = 0;  // hits + compiled at the last summary
std::map<std::string, std::pair<uint32_t, std::string>> g_cacheRejectWhy;  // reason -> count, first detail
struct SrcMemo {
  uint64_t size, hash;
  FILETIME written;
};
std::unordered_map<std::wstring, SrcMemo> g_cacheSrcMemo;  // full path -> content hash (this start)

// Set by the payload before Install (main/worker.inc), from the deployed ini.
qvcachedir::Choice g_cacheChoice;  // [Model] ShaderCacheDir, resolved
std::wstring g_cacheChoiceRaw;     // as written, for the log
int g_workersWanted = 0;           // [Model] ShaderCompileWorkers (0 = by CPU)

// dir: the cache folder (trailing backslash), empty for none. Hashes the
// compiler DLL and creates the folder. nullptr when usable, else why not.
const char* CacheInit(const std::wstring& dir, const Compiler& c, uint32_t editVersion = kCacheEditVersion) {
  std::lock_guard<std::mutex> lock(g_cacheMutex);
  g_cacheConfigured = true;
  g_cacheDir.clear();
  g_cacheWritable = false;
  g_cacheEditVersion = editVersion;
  g_cacheHits = g_cacheCompiled = g_cacheRejected = g_cacheWriteFails = g_cacheLoggedAt = 0;
  g_cacheRejectWhy.clear();
  g_cacheSrcMemo.clear();
  if (dir.empty()) return "no module folder";
  wchar_t p[MAX_PATH];
  const DWORD n = c.dll ? GetModuleFileNameW(c.dll, p, MAX_PATH) : 0;
  std::string bytes;
  if (!n || n >= MAX_PATH || !ReadWholeFile(p, bytes)) return "d3dcompiler_47.dll not readable";
  g_cacheCompilerSize = bytes.size();
  g_cacheCompilerHash = Fnv64(bytes.data(), bytes.size());
  CreateDirectoryW(dir.c_str(), nullptr);
  const DWORD a = GetFileAttributesW(dir.c_str());
  if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return "folder missing and not creatable";
  g_cacheDir = dir;
  g_cacheWritable = true;
  return nullptr;
}

class CacheWriter {
 public:
  std::string b;
  void U8(uint8_t v) { b.push_back(static_cast<char>(v)); }
  void U32(uint32_t v) { b.append(reinterpret_cast<const char*>(&v), 4); }
  void U64(uint64_t v) { b.append(reinterpret_cast<const char*>(&v), 8); }
  void Str(const std::string& s) {
    U32(static_cast<uint32_t>(s.size()));
    b.append(s);
  }
  void Strs(const std::vector<std::string>& v) {
    U32(static_cast<uint32_t>(v.size()));
    for (const std::string& s : v) Str(s);
  }
  void Bytes(const std::vector<uint8_t>& v) {
    U32(static_cast<uint32_t>(v.size()));
    b.append(reinterpret_cast<const char*>(v.data()), v.size());
  }
};

class CacheReader {
 public:
  CacheReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  bool ok = true;
  size_t pos = 0;
  bool Take(void* out, size_t k) {
    if (!ok || n_ - pos < k) return ok = false;
    memcpy(out, p_ + pos, k);
    pos += k;
    return true;
  }
  uint8_t U8() {
    uint8_t v = 0;
    Take(&v, 1);
    return v;
  }
  uint32_t U32() {
    uint32_t v = 0;
    Take(&v, 4);
    return v;
  }
  uint64_t U64() {
    uint64_t v = 0;
    Take(&v, 8);
    return v;
  }
  uint32_t Count(uint32_t max) {
    const uint32_t v = U32();
    if (v > max) ok = false;
    return ok ? v : 0;
  }
  std::string Str() {
    const uint32_t k = U32();
    if (!ok || n_ - pos < k) {
      ok = false;
      return std::string();
    }
    std::string s(reinterpret_cast<const char*>(p_ + pos), k);
    pos += k;
    return s;
  }
  std::vector<std::string> Strs() {
    std::vector<std::string> v(Count(1u << 16));
    for (std::string& s : v) s = Str();
    return v;
  }
  std::vector<uint8_t> Bytes() {
    const uint32_t k = U32();
    if (!ok || n_ - pos < k) {
      ok = false;
      return {};
    }
    std::vector<uint8_t> v(p_ + pos, p_ + pos + k);
    pos += k;
    return v;
  }
  bool AtEnd() const { return ok && pos == n_; }

 private:
  const uint8_t* p_;
  size_t n_;
};

inline int KindOf(const Snapshot& s) { return s.kind == kKindGb ? kKindGb : kKindShadow; }

inline void WriteIdentity(CacheWriter& w, const Snapshot& s) {
  w.U32(static_cast<uint32_t>(KindOf(s)));
  w.Str(s.key);
  w.Str(s.path);
  const uint32_t n = std::min<uint32_t>(s.defineCount, kMaxDefines);
  w.U32(n);
  for (uint32_t i = 0; i < n; ++i) {
    w.Str(s.defines[i].name);
    w.Str(s.defines[i].value);
    w.U8(s.defines[i].keyValue ? 1 : 0);
  }
  for (int t = 0; t < 2; ++t) {
    w.Str(s.passes[t] ? s.techName[t] : "");
    w.U32(s.passes[t]);
  }
}

// Caller holds g_cacheMutex (compiler identity).
inline void WriteEnvLocked(CacheWriter& w) {
  w.Str(kFxTarget);
  w.U32(kFxFlags);
  w.Str(kInstDefine);
  w.Str(kModelInstDefine);
  w.U64(g_cacheCompilerSize);
  w.U64(g_cacheCompilerHash);
}

inline void WriteResult(CacheWriter& w, const KeyResult& r) {
  w.Str(r.key);
  w.Str(r.path);
  w.Str(r.why);
  w.U32(static_cast<uint32_t>(r.kind));
  w.U8(r.ok ? 1 : 0);
  w.U64(r.defines);
  w.U32(static_cast<uint32_t>(r.vs.size()));
  for (const PassVs& p : r.vs) {
    w.Bytes(p.bytecode);
    const VariantDiff& d = p.diff;
    for (uint32_t v : {d.instrA, d.instrB, d.tempsA, d.tempsB, d.cbOffset, d.cbSize, d.iidRegister}) w.U32(v);
    w.Str(d.cbName);
    w.U32(p.disasm.instrA);
    w.U32(p.disasm.instrB);
    w.U32(p.disasm.outputs);
    w.Str(p.disasm.extra);
  }
  w.U32(static_cast<uint32_t>(r.techs.size()));
  for (const TechVs& t : r.techs) {
    w.Str(t.name);
    w.U32(static_cast<uint32_t>(t.passVs.size()));
    for (int i : t.passVs) w.U32(static_cast<uint32_t>(i));
    w.U32(static_cast<uint32_t>(t.gates.size()));
    for (const PassGate& g : t.gates) {
      w.U8(g.ok ? 1 : 0);
      w.U8(g.prevUnused ? 1 : 0);
      w.U8(g.psoVsOnly ? 1 : 0);
      w.U64(g.used[0]);
      w.U64(g.used[1]);
      w.U32(g.stages);
      w.U32(g.psTargets);
      for (int st = 0; st < kStages; ++st) w.Strs(g.names[st]);
      w.Str(g.why);
      w.U8(g.readsOk ? 1 : 0);
      w.Strs(g.reads);
      w.Str(g.readsWhy);
    }
  }
  w.U32(static_cast<uint32_t>(r.reads.size()));
  for (const TechReads& t : r.reads) {
    w.Str(t.name);
    w.Str(t.why);
    w.U8(t.ok ? 1 : 0);
    w.U32(t.passes);
    w.U32(t.shaders);
    w.Strs(t.bound);
  }
  w.Strs(r.fxVars);
}

// Reads a result and re-runs the cheap static checks on it: every stored VS
// is a vertex-shader DXBC blob, every pass index is in range, an OK result
// has a VS per pass. nullptr or what is wrong.
inline const char* ReadResult(CacheReader& rd, KeyResult& r) {
  r.key = rd.Str();
  r.path = rd.Str();
  r.why = rd.Str();
  r.kind = rd.U32() == kKindGb ? kKindGb : kKindShadow;
  r.ok = rd.U8() != 0;
  r.defines = static_cast<size_t>(rd.U64());
  r.vs.resize(rd.Count(256));
  for (PassVs& p : r.vs) {
    p.bytecode = rd.Bytes();
    VariantDiff& d = p.diff;
    for (uint32_t* v : {&d.instrA, &d.instrB, &d.tempsA, &d.tempsB, &d.cbOffset, &d.cbSize, &d.iidRegister})
      *v = rd.U32();
    d.cbName = rd.Str();
    p.disasm.instrA = rd.U32();
    p.disasm.instrB = rd.U32();
    p.disasm.outputs = rd.U32();
    p.disasm.extra = rd.Str();
    if (rd.ok && DxbcProgramType(p.bytecode.data(), p.bytecode.size()) != 1) return "a stored VS is not a VS blob";
  }
  r.techs.resize(rd.Count(16));
  for (TechVs& t : r.techs) {
    t.name = rd.Str();
    t.passVs.resize(rd.Count(kMaxPasses));
    for (int& i : t.passVs) {
      const uint32_t v = rd.U32();
      if (rd.ok && v >= r.vs.size()) return "a pass VS index is out of range";
      i = static_cast<int>(v);
    }
    t.gates.resize(rd.Count(kMaxPasses));
    for (PassGate& g : t.gates) {
      g.ok = rd.U8() != 0;
      g.prevUnused = rd.U8() != 0;
      g.psoVsOnly = rd.U8() != 0;
      g.used[0] = rd.U64();
      g.used[1] = rd.U64();
      g.stages = rd.U32();
      g.psTargets = rd.U32();
      for (int st = 0; st < kStages; ++st) g.names[st] = rd.Strs();
      g.why = rd.Str();
      g.readsOk = rd.U8() != 0;
      g.reads = rd.Strs();
      g.readsWhy = rd.Str();
    }
  }
  r.reads.resize(rd.Count(16));
  for (TechReads& t : r.reads) {
    t.name = rd.Str();
    t.why = rd.Str();
    t.ok = rd.U8() != 0;
    t.passes = rd.U32();
    t.shaders = rd.U32();
    t.bound = rd.Strs();
  }
  r.fxVars = rd.Strs();
  if (!rd.AtEnd()) return "payload malformed";
  if (r.ok && (r.vs.empty() || r.techs.empty())) return "OK result without VS";
  for (const TechVs& t : r.techs)
    if (r.ok && t.passVs.empty()) return "OK result without passes";
  return nullptr;
}

inline std::wstring CachePathLocked(const Snapshot& s) {
  CacheWriter id;
  WriteIdentity(id, s);
  char name[40];
  snprintf(name, sizeof(name), "%s%016llx.qvc", KindOf(s) == kKindGb ? "g_" : "s_",
           static_cast<unsigned long long>(Fnv64(id.b.data(), id.b.size())));
  return g_cacheDir + Widen(name);
}

// Size and content hash of a source file (memoized per start, revalidated by
// size and last-write time). false if unreadable.
inline bool SourceHash(const std::wstring& path, uint64_t& size, uint64_t& hash) {
  WIN32_FILE_ATTRIBUTE_DATA fa;
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
  const uint64_t sz = (static_cast<uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    auto it = g_cacheSrcMemo.find(path);
    if (it != g_cacheSrcMemo.end() && it->second.size == sz &&
        CompareFileTime(&it->second.written, &fa.ftLastWriteTime) == 0) {
      size = it->second.size;
      hash = it->second.hash;
      return true;
    }
  }
  std::string text;
  if (!ReadWholeFile(path, text)) return false;
  size = text.size();
  hash = Fnv64(text.data(), text.size());
  std::lock_guard<std::mutex> lock(g_cacheMutex);
  g_cacheSrcMemo[path] = {size, hash, fa.ftLastWriteTime};
  return true;
}

inline std::wstring SourcePath(const std::string& rel) {
  std::wstring p = g_root + Widen(rel);
  for (wchar_t& c : p)
    if (c == L'/') c = L'\\';
  return p;
}

// Loads the snapshot's cached result into out. nullptr on a hit; else the
// reject reason ("missing" when there is no file; detail: the first source
// that changed).
const char* CacheLoad(const Snapshot& s, KeyResult& out, std::string& detail, bool touch = true) {
  std::wstring path;
  std::string id, env;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (g_cacheDir.empty()) return "missing";
    path = CachePathLocked(s);
    CacheWriter w;
    WriteIdentity(w, s);
    id = std::move(w.b);
    CacheWriter e;
    WriteEnvLocked(e);
    env = std::move(e.b);
  }
  std::string file;
  if (!ReadWholeFile(path, file)) return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? "missing" : "unreadable";
  const auto* b = reinterpret_cast<const uint8_t*>(file.data());
  uint32_t format = 0, edit = 0;
  uint64_t size = 0, sum = 0;
  if (file.size() < kCacheHeader || memcmp(b, kCacheMagic, 8) != 0) return "bad magic";
  memcpy(&format, b + 8, 4);
  memcpy(&edit, b + 12, 4);
  memcpy(&size, b + 16, 8);
  memcpy(&sum, b + 24, 8);
  if (format != kCacheFormat) return "format version";
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (edit != g_cacheEditVersion) return "edit version";
  }
  if (size != file.size() - kCacheHeader) return "truncated";
  if (Fnv64(b + kCacheHeader, static_cast<size_t>(size)) != sum) return "checksum";
  const uint8_t* p = b + kCacheHeader;
  if (size < id.size() || memcmp(p, id.data(), id.size()) != 0) return "key mismatch";
  if (size - id.size() < env.size() || memcmp(p + id.size(), env.data(), env.size()) != 0)
    return "compiler or flags changed";
  const size_t head = id.size() + env.size();
  CacheReader rd(p + head, static_cast<size_t>(size - head));
  const uint32_t files = rd.Count(4096);
  for (uint32_t i = 0; i < files && rd.ok; ++i) {
    const std::string rel = rd.Str();
    const uint64_t fsize = rd.U64(), fhash = rd.U64();
    uint64_t nsize = 0, nhash = 0;
    if (rd.ok && (!SourceHash(SourcePath(rel), nsize, nhash) || nsize != fsize || nhash != fhash)) {
      detail = rel;
      return "source changed";
    }
  }
  const uint32_t missing = rd.Count(4096);
  for (uint32_t i = 0; i < missing && rd.ok; ++i) {
    const std::string rel = rd.Str();
    if (rd.ok && GetFileAttributesW(SourcePath(rel).c_str()) != INVALID_FILE_ATTRIBUTES) {
      detail = rel + " appeared";
      return "source changed";
    }
  }
  if (!rd.ok) return "payload malformed";
  if (files == 0) return "no sources recorded";
  KeyResult r;
  if (const char* why = ReadResult(rd, r)) return why;
  if (r.key != s.key || r.kind != KindOf(s)) return "key mismatch";
  out.key = std::move(r.key);
  out.path = std::move(r.path);
  out.why = std::move(r.why);
  out.kind = r.kind;
  out.ok = r.ok;
  out.defines = r.defines;
  out.vs = std::move(r.vs);
  out.techs = std::move(r.techs);
  out.reads = std::move(r.reads);
  out.fxVars = std::move(r.fxVars);
  out.msA = out.msB = 0;
  out.cached = true;
  // R90: last use for the cache's LRU cap (disk_prune.h). Not for the prewarm's check: that is not a use.
  if (touch) prune::TouchOnHit(path);
  return nullptr;
}

// Whether a finished compile is worth storing: the compiler ran, every input
// was recorded, the workers were not stopping, and the failure (if any) is a
// property of the inputs (not e.g. an out-of-memory HRESULT).
inline bool Cacheable(const KeyResult& r, const SourceLog& log) {
  return !g_stop.load() && log.compiles > 0 && !log.unreliable && !log.files.empty() &&
         r.why.find("compile failed: hr ") == std::string::npos;
}

// Writes the result atomically (temp file, then MoveFileEx). Worker thread.
void CacheSave(const Snapshot& s, const KeyResult& r, const SourceLog& log) {
  CacheWriter w;
  std::wstring path;
  uint32_t edit;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (g_cacheDir.empty() || !g_cacheWritable) return;
    path = CachePathLocked(s);
    WriteIdentity(w, s);
    WriteEnvLocked(w);
    edit = g_cacheEditVersion;
  }
  w.U32(static_cast<uint32_t>(log.files.size()));
  for (const SourceFile& f : log.files) {
    w.Str(f.rel);
    w.U64(f.size);
    w.U64(f.hash);
  }
  w.Strs(log.missing);
  WriteResult(w, r);
  std::string file(kCacheMagic, 8);
  const uint64_t size = w.b.size(), sum = Fnv64(w.b.data(), w.b.size());
  file.append(reinterpret_cast<const char*>(&kCacheFormat), 4);
  file.append(reinterpret_cast<const char*>(&edit), 4);
  file.append(reinterpret_cast<const char*>(&size), 8);
  file.append(reinterpret_cast<const char*>(&sum), 8);
  file += w.b;
  const std::wstring tmp = path + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
  bool ok = false, tempOk = false;
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  DWORD err = GetLastError();
  if (h != INVALID_HANDLE_VALUE) {
    DWORD put = 0;
    ok = WriteFile(h, file.data(), static_cast<DWORD>(file.size()), &put, nullptr) && put == file.size();
    if (!ok) err = GetLastError();
    tempOk = ok;
    CloseHandle(h);
    bool clearedRo = false;
    // A scanner or indexer briefly holding the target (or the fresh temp
    // file) makes the rename fail with a sharing/lock/access error: retried
    // (compile worker thread, never the render thread). Before, one such hit
    // turned cache writes off for the whole session.
    for (int attempt = 0; ok; ++attempt) {
      if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
      err = GetLastError();
      // R63: a read-only target (Saved Games restored from a backup or a sync tool) is not transient: its
      // attribute is cleared once, then the rename retried. Before, it failed every retry and turned saving off.
      if (err == ERROR_ACCESS_DENIED && !clearedRo) {
        clearedRo = true;
        const DWORD a = GetFileAttributesW(path.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY) &&
            SetFileAttributesW(path.c_str(), a & ~FILE_ATTRIBUTE_READONLY))
          continue;
      }
      const bool transient =
          err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED || err == ERROR_LOCK_VIOLATION;
      if (!transient || attempt >= 9) {
        ok = false;
        break;
      }
      Sleep(10);
    }
    if (!ok) DeleteFileW(tmp.c_str());
  }
  if (ok) return;
  bool first;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    first = g_cacheWriteFails++ == 0;
    // R63: only a temp file that cannot be written means the folder is (read-only folder, full disk): stop
    // trying, keep reading. One target that cannot be replaced (a deny ACL) costs that entry only.
    if (!tempOk) g_cacheWritable = false;
  }
  if (first && !tempOk)
    Log("shadow inst: cache: cannot write %ls (error %lu); continuing without saving", path.c_str(),
        static_cast<unsigned long>(err));
  else if (first)
    Log("shadow inst: cache: cannot replace %ls (error %lu); that entry is not saved, other entries still are",
        path.c_str(), static_cast<unsigned long>(err));
}

// Worker: the snapshot's key from the disk cache, else compiled (at idle
// priority) and stored.
void CompileKeyCached(const Snapshot& s, KeyResult& r) {
  bool useCache;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    useCache = !g_cacheDir.empty();
  }
  if (useCache) {
    std::string detail;
    const char* why = CacheLoad(s, r, detail);
    if (!why) {
      std::lock_guard<std::mutex> lock(g_cacheMutex);
      ++g_cacheHits;
      return;
    }
    if (strcmp(why, "missing") != 0) {
      std::lock_guard<std::mutex> lock(g_cacheMutex);
      ++g_cacheRejected;
      auto& e = g_cacheRejectWhy[why];
      if (e.first++ == 0) e.second = detail;
    }
  }
  SourceLog log;
  t_sourceLog = &log;
  const int prio = GetThreadPriority(GetCurrentThread());
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);  // first start: leave the cores to DCS
  CompileKey(s, r);
  SetThreadPriority(GetCurrentThread(), prio == THREAD_PRIORITY_ERROR_RETURN ? THREAD_PRIORITY_NORMAL : prio);
  t_sourceLog = nullptr;
  if (!useCache) return;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    ++g_cacheCompiled;
  }
  if (Cacheable(r, log)) CacheSave(s, r, log);
}

// "shadow inst: cache: N hits, M compiled, K rejected (reason n: detail, ...)";
// M counts the rejected keys too. Empty when the cache is off.
std::string CacheSummary() {
  std::lock_guard<std::mutex> lock(g_cacheMutex);
  if (g_cacheDir.empty()) return std::string();
  char b[160];
  snprintf(b, sizeof(b), "shadow inst: cache: %u hits, %u compiled, %u rejected", g_cacheHits, g_cacheCompiled,
           g_cacheRejected);
  std::string s = b;
  std::string why;
  for (auto& kv : g_cacheRejectWhy)
    why += (why.empty() ? "" : ", ") + kv.first + " " + std::to_string(kv.second.first) +
           (kv.second.second.empty() ? "" : ": " + kv.second.second);
  if (!why.empty()) s += " (" + why + ")";
  if (g_cacheWriteFails) s += "; " + std::to_string(g_cacheWriteFails) + " not written (folder not writable)";
  return s;
}

// Logs the summary when the workers went idle and something changed since
// the last one (once per start, plus once per later batch of new keys).
void LogCacheSummaryIfChanged() {
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    const uint32_t n = g_cacheHits + g_cacheCompiled;
    if (g_cacheDir.empty() || n == g_cacheLoggedAt) return;
    g_cacheLoggedAt = n;
  }
  const std::string s = CacheSummary();
  if (!s.empty()) Log("%s", s.c_str());
}
