// The compiler and the static checks of a variant against DCS's
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Compiler (d3dcompiler_47 from System32, as DCS uses) and the static checks
// ---------------------------------------------------------------------------

struct Compiler {
  HMODULE dll = nullptr;
  decltype(&D3DCompile2) compile2 = nullptr;
  decltype(&D3DReflect) reflect = nullptr;
  decltype(&D3DDisassemble) disassemble = nullptr;  // optional (G-buffer check 4)
  std::string path;

  bool Load() {
    if (compile2) return true;
    wchar_t sys[MAX_PATH];
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n >= MAX_PATH - 24) return false;
    std::wstring p = std::wstring(sys) + L"\\d3dcompiler_47.dll";
    dll = LoadLibraryW(p.c_str());
    if (!dll) return false;
    compile2 = reinterpret_cast<decltype(&D3DCompile2)>(GetProcAddress(dll, "D3DCompile2"));
    reflect = reinterpret_cast<decltype(&D3DReflect)>(GetProcAddress(dll, "D3DReflect"));
    disassemble = reinterpret_cast<decltype(&D3DDisassemble)>(GetProcAddress(dll, "D3DDisassemble"));
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(dll, buf, MAX_PATH);
    path = buf;
    return compile2 && reflect;
  }
};

struct Define {
  std::string name, value;
  bool keyValue = true;  // "=value" appears in the shader key (DCS: qword +0x50 != 0)
};

// What one DX11Shader was compiled from.
struct SourceKey {
  std::string path;  // normalized, relative to the shaders root, e.g. "model/def_material.fx"
  std::string key;   // DCS's key string (+0x78)
  std::vector<Define> defines;
};

// DCS's key format (0xa1a60): path [":" {name ["=" value] ";"}...].
inline std::string BuildKey(const std::string& path, const std::vector<Define>& defines) {
  std::string k = path;
  if (!defines.empty()) k += ':';
  for (const Define& d : defines) {
    k += d.name;
    if (d.keyValue) {
      k += '=';
      k += d.value;
    }
    k += ';';
  }
  return k;
}

// Parses a DCS key back into path + defines (used by the offline tests on
// the .fxo cache headers).
inline bool ParseKey(const std::string& key, SourceKey& out) {
  const size_t colon = key.find(':');
  out.key = key;
  out.path = key.substr(0, colon);
  out.defines.clear();
  if (colon == std::string::npos) return !out.path.empty();
  size_t at = colon + 1;
  while (at < key.size()) {
    const size_t semi = key.find(';', at);
    if (semi == std::string::npos) return false;
    const std::string item = key.substr(at, semi - at);
    Define d;
    const size_t eq = item.find('=');
    d.name = item.substr(0, eq);
    d.keyValue = eq != std::string::npos;
    d.value = d.keyValue ? item.substr(eq + 1) : std::string();
    out.defines.push_back(d);
    at = semi + 1;
  }
  return BuildKey(out.path, out.defines) == key;
}

// Folder part of a normalized path, with trailing '/'.
inline std::string FolderOf(const std::string& path) {
  const size_t s = path.rfind('/');
  return s == std::string::npos ? std::string() : path.substr(0, s + 1);
}

// DCS's target and flags [V 0x2e720]; also part of the disk cache's environment.
constexpr const char* kFxTarget = "fx_5_0";
constexpr UINT kFxFlags = D3DCOMPILE_OPTIMIZATION_LEVEL3;

