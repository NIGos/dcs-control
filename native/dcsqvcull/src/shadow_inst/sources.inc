// DCS's shader sources: in-memory edits, the include handler
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// In-memory source edits (R12 sec. 1.3). Without QV_SHADOW_INSTANCED the edited
// text preprocesses to the original (verified offline: same effect bytes).
// ---------------------------------------------------------------------------

constexpr const char* kInstDefine = "QV_SHADOW_INSTANCED";
// G-buffer instancing (R13 stage 1): model_vs in vertex_shader.hlsl, the VS
// of every normal* / normal_cockpit* pass. The uniforms.hlsl edit is shared:
// it is active under either define.
constexpr const char* kModelInstDefine = "QV_MODEL_INSTANCED";
constexpr const char* kUniformsGuard = "#if defined(QV_SHADOW_INSTANCED) || defined(QV_MODEL_INSTANCED)";
constexpr const char* kUniformsFile = "model/common/uniforms.hlsl";
constexpr const char* kLkShadowFile = "model/functions/lk_shadow.hlsl";
constexpr const char* kVertexShaderFile = "model/functions/vertex_shader.hlsl";
// Variant selector of CompileEffect (bool true = the shadow variant).
enum : int { kVarRef = 0, kVarShadow = 1, kVarModel = 2 };
// Which files FxInclude edits.
enum : unsigned { kEditUniforms = 1, kEditLkShadow = 2, kEditVertexShader = 4, kEditAll = 7 };

inline size_t CountOf(const std::string& s, const char* what) {
  size_t n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
  return n;
}

// Returns nullptr on success, else why the anchors were not found.
inline const char* EditUniforms(std::string& s) {
  const char* field = "uint posStructOffset;";
  const char* endMark = "// GENERATED CODE END ID: def_uniforms";
  const size_t cb = s.find("cbuffer def_uniforms");
  if (cb == std::string::npos || CountOf(s, field) != 1 || CountOf(s, endMark) != 1)
    return "uniforms.hlsl: anchors not found exactly once";
  const size_t f = s.find(field);
  const size_t end = s.find(endMark);
  if (f < cb || end < f) return "uniforms.hlsl: posStructOffset is not inside def_uniforms";
  const size_t ls = s.rfind('\n', f) + 1;  // npos + 1 == 0
  size_t le = s.find('\n', f);
  if (le == std::string::npos) return "uniforms.hlsl: unexpected end of file";
  // Insert after the end marker's line first (offsets before it stay valid).
  size_t endLine = s.find('\n', end);
  endLine = endLine == std::string::npos ? s.size() : endLine + 1;
  s.insert(endLine, std::string(kUniformsGuard) + "\nstatic uint posStructOffset;\n#endif\n");
  const std::string line = s.substr(ls, le - ls);
  std::string repl = std::string(kUniformsGuard) + "\n\tuint qvPsoBase;\n#else\n" + line + "\n#endif";
  s.replace(ls, le - ls, repl);
  return nullptr;
}

inline const char* EditLkShadow(std::string& s) {
  const char* sig = "VS_OUTPUT_SHADOWS lk_shadow_vs(const VS_INPUT_SHADOWS input)";
  if (CountOf(s, sig) != 1) return "lk_shadow.hlsl: lk_shadow_vs signature not found exactly once";
  const size_t at = s.find(sig);
  const size_t brace = s.find('{', at);
  if (brace == std::string::npos) return "lk_shadow.hlsl: lk_shadow_vs body not found";
  s.insert(brace + 1, std::string("\n#ifdef ") + kInstDefine +
                          "\n\tposStructOffset = qvInstOffsets[qvPsoBase + qvIID];\n#endif");
  std::string repl = std::string("#ifdef ") + kInstDefine +
                     "\nStructuredBuffer<uint> qvInstOffsets : register(t127);\n"
                     "VS_OUTPUT_SHADOWS lk_shadow_vs(const VS_INPUT_SHADOWS input, uint qvIID : SV_InstanceID)\n"
                     "#else\n" +
                     sig + "\n#endif";
  s.replace(at, strlen(sig), repl);
  return nullptr;
}

// model/functions/vertex_shader.hlsl (R13 sec. 3): the same three additions to
// model_vs, behind QV_MODEL_INSTANCED. forest.hlsl's model_vs is not included
// by any effect [V grep of Bazar\shaders], so it is not edited.
inline const char* EditVertexShader(std::string& s) {
  const char* sig = "VS_OUTPUT model_vs(VS_INPUT input)";
  if (CountOf(s, sig) != 1) return "vertex_shader.hlsl: model_vs signature not found exactly once";
  const size_t at = s.find(sig);
  const size_t brace = s.find('{', at);
  if (brace == std::string::npos) return "vertex_shader.hlsl: model_vs body not found";
  s.insert(brace + 1, std::string("\n#ifdef ") + kModelInstDefine +
                          "\n\tposStructOffset = qvInstOffsets[qvPsoBase + qvIID];\n#endif");
  std::string repl = std::string("#ifdef ") + kModelInstDefine +
                     "\nStructuredBuffer<uint> qvInstOffsets : register(t127);\n"
                     "VS_OUTPUT model_vs(VS_INPUT input, uint qvIID : SV_InstanceID)\n"
                     "#else\n" +
                     sig + "\n#endif";
  s.replace(at, strlen(sig), repl);
  return nullptr;
}

// ---------------------------------------------------------------------------
// Include handler: DCS's lookup order over Bazar\shaders, optional edits.
// ---------------------------------------------------------------------------

