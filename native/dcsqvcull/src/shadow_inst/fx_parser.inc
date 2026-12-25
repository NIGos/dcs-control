// FX11 fx_5_0 binaries read (pure); the resources a shadow technique reads
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// FX11 fx_5_0 binary parser (pure; unit tested on DCS's own .fxo files)
// ---------------------------------------------------------------------------
// Layout as in FX11's EffectBinaryFormat.h / EffectLoad.cpp: a 0x60-byte
// header, the unstructured block (names, types, initializers, shader blobs;
// every o* offset is relative to it), then the structured stream: constant
// buffers + numeric variables, object variables, interface variables, groups
// -> techniques -> passes -> assignments. Object types 25-30 are the SM5
// shader variables (PS, VS, GS, CS, HS, DS) [M: the 265 .fxo files].

constexpr uint32_t kFx5Tag = 0xFEFF2001;
constexpr uint32_t kStateVertexShader = 6;  // pass assignment state index of SetVertexShader [M]

struct FxBlob {
  const uint8_t* p = nullptr;
  uint32_t n = 0;
};
struct FxAssign {
  uint32_t state = 0, index = 0, type = 0, init = 0;
  FxBlob shader;     // resolved shader, if any
  bool dynamic = false;  // selected by a runtime index or expression
  bool unresolved = false;  // names no variable of the effect, or an element past a shader array's end
};
struct FxPass {
  std::string name;
  std::vector<FxAssign> assigns;
};
struct FxTechnique {
  std::string group, name;
  std::vector<FxPass> passes;
};
struct FxObjectVar {
  std::string name, typeName;
  uint32_t objType = 0, elements = 0;
  std::vector<FxBlob> shaders;  // shader variables: one per element (p == nullptr: NULL)
};
struct FxEffect {
  uint32_t cbs = 0, numeric = 0, objects = 0, techniques = 0, totalShaders = 0, inlineShaders = 0, groups = 0;
  std::vector<FxObjectVar> vars;
  std::vector<std::string> otherNames;  // constant buffers, numeric and interface variables
  std::vector<FxTechnique> techs;
  size_t size = 0;  // bytes consumed (header + unstructured + structured)
  uint32_t shaderBlobs = 0, inlineBlobs = 0;
};

class FxReader {
 public:
  FxReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  bool ok = true;
  const char* why = nullptr;
  size_t pos = 0;
  uint32_t U32() {
    if (!ok || n_ - pos < 4 || pos > n_) return Fail("structured data truncated"), 0u;
    uint32_t v;
    memcpy(&v, p_ + pos, 4);
    pos += 4;
    return v;
  }
  void Skip(size_t words) {
    for (size_t i = 0; i < words && ok; ++i) U32();
  }
  void Fail(const char* w) {
    if (ok) why = w;
    ok = false;
  }

 private:
  const uint8_t* p_;
  size_t n_;
};

class FxParser {
 public:
  FxParser(const uint8_t* p, size_t n) : p_(p), n_(n), r_(p, n) {}