// Compiles one effect as DCS does. edit = serve the edited includes; with
// instanced = kVarShadow (or true) uniforms.hlsl + lk_shadow.hlsl are edited
// and QV_SHADOW_INSTANCED is added (shadow variant b); with kVarModel
// uniforms.hlsl + vertex_shader.hlsl are edited and QV_MODEL_INSTANCED is
// added (G-buffer variant b). edit without instanced edits all three files
// and adds no define: the inertness check of the edits. editsApplied: bit 0
// uniforms, bit 1 lk_shadow, bit 2 vertex_shader.
inline bool CompileEffect(const Compiler& c, const std::wstring& root, const SourceKey& k, bool edit, int instanced,
                          std::vector<uint8_t>& out, std::string& err, double* ms = nullptr,
                          int* editsApplied = nullptr) {
  out.clear();
  if (FolderOf(k.path).size() >= 6 && FolderOf(k.path).compare(FolderOf(k.path).size() - 6, 6, "inter/") == 0) {
    err = "folder ends in inter/ (DCS include rule not reproduced)";
    return false;
  }
  std::string src;
  std::wstring mainPath = root + Widen(k.path);
  for (wchar_t& ch : mainPath)
    if (ch == L'/') ch = L'\\';
  if (!ReadWholeFile(mainPath, src)) {
    if (t_sourceLog) t_sourceLog->AddMissing(mainPath, k.path);
    err = "source file not found under Bazar\\shaders";
    return false;
  }
  if (t_sourceLog) t_sourceLog->AddFile(k.path, src);
  std::vector<D3D_SHADER_MACRO> macros;
  for (const Define& d : k.defines) macros.push_back({d.name.c_str(), d.value.c_str()});
  if (instanced == kVarShadow) macros.push_back({kInstDefine, "1"});
  if (instanced == kVarModel) macros.push_back({kModelInstDefine, "1"});
  macros.push_back({nullptr, nullptr});
  const unsigned mask = !edit ? 0u
                        : instanced == kVarShadow ? kEditUniforms | kEditLkShadow
                        : instanced == kVarModel  ? kEditUniforms | kEditVertexShader
                                                  : kEditAll;
  FxInclude inc(root, FolderOf(k.path), mask);
  ID3DBlob* code = nullptr;
  ID3DBlob* errs = nullptr;
  LARGE_INTEGER t0, t1, f;
  g_d3dCompiles.fetch_add(1);
  if (t_sourceLog) ++t_sourceLog->compiles;
  QueryPerformanceCounter(&t0);
  const HRESULT hr = c.compile2(src.data(), src.size(), k.path.c_str(), macros.data(), &inc, nullptr, kFxTarget,
                                kFxFlags, 0, 0, nullptr, 0, &code, &errs);
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  if (ms) *ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart;
  if (editsApplied)
    *editsApplied = (inc.editedUniforms ? 1 : 0) + (inc.editedLkShadow ? 2 : 0) + (inc.editedVertexShader ? 4 : 0);
  bool ok = SUCCEEDED(hr) && code;
  if (!ok) {
    if (!inc.error.empty()) {
      err = inc.error;
    } else if (errs && errs->GetBufferSize()) {
      const char* m = static_cast<const char*>(errs->GetBufferPointer());
      const char* e = strstr(m, "error");
      std::string line(e ? e : m);
      const size_t nl = line.find('\n');
      err = "compile failed: " + line.substr(0, std::min<size_t>(nl, 200));
    } else if (!inc.missing.empty()) {
      err = "include not found: " + inc.missing;
    } else {
      char b[64];
      snprintf(b, sizeof(b), "compile failed: hr 0x%08lx", static_cast<unsigned long>(hr));
      err = b;
    }
  } else if (edit && instanced == kVarShadow && (inc.editedUniforms != 1 || inc.editedLkShadow != 1)) {
    ok = false;
    err = inc.editedUniforms != 1 ? "effect does not include model/common/uniforms.hlsl"
                                  : "effect does not include model/functions/lk_shadow.hlsl";
  } else if (edit && instanced == kVarModel && (inc.editedUniforms != 1 || inc.editedVertexShader != 1)) {
    ok = false;
    err = inc.editedUniforms != 1 ? "effect does not include model/common/uniforms.hlsl"
                                  : "effect does not include model/functions/vertex_shader.hlsl exactly once";
  }
  if (ok) {
    const auto* p = static_cast<const uint8_t*>(code->GetBufferPointer());
    out.assign(p, p + code->GetBufferSize());
  }
  if (code) code->Release();
  if (errs) errs->Release();
  return ok;
}