inline std::string LowerSlashes(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

inline bool ReadWholeFile(const std::wstring& path, std::string& out) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER sz;
  bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart < (64ll << 20);
  if (ok) {
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD got = 0;
    ok = out.empty() || (ReadFile(h, &out[0], static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
  }
  CloseHandle(h);
  return ok;
}

inline std::wstring Widen(const std::string& s) {
  std::wstring w(s.size(), L'\0');
  for (size_t i = 0; i < s.size(); ++i) w[i] = static_cast<wchar_t>(static_cast<unsigned char>(s[i]));
  return w;
}

// FNV-1a 64 (cache checksums and source content hashes).
inline uint64_t Fnv64(const void* p, size_t n, uint64_t h = qvfnv::kOffset) { return qvfnv::Fnv64(p, n, h); }

// What the compiles of one key read, for the disk cache: every source file
// read by CompileEffect / FxInclude (path relative to the shaders root as
// probed, raw content before our edits) and every include probe that found
// no file (a file appearing there would change the lookup). Set per worker
// thread around one key's compiles (t_sourceLog).
struct SourceFile {
  std::string rel;
  uint64_t size = 0, hash = 0;
};
struct SourceLog {
  std::vector<SourceFile> files;
  std::vector<std::string> missing;
  uint32_t compiles = 0;    // D3DCompile2 calls
  bool unreliable = false;  // a file changed between reads, or exists but was unreadable
  void AddFile(const std::string& relRaw, const std::string& text) {
    const std::string rel = LowerSlashes(relRaw);
    const uint64_t h = Fnv64(text.data(), text.size());
    for (const SourceFile& f : files)
      if (f.rel == rel) {
        if (f.size != text.size() || f.hash != h) unreliable = true;
        return;
      }
    files.push_back({rel, text.size(), h});
  }
  void AddMissing(const std::wstring& path, const std::string& relRaw) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
      unreliable = true;  // there but not readable: not a stable input
      return;
    }
    const std::string rel = LowerSlashes(relRaw);
    for (const std::string& m : missing)
      if (m == rel) return;
    missing.push_back(rel);
  }
};
thread_local SourceLog* t_sourceLog = nullptr;
std::atomic<uint32_t> g_d3dCompiles{0};  // every D3DCompile2 call of CompileEffect (tests: a cache hit adds none)

class FxInclude : public ID3DInclude {
 public:
  // root: ...\Bazar\shaders\ (trailing backslash); folder: the main file's
  // folder relative to root with '/' and trailing '/', e.g. "model/".
  // edit: kEdit* mask of the files to edit in memory.
  FxInclude(const std::wstring& root, const std::string& folder, unsigned edit)
      : root_(root), folder_(folder), edit_(edit) {
    wchar_t full[MAX_PATH];
    const DWORD n = GetFullPathNameW(root_.c_str(), MAX_PATH, full, nullptr);
    rootFull_ = n && n < MAX_PATH ? LowerSlashes(Narrow(full)) : LowerSlashes(Narrow(root_));
  }

  HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override {
    *data = nullptr;
    *bytes = 0;
    std::string text, rel;
    bool found = false;
    for (int pass = 0; pass < 2 && !found; ++pass) {
      const std::string relTry = (pass == 0 ? folder_ : std::string()) + name;
      std::wstring path = root_ + Widen(relTry);
      for (wchar_t& c : path)
        if (c == L'/') c = L'\\';
      if (!ReadWholeFile(path, text)) {
        if (t_sourceLog) t_sourceLog->AddMissing(path, relTry);
      } else {
        found = true;
        if (t_sourceLog) t_sourceLog->AddFile(relTry, text);
        wchar_t full[MAX_PATH];
        const DWORD n = GetFullPathNameW(path.c_str(), MAX_PATH, full, nullptr);
        rel = LowerSlashes(n && n < MAX_PATH ? Narrow(full) : relTry);
        if (rel.compare(0, rootFull_.size(), rootFull_) == 0) rel = rel.substr(rootFull_.size());
      }
    }
    if (!found) {
      if (missing.empty()) missing = name;
      return E_FAIL;
    }
    ++opened;
    if ((edit_ & kEditUniforms) && rel == kUniformsFile) {
      if (const char* why = EditUniforms(text)) {
        if (error.empty()) error = why;
        return E_FAIL;
      }
      ++editedUniforms;
    } else if ((edit_ & kEditLkShadow) && rel == kLkShadowFile) {
      if (const char* why = EditLkShadow(text)) {
        if (error.empty()) error = why;
        return E_FAIL;
      }
      ++editedLkShadow;
    } else if ((edit_ & kEditVertexShader) && rel == kVertexShaderFile) {
      if (const char* why = EditVertexShader(text)) {
        if (error.empty()) error = why;
        return E_FAIL;
      }
      ++editedVertexShader;
    }
    char* buf = new char[text.size() + 1];
    memcpy(buf, text.data(), text.size());
    buf[text.size()] = 0;
    *data = buf;
    *bytes = static_cast<UINT>(text.size());
    return S_OK;
  }

  HRESULT __stdcall Close(LPCVOID data) override {
    delete[] static_cast<const char*>(data);
    return S_OK;
  }

  int opened = 0, editedUniforms = 0, editedLkShadow = 0, editedVertexShader = 0;
  std::string missing, error;

 private:
  static std::string Narrow(const std::wstring& w) {
    std::string s(w.size(), '\0');
    for (size_t i = 0; i < w.size(); ++i) s[i] = w[i] < 128 ? static_cast<char>(w[i]) : '?';
    return s;
  }
  std::wstring root_;
  std::string folder_, rootFull_;
  unsigned edit_;
};