  bool Parse(FxEffect& fx, std::string& err) {
    if (!p_ || n_ < 0x60) return Err(err, "too small for an fx_5_0 header");
    uint32_t h[24];
    memcpy(h, p_, sizeof(h));
    if (h[0] != kFx5Tag) return Err(err, "not an fx_5_0 effect (tag)");
    fx.cbs = h[1];
    fx.numeric = h[2];
    fx.objects = h[3];
    if (h[4] || h[5] || h[6]) return Err(err, "effect pools are not supported");
    fx.techniques = h[7];
    cbU_ = h[8];
    fx.totalShaders = h[17];
    fx.inlineShaders = h[18];
    fx.groups = h[19];
    const uint32_t interfaces = h[21];
    if (cbU_ > n_ - 0x60) return Err(err, "unstructured block larger than the effect");
    u_ = p_ + 0x60;
    r_ = FxReader(p_, n_);
    r_.pos = 0x60 + cbU_;
    // Constant buffers and their numeric variables.
    // SBinaryConstantBuffer: oName, Size, Flags, cVariables, ExplicitBindPoint;
    // SBinaryNumericVariable: oName, oType, oSemantic, Offset, oDefaultValue, Flags.
    for (uint32_t i = 0; i < fx.cbs && r_.ok; ++i) {
      const uint32_t oCb = r_.U32();
      r_.Skip(2);
      const uint32_t vars = r_.U32();
      r_.Skip(1);
      if (r_.ok) fx.otherNames.push_back(Str(oCb));
      Annotations();
      if (vars > 100000) r_.Fail("implausible variable count");
      for (uint32_t v = 0; v < vars && r_.ok; ++v) {
        const uint32_t oVar = r_.U32();
        r_.Skip(5);
        if (r_.ok) fx.otherNames.push_back(Str(oVar));
        Annotations();
      }
    }
    // Object variables.
    for (uint32_t i = 0; i < fx.objects && r_.ok; ++i) {
      FxObjectVar var;
      const uint32_t oName = r_.U32(), oType = r_.U32();
      r_.Skip(2);
      Type t;
      if (!r_.ok || !ReadType(oType, t)) break;
      if (t.varType != 2) {
        r_.Fail("object variable without an object type");
        break;
      }
      var.name = Str(oName);
      var.typeName = t.name;
      var.objType = t.objType;
      var.elements = t.elements;
      const uint32_t n = t.elements ? t.elements : 1;
      if (n > 65536) {
        r_.Fail("implausible element count");
        break;
      }
      switch (t.objType) {
        case 2: case 3: case 4: case 21:  // blend, depth-stencil, rasterizer, sampler blocks
          for (uint32_t e = 0; e < n && r_.ok; ++e) {
            const uint32_t c = r_.U32();
            if (c > 4096) r_.Fail("implausible assignment count");
            r_.Skip(4ull * c);
          }
          break;
        case 5: case 6: case 7:  // SM4 shaders: oShader
          for (uint32_t e = 0; e < n && r_.ok; ++e) var.shaders.push_back(Blob(r_.U32(), false));
          break;
        case 8:  // GS with stream output: oShader, oSODecl
          for (uint32_t e = 0; e < n && r_.ok; ++e) {
            var.shaders.push_back(Blob(r_.U32(), false));
            r_.Skip(1);
          }
          break;
        case 25: case 26: case 27: case 28: case 29: case 30:  // SM5 shaders: SBinaryShaderData5
          for (uint32_t e = 0; e < n && r_.ok; ++e) {
            var.shaders.push_back(Blob(r_.U32(), false));
            r_.Skip(8);
          }
          break;
        case 1:  // strings
          r_.Skip(n);
          break;
        default:  // textures, buffers, views: no per-element data
          break;
      }
      Annotations();
      fx.vars.push_back(std::move(var));
    }
    // Interface variables.
    for (uint32_t i = 0; i < interfaces && r_.ok; ++i) {
      const uint32_t oName = r_.U32();
      r_.Skip(3);
      if (r_.ok) fx.otherNames.push_back(Str(oName));
      Annotations();
    }
    // Groups, techniques, passes.
    for (uint32_t g = 0; g < fx.groups && r_.ok; ++g) {
      const uint32_t oGroup = r_.U32(), techs = r_.U32();
      Annotations();
      if (techs > 65536) r_.Fail("implausible technique count");
      for (uint32_t t = 0; t < techs && r_.ok; ++t) {
        FxTechnique tech;
        tech.group = oGroup ? Str(oGroup) : std::string();
        const uint32_t oTech = r_.U32(), passes = r_.U32();
        tech.name = Str(oTech);
        Annotations();
        if (passes > 4096) r_.Fail("implausible pass count");
        for (uint32_t p = 0; p < passes && r_.ok; ++p) {
          FxPass pass;
          const uint32_t oPass = r_.U32(), assigns = r_.U32();
          pass.name = oPass ? Str(oPass) : std::string();
          Annotations();
          if (assigns > 4096) r_.Fail("implausible assignment count");
          for (uint32_t a = 0; a < assigns && r_.ok; ++a) {
            FxAssign as;
            as.state = r_.U32();
            as.index = r_.U32();
            as.type = r_.U32();
            as.init = r_.U32();
            if (r_.ok) Resolve(fx, as);
            pass.assigns.push_back(as);
          }
          tech.passes.push_back(std::move(pass));
        }
        fx.techs.push_back(std::move(tech));
      }
    }
    if (!r_.ok) return Err(err, r_.why ? r_.why : "malformed effect");
    fx.size = r_.pos;
    fx.shaderBlobs = blobs_;
    fx.inlineBlobs = inline_;
    return true;
  }