// Result of comparing one pass's VS: (a) reference, (b) instanced.
struct VariantDiff {
  uint32_t instrA = 0, instrB = 0, tempsA = 0, tempsB = 0;
  uint32_t cbOffset = 0, cbSize = 0;  // posStructOffset/qvPsoBase offset, def_uniforms size
  uint32_t iidRegister = 0;
  std::string cbName;
};

// Static checks of R12 sec. 1.3 (1-3) with D3DReflect. Returns nullptr when (b)
// is (a) plus exactly the instancing additions, else the first difference.
inline const char* CompareVariants(const Compiler& c, const FxBlob& a, const FxBlob& b, VariantDiff& d,
                                   std::string& detail) {
  // 1. Output signature, byte for byte (PS linkage).
  uint32_t na = 0, nb = 0;
  const char* osgn = DxbcChunk(a.p, a.n, "OSGN", nullptr) ? "OSGN" : "OSG5";
  const uint8_t* oa = DxbcChunk(a.p, a.n, osgn, &na);
  const uint8_t* ob = DxbcChunk(b.p, b.n, osgn, &nb);
  if (!oa || !ob || na != nb || memcmp(oa, ob, na) != 0) return "output signature differs";
  ID3D11ShaderReflection* ra = nullptr;
  ID3D11ShaderReflection* rb = nullptr;
  if (FAILED(c.reflect(a.p, a.n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&ra))) ||
      FAILED(c.reflect(b.p, b.n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&rb)))) {
    if (ra) ra->Release();
    return "D3DReflect failed";
  }
  const char* why = nullptr;
  D3D11_SHADER_DESC da = {}, db = {};
  ra->GetDesc(&da);
  rb->GetDesc(&db);
  d.instrA = da.InstructionCount;
  d.instrB = db.InstructionCount;
  d.tempsA = da.TempRegisterCount;
  d.tempsB = db.TempRegisterCount;
  // 2. Input signature: (a)'s entries unchanged, plus one SV_InstanceID.
  if (db.InputParameters != da.InputParameters + 1) why = "input signature: expected exactly one added parameter";
  for (UINT i = 0, j = 0; !why && j < db.InputParameters; ++j) {
    D3D11_SIGNATURE_PARAMETER_DESC pb = {};
    rb->GetInputParameterDesc(j, &pb);
    if (pb.SystemValueType == D3D_NAME_INSTANCE_ID) {
      d.iidRegister = pb.Register;
      continue;
    }
    if (i >= da.InputParameters) {
      why = "input signature: unexpected added parameter";
      break;
    }
    D3D11_SIGNATURE_PARAMETER_DESC pa = {};
    ra->GetInputParameterDesc(i++, &pa);
    if (strcmp(pa.SemanticName, pb.SemanticName) != 0 || pa.SemanticIndex != pb.SemanticIndex ||
        pa.Register != pb.Register || pa.SystemValueType != pb.SystemValueType ||
        pa.ComponentType != pb.ComponentType || pa.Mask != pb.Mask || pa.ReadWriteMask != pb.ReadWriteMask)
      why = "input signature: an existing parameter changed";
  }
  // 3a. Constant buffers: (a)'s, plus the element-type record RDEF keeps for
  // the new structured buffer (D3D_CT_RESOURCE_BIND_INFO "qvInstOffsets").
  int renamed = 0;
  if (!why) {
    D3D11_SHADER_BUFFER_DESC q = {};
    if (db.ConstantBuffers != da.ConstantBuffers + 1 ||
        FAILED(rb->GetConstantBufferByName("qvInstOffsets")->GetDesc(&q)) || q.Type != D3D_CT_RESOURCE_BIND_INFO ||
        q.Size != 4)
      why = "constant buffers: expected (a)'s plus the qvInstOffsets element record";
  }
  for (UINT i = 0; !why && i < da.ConstantBuffers; ++i) {
    ID3D11ShaderReflectionConstantBuffer* ca = ra->GetConstantBufferByIndex(i);
    D3D11_SHADER_BUFFER_DESC ba = {}, bb = {};
    ca->GetDesc(&ba);
    ID3D11ShaderReflectionConstantBuffer* cbb = rb->GetConstantBufferByName(ba.Name);
    if (FAILED(cbb->GetDesc(&bb))) {
      why = "a constant buffer is missing in (b)";
      break;
    }
    if (ba.Type != bb.Type || ba.Size != bb.Size || ba.Variables != bb.Variables || ba.uFlags != bb.uFlags) {
      why = "a constant buffer's size or variable count differs";
      detail = ba.Name;
      break;
    }
    for (UINT v = 0; !why && v < ba.Variables; ++v) {
      ID3D11ShaderReflectionVariable* va = ca->GetVariableByIndex(v);
      ID3D11ShaderReflectionVariable* vb = cbb->GetVariableByIndex(v);
      D3D11_SHADER_VARIABLE_DESC xa = {}, xb = {};
      D3D11_SHADER_TYPE_DESC ta = {}, tb = {};
      va->GetDesc(&xa);
      vb->GetDesc(&xb);
      va->GetType()->GetDesc(&ta);
      vb->GetType()->GetDesc(&tb);
      if (xa.StartOffset != xb.StartOffset || xa.Size != xb.Size || xa.uFlags != xb.uFlags ||
          ta.Class != tb.Class || ta.Type != tb.Type || ta.Rows != tb.Rows || ta.Columns != tb.Columns ||
          ta.Elements != tb.Elements || ta.Members != tb.Members) {
        why = "a constant-buffer variable's offset, size or type differs";
        detail = xa.Name;
        break;
      }
      if (strcmp(xa.Name, xb.Name) != 0) {
        if (strcmp(xa.Name, "posStructOffset") == 0 && strcmp(xb.Name, "qvPsoBase") == 0) {
          ++renamed;
          d.cbOffset = xa.StartOffset;
          d.cbSize = ba.Size;
          d.cbName = ba.Name;
        } else {
          why = "a constant-buffer variable was renamed";
          detail = xa.Name;
        }
      }
    }
  }
  if (!why && renamed != 1) why = "posStructOffset -> qvPsoBase not found exactly once";
  // 3b. Bindings: (a)'s unchanged, plus qvInstOffsets at t127.
  if (!why && db.BoundResources != da.BoundResources + 1) why = "bindings: expected exactly one added binding";
  for (UINT i = 0; !why && i < da.BoundResources; ++i) {
    D3D11_SHADER_INPUT_BIND_DESC ba = {}, bb = {};
    ra->GetResourceBindingDesc(i, &ba);
    if (FAILED(rb->GetResourceBindingDescByName(ba.Name, &bb)) || ba.Type != bb.Type ||
        ba.BindPoint != bb.BindPoint || ba.BindCount != bb.BindCount || ba.uFlags != bb.uFlags ||
        ba.ReturnType != bb.ReturnType || ba.Dimension != bb.Dimension || ba.NumSamples != bb.NumSamples) {
      why = "bindings: an existing binding changed";
      detail = ba.Name;
    }
  }
  if (!why) {
    D3D11_SHADER_INPUT_BIND_DESC q = {};
    if (FAILED(rb->GetResourceBindingDescByName("qvInstOffsets", &q)) || q.Type != D3D_SIT_STRUCTURED ||
        q.BindPoint != 127 || q.BindCount != 1)
      why = "bindings: qvInstOffsets is not a structured buffer at t127";
  }
  ra->Release();
  rb->Release();
  return why;
}