 private:
  struct Type {
    std::string name;
    uint32_t varType = 0, elements = 0, objType = 0;
  };

  static bool Err(std::string& err, const char* w) {
    err = w;
    return false;
  }

  std::string Str(uint32_t off) {
    if (off >= cbU_) {
      r_.Fail("string offset outside the unstructured block");
      return std::string();
    }
    const void* z = memchr(u_ + off, 0, cbU_ - off);
    if (!z) {
      r_.Fail("unterminated string");
      return std::string();
    }
    return std::string(reinterpret_cast<const char*>(u_ + off), static_cast<const uint8_t*>(z) - (u_ + off));
  }

  bool ReadType(uint32_t off, Type& t) {
    if (off > cbU_ || cbU_ - off < 28) {
      r_.Fail("type offset outside the unstructured block");
      return false;
    }
    uint32_t w[7];
    memcpy(w, u_ + off, sizeof(w));
    t.name = Str(w[0]);
    t.varType = w[1];
    t.elements = w[2];
    t.objType = w[6];
    return r_.ok;
  }

  void Annotations() {
    const uint32_t n = r_.U32();
    if (n > 4096) r_.Fail("implausible annotation count");
    for (uint32_t i = 0; i < n && r_.ok; ++i) {
      r_.U32();  // oName
      Type t;
      if (!ReadType(r_.U32(), t)) return;
      if (t.varType == 2 && t.objType == 1)
        r_.Skip(t.elements ? t.elements : 1);  // string offsets
      else
        r_.Skip(1);  // oDefaultValue
    }
  }

  FxBlob Blob(uint32_t off, bool isInline) {
    FxBlob b;
    if (off == 0) return b;  // NULL shader
    if (off > cbU_ || cbU_ - off < 4) {
      r_.Fail("shader offset outside the unstructured block");
      return b;
    }
    uint32_t n;
    memcpy(&n, u_ + off, 4);
    if (n > cbU_ - off - 4) {
      r_.Fail("shader blob outside the unstructured block");
      return b;
    }
    b.p = u_ + off + 4;
    b.n = n;
    ++blobs_;
    if (isInline) ++inline_;
    return b;
  }

  const FxObjectVar* FindVar(const FxEffect& fx, const std::string& name) {
    for (const FxObjectVar& v : fx.vars)
      if (v.name == name) return &v;
    return nullptr;
  }

  // Shader selected by one pass assignment (ECAT_* types of FX11).
  bool IsOtherName(const FxEffect& fx, const std::string& name) {
    for (const std::string& n : fx.otherNames)
      if (n == name) return true;
    return false;
  }

  void Resolve(const FxEffect& fx, FxAssign& a) {
    switch (a.type) {
      case 2: {  // variable
        const std::string name = Str(a.init);
        const FxObjectVar* v = FindVar(fx, name);
        if (v && !v->shaders.empty()) a.shader = v->shaders[0];
        a.unresolved = !v && !IsOtherName(fx, name);
        break;
      }
      case 3: {  // constant index into an array variable
        if (a.init > cbU_ || cbU_ - a.init < 8) return r_.Fail("initializer outside the unstructured block");
        uint32_t w[2];
        memcpy(w, u_ + a.init, 8);
        const std::string name = Str(w[0]);
        const FxObjectVar* v = FindVar(fx, name);
        if (v && w[1] < v->shaders.size()) a.shader = v->shaders[w[1]];
        a.unresolved = v ? (!v->shaders.empty() && w[1] >= v->shaders.size()) : !IsOtherName(fx, name);
        break;
      }
      case 7: case 8: {  // inline shader (SM4: oShader, oSODecl; SM5: SBinaryShaderData5)
        if (a.init > cbU_ || cbU_ - a.init < 4) return r_.Fail("initializer outside the unstructured block");
        uint32_t o;
        memcpy(&o, u_ + a.init, 4);
        a.shader = Blob(o, true);
        break;
      }
      case 4: case 5: case 6:
        a.dynamic = true;
        break;
      default:  // constants (e.g. SetGeometryShader(NULL))
        break;
    }
  }

  const uint8_t* p_;
  size_t n_;
  FxReader r_;
  const uint8_t* u_ = nullptr;
  uint32_t cbU_ = 0, blobs_ = 0, inline_ = 0;
};

inline bool ParseFx5(const uint8_t* p, size_t n, FxEffect& fx, std::string& err) {
  FxParser parser(p, n);
  return parser.Parse(fx, err);
}

// DXBC chunk by FourCC (nullptr if absent or malformed).
inline const uint8_t* DxbcChunk(const uint8_t* p, size_t n, const char* cc, uint32_t* size) {
  if (!p || n < 32 || memcmp(p, "DXBC", 4) != 0) return nullptr;
  uint32_t total, count;
  memcpy(&total, p + 24, 4);
  memcpy(&count, p + 28, 4);
  if (total > n || count > 64 || 32ull + 4ull * count > total) return nullptr;
  for (uint32_t c = 0; c < count; ++c) {
    uint32_t off, sz;
    memcpy(&off, p + 32 + 4 * c, 4);
    if (off > total || total - off < 8) return nullptr;
    memcpy(&sz, p + off + 4, 4);
    if (sz > total - off - 8) return nullptr;
    if (memcmp(p + off, cc, 4) == 0) {
      if (size) *size = sz;
      return p + off + 8;
    }
  }
  return nullptr;
}

// D3D10_SB program type of a DXBC shader (0 PS, 1 VS, 2 GS, 3 HS, 4 DS, 5 CS), -1 if unknown.
inline int DxbcProgramType(const uint8_t* p, size_t n) {
  uint32_t sz = 0;
  const uint8_t* c = DxbcChunk(p, n, "SHEX", &sz);
  if (!c) c = DxbcChunk(p, n, "SHDR", &sz);
  if (!c || sz < 4) return -1;
  uint32_t v;
  memcpy(&v, c, 4);
  return static_cast<int>(v >> 16);
}

// The VS of every pass of a technique (by name, any group). Returns false
// with a reason when the technique is missing or a pass has no static VS.
inline bool TechniqueVs(const FxEffect& fx, const char* tech, std::vector<FxBlob>& out, std::string& err) {
  out.clear();
  const FxTechnique* t = nullptr;
  for (const FxTechnique& x : fx.techs)
    if (x.name == tech) {
      if (t) {
        err = std::string("technique ") + tech + " exists in more than one group";
        return false;
      }
      t = &x;
    }
  if (!t) {
    err = std::string("technique ") + tech + " not in the compiled effect";
    return false;
  }
  for (size_t p = 0; p < t->passes.size(); ++p) {
    FxBlob vs;
    int seen = 0;
    for (const FxAssign& a : t->passes[p].assigns) {
      if (a.state != kStateVertexShader) continue;
      ++seen;
      if (a.dynamic) {
        err = std::string(tech) + ": vertex shader selected at run time";
        return false;
      }
      vs = a.shader;
    }
    if (seen != 1 || !vs.p) {
      err = std::string(tech) + ": pass " + std::to_string(p) + (seen ? " has a NULL vertex shader" : " sets no vertex shader");
      return false;
    }
    if (DxbcProgramType(vs.p, vs.n) != 1) {
      err = std::string(tech) + ": pass vertex shader slot holds a non-VS blob";
      return false;
    }
    out.push_back(vs);
  }
  if (out.empty()) {
    err = std::string(tech) + " has no passes";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Shadow texture skip (shadow_tex.h): the resources a shadow technique reads,
// from our unmodified (a) compile. DCS's live effects are optimized (no
// bytecode left to reflect), so the read mask is built from (a), which
// compiles the same source with the same key and defines.
// ---------------------------------------------------------------------------

struct TechReads {
  std::string name, why;  // why empty = analysed
  bool ok = false;
  uint32_t passes = 0, shaders = 0;
  std::vector<std::string> bound;  // RDEF binding names of every stage of every pass, sorted, unique
};

// Every resource bound by any shader of any pass of the technique (RDEF of
// each blob, the list FX11 builds its per-shader SRV dependencies from).
// Fails on anything that could hide a shader: a technique that is missing or
// in two groups, an assignment selected at run time or naming no variable, a
// blob without a program or a readable resource list.
inline bool TechniqueReads(const FxEffect& fx, const std::string& tech, TechReads& out) {
  out = TechReads();
  out.name = tech;
  const FxTechnique* t = nullptr;
  int found = 0;
  for (const FxTechnique& x : fx.techs)
    if (x.name == tech) {
      t = &x;
      ++found;
    }
  if (found != 1) {
    out.why = found ? "technique exists in more than one group" : "technique not in the compiled effect";
    return false;
  }
  if (t->passes.empty()) {
    out.why = "technique has no passes";
    return false;
  }
  const char* names[shadowtex::kMaxBindings];
  for (size_t p = 0; p < t->passes.size(); ++p) {
    const std::string at = "pass " + std::to_string(p) + ": ";
    for (const FxAssign& a : t->passes[p].assigns) {
      if (a.dynamic) {
        out.why = at + "a shader or state is selected at run time";
        return false;
      }
      if (a.unresolved) {
        out.why = at + "an assignment names no variable of the effect";
        return false;
      }
      if (!a.shader.p) continue;  // state assignment or NULL shader
      if (DxbcProgramType(a.shader.p, a.shader.n) < 0) {
        out.why = at + "a shader blob has no program";
        return false;
      }
      const int n = shadowtex::ParseDxbcBindings(a.shader.p, a.shader.n, names, shadowtex::kMaxBindings);
      if (n < 0) {
        out.why = at + "a shader blob has no readable resource list";
        return false;
      }
      ++out.shaders;
      for (int i = 0; i < n; ++i) out.bound.push_back(names[i]);
    }
  }
  std::sort(out.bound.begin(), out.bound.end());
  out.bound.erase(std::unique(out.bound.begin(), out.bound.end()), out.bound.end());
  out.passes = static_cast<uint32_t>(t->passes.size());
  out.ok = true;
  return true;
}

// Both shadow techniques of one key (livePasses: the live effect's pass
// counts, compared) and the names of every variable of the effect (the live
// parameter records must all be among them).
inline void AnalyseShadowReads(const FxEffect& fx, const char* const techs[2], const uint32_t livePasses[2],
                               std::vector<TechReads>& reads, std::vector<std::string>& vars);

// Every variable name of the effect (object, numeric, constant buffer,
// interface), sorted and unique: the live parameter records must be among them.
inline void EffectVarNames(const FxEffect& fx, std::vector<std::string>& vars) {
  vars.clear();
  for (const FxObjectVar& v : fx.vars) vars.push_back(v.name);
  for (const std::string& n : fx.otherNames) vars.push_back(n);
  std::sort(vars.begin(), vars.end());
  vars.erase(std::unique(vars.begin(), vars.end()), vars.end());
}

inline void AnalyseShadowReads(const FxEffect& fx, const char* const techs[2], const uint32_t livePasses[2],
                               std::vector<TechReads>& reads, std::vector<std::string>& vars) {
  reads.clear();
  EffectVarNames(fx, vars);
  for (int t = 0; t < 2; ++t) {
    bool dup = false;
    for (const TechReads& x : reads) dup |= x.name == techs[t];
    if (dup) continue;
    TechReads tr;
    if (TechniqueReads(fx, techs[t], tr) && tr.passes != livePasses[t]) {
      tr.ok = false;
      tr.why = "pass count differs from DCS's live effect";
    }
    reads.push_back(std::move(tr));
  }
}
