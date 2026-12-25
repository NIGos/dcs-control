// G-buffer keys (normal*, normal_cockpit*): compiled and logged
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// G-buffer keys (R13 stage 1): normal* / normal_cockpit*, every pass
// ---------------------------------------------------------------------------

// The main-pass techniques of def_material.fx and its includers
// (def_material_techniques.hlsl: TECH_NAME_GEN(normal|normal_cockpit,
// _cf|_cf_db)). Every pass of them sets model_vs_c.
inline bool IsGbTechnique(const char* name) {
  for (const char* b : {"normal", "normal_cockpit"})
    for (const char* p : {"", "_cf", "_cf_db"})
      if (std::string(name) == std::string(b) + p) return true;
  return false;
}

inline const FxTechnique* FindTechnique(const FxEffect& fx, const std::string& name) {
  const FxTechnique* t = nullptr;
  for (const FxTechnique& x : fx.techs)
    if (x.name == name) {
      if (t) return nullptr;  // ambiguous (TechniqueVs reports it)
      t = &x;
    }
  return t;
}

// def_uniforms bind point of one shader blob (-1 if it binds none).
inline int MaterialCbSlot(const Compiler& c, const FxBlob& b) {
  ID3D11ShaderReflection* r = nullptr;
  if (FAILED(c.reflect(b.p, b.n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&r))) || !r) return -1;
  D3D11_SHADER_INPUT_BIND_DESC bd = {};
  const int slot = SUCCEEDED(r->GetResourceBindingDescByName(kMaterialCb, &bd)) && bd.Type == D3D_SIT_CBUFFER
                       ? static_cast<int>(bd.BindPoint)
                       : -1;
  r->Release();
  return slot;
}

// Compiles (a) and the G-buffer (b) for one snapshot's key, runs checks 1-4
// on every pass VS and the reflection gate on every pass (worker thread).
void CompileGbKey(const Snapshot& s, KeyResult& r) {
  r.kind = kKindGb;
  SourceKey k;
  k.path = s.path;
  k.key = s.key;
  r.key = s.key;
  r.path = s.path;
  for (uint32_t i = 0; i < s.defineCount; ++i)
    k.defines.push_back({s.defines[i].name, s.defines[i].value, s.defines[i].keyValue != 0});
  r.defines = k.defines.size();
  if (BuildKey(k.path, k.defines) != k.key) {
    r.why = "defines at +0x98 do not reproduce the key at +0x78";
    return;
  }
  for (int t = 0; t < 2; ++t)
    if (s.passes[t] && !IsGbTechnique(s.techName[t])) {
      r.why = std::string("technique ") + s.techName[t] + " is not a normal* / normal_cockpit* technique";
      return;
    }
  std::vector<uint8_t> fxA, fxB;
  std::string err;
  if (!CompileEffect(g_compiler, g_root, k, false, kVarRef, fxA, err, &r.msA)) {
    r.why = "(a) " + err;
    return;
  }
  if (g_stop.load()) return;
  if (!CompileEffect(g_compiler, g_root, k, true, kVarModel, fxB, err, &r.msB)) {
    r.why = "(b) " + err;
    return;
  }
  FxEffect ea, eb;
  if (!ParseFx5(fxA.data(), fxA.size(), ea, err) || !ParseFx5(fxB.data(), fxB.size(), eb, err)) {
    r.why = "effect parse: " + err;
    return;
  }
  // (a)'s variable names, for the G1 counter's record check (as the shadow keys).
  EffectVarNames(ea, r.fxVars);
  // Checks 1-4 once per distinct (a, b) VS blob pair (all passes share model_vs_c).
  std::vector<std::pair<const uint8_t*, int>> checked;
  for (int t = 0; t < 2; ++t) {
    if (!s.passes[t]) continue;
    bool dup = false;
    for (const TechVs& x : r.techs) dup |= x.name == s.techName[t];
    if (dup) continue;
    std::vector<FxBlob> va, vb;
    if (!TechniqueVs(ea, s.techName[t], va, err) || !TechniqueVs(eb, s.techName[t], vb, err)) {
      r.why = err;
      return;
    }
    const FxTechnique* ta = FindTechnique(ea, s.techName[t]);
    if (!ta || va.size() != vb.size() || va.size() != s.passes[t] || ta->passes.size() != va.size()) {
      r.why = std::string(s.techName[t]) + ": pass count differs from DCS's live effect";
      return;
    }
    TechVs tv;
    tv.name = s.techName[t];
    for (size_t p = 0; p < vb.size(); ++p) {
      int idx = -1;
      for (const auto& c : checked)
        if (c.first == va[p].p && r.vs[c.second].bytecode.size() == vb[p].n &&
            memcmp(r.vs[c.second].bytecode.data(), vb[p].p, vb[p].n) == 0)
          idx = c.second;
      if (idx < 0) {
        VariantDiff d;
        DisasmDiff dd;
        std::string detail;
        const char* why = CompareVariants(g_compiler, va[p], vb[p], d, detail);
        const int slot = why ? -1 : MaterialCbSlot(g_compiler, va[p]);
        if (!why && slot < 0) why = "def_uniforms is not bound in the VS";
        if (!why) why = CompareDisasm(g_compiler, va[p], vb[p], d, slot, dd, detail);
        if (why) {
          r.why = std::string(s.techName[t]) + " pass " + std::to_string(p) + ": " + why +
                  (detail.empty() ? "" : " (" + detail + ")");
          return;
        }
        for (size_t i = 0; i < r.vs.size(); ++i)
          if (r.vs[i].bytecode.size() == vb[p].n && memcmp(r.vs[i].bytecode.data(), vb[p].p, vb[p].n) == 0)
            idx = static_cast<int>(i);
        if (idx < 0) {
          PassVs pv;
          pv.bytecode.assign(vb[p].p, vb[p].p + vb[p].n);
          pv.diff = d;
          pv.disasm = dd;
          r.vs.push_back(std::move(pv));
          idx = static_cast<int>(r.vs.size() - 1);
        }
        checked.push_back({va[p].p, idx});
      }
      tv.passVs.push_back(idx);
      PassGate g;
      GatePass(g_compiler, ta->passes[p], g);
      PassReads(ta->passes[p], g);
      tv.gates.push_back(std::move(g));
    }
    r.techs.push_back(std::move(tv));
  }
  if (r.techs.empty()) {
    r.why = "no normal* technique";
    return;
  }
  r.ok = true;
}

// Sorted, de-duplicated, comma-separated.
inline std::string JoinNames(std::vector<std::string> v) {
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
  std::string s;
  for (const std::string& n : v) s += (s.empty() ? "" : ",") + n;
  return s.empty() ? "-" : s;
}

// Gate summary over every pass of a G-buffer key.
struct GbSummary {
  uint32_t passes = 0, analysed = 0, prevUnused = 0, psoVsOnly = 0;
  std::string prevUsedAt, notAnalysed;  // "tech Pn (PS)" lists
  std::vector<std::string> names[kStages];
  uint64_t used[2] = {};
};
inline GbSummary SummarizeGb(const KeyResult& r) {
  GbSummary s;
  for (const TechVs& t : r.techs)
    for (size_t p = 0; p < t.gates.size(); ++p) {
      const PassGate& g = t.gates[p];
      ++s.passes;
      const std::string at = t.name + " P" + std::to_string(p);
      if (!g.ok) {
        if (s.notAnalysed.size() < 200) s.notAnalysed += (s.notAnalysed.empty() ? "" : ", ") + at + ": " + g.why;
        continue;
      }
      ++s.analysed;
      s.prevUnused += g.prevUnused;
      s.psoVsOnly += g.psoVsOnly;
      s.used[0] |= g.used[0];
      s.used[1] |= g.used[1];
      std::string stages;
      for (int st = 0; st < kStages; ++st) {
        for (const std::string& n : g.names[st]) {
          s.names[st].push_back(n);
          if (n == "prevFrameTransform") stages += (stages.empty() ? "" : "+") + std::string(kStageName[st]);
        }
      }
      if (!stages.empty() && s.prevUsedAt.size() < 200)
        s.prevUsedAt += (s.prevUsedAt.empty() ? "" : ", ") + at + " (" + stages + ")";
    }
  return s;
}

// "a N ms, b M ms", or "cached" for a result loaded from the disk cache.
inline std::string Timing(const KeyResult& r) {
  if (r.cached) return "cached";
  char b[64];
  snprintf(b, sizeof(b), "a %.0f ms, b %.0f ms", r.msA, r.msB);
  return b;
}

void LogGbResult(KeyResult& r, uint32_t index) {
  char key[260];
  snprintf(key, sizeof(key), "%s", r.key.c_str());
  if (r.key.size() >= sizeof(key)) memcpy(key + sizeof(key) - 4, "...", 4);
  char b[1024];
  if (!r.ok) {
    snprintf(b, sizeof(b), "gbuffer inst: [%u] %s (%zu defines): FAILED, %s; %s; key %s", index, r.path.c_str(),
             r.defines, r.why.c_str(), Timing(r).c_str(), key);
    r.line = b;
    Log("%s", b);
    return;
  }
  std::string techs;
  for (const TechVs& t : r.techs)
    techs += (techs.empty() ? "" : ", ") + t.name + " " + std::to_string(t.passVs.size()) + " passes";
  const VariantDiff& d = r.vs[0].diff;
  const DisasmDiff& dd = r.vs[0].disasm;
  uint32_t created = 0;
  for (const PassVs& p : r.vs) created += p.vs != nullptr;
  const GbSummary g = SummarizeGb(r);
  std::string line;
  snprintf(b, sizeof(b),
           "gbuffer inst: [%u] %s (%zu defines): OK, %s; %s; %zu VS (%u created), VS %u->%u instr, "
           "%u->%u temps, +SV_InstanceID v%u, %s %u B posStructOffset->qvPsoBase @0x%x, +qvInstOffsets t127, "
           "dataflow: %u output components identical, (b) adds %s; ",
           index, r.path.c_str(), r.defines, Timing(r).c_str(), techs.c_str(), r.vs.size(), created, dd.instrA, dd.instrB,
           d.tempsA, d.tempsB, d.iidRegister, d.cbName.c_str(), d.cbSize, d.cbOffset, dd.outputs, dd.extra.c_str());
  line = b;
  snprintf(b, sizeof(b),
           "gate: prevFrameTransform (CB +0x20..+0x5f) read in %u of %u passes, any stage -> %s%s%s; "
           "posStructOffset VS-only in %u/%u%s%s; ",
           g.analysed - g.prevUnused, g.passes,
           g.prevUnused == g.passes ? "UNUSED, not part of the batching key" : "USED or not analysed, key on it",
           g.prevUsedAt.empty() ? "" : ": ", g.prevUsedAt.c_str(), g.psoVsOnly, g.passes,
           g.notAnalysed.empty() ? "" : "; not analysed: ", g.notAnalysed.c_str());
  line += b;
  line += "def_uniforms USED: VS " + JoinNames(g.names[1]) + "; PS " + JoinNames(g.names[0]);
  for (int st = 2; st < kStages; ++st)
    if (!g.names[st].empty()) line += std::string("; ") + kStageName[st] + " " + JoinNames(g.names[st]);
  line += std::string("; key ") + key;
  r.line = line;
  Log("%s", line.c_str());
}

// Shadow keys: what the texture skip learned from (a), for the key's log line.
inline std::string ReadsSummary(const KeyResult& r) {
  if (r.reads.empty()) return "; texture reads: not analysed";
  std::string s = "; texture reads:";
  for (const TechReads& t : r.reads) {
    s += " " + t.name + " ";
    if (!t.ok) {
      s += "NOT USABLE (" + t.why + ")";
      continue;
    }
    std::string names;
    for (const std::string& n : t.bound) names += (names.empty() ? "" : ",") + n;
    if (names.size() > 160) names = names.substr(0, 157) + "...";
    s += std::to_string(t.bound.size()) + " bound [" + names + "]";
  }
  s += ", " + std::to_string(r.fxVars.size()) + " variables";
  return s;
}

void LogResult(KeyResult& r, uint32_t index) {
  if (r.kind == kKindGb) {
    r.index = index;
    LogGbResult(r, index);
    return;
  }
  r.index = index;
  char line[1024];
  char key[260];
  snprintf(key, sizeof(key), "%s", r.key.c_str());
  if (r.key.size() >= sizeof(key)) memcpy(key + sizeof(key) - 4, "...", 4);
  if (!r.ok) {
    snprintf(line, sizeof(line), "shadow inst: [%u] %s (%zu defines): FAILED, %s; %s; key %s", index,
             r.path.c_str(), r.defines, r.why.c_str(), Timing(r).c_str(), key);
    r.line = line + ReadsSummary(r);
    Log("%s", r.line.c_str());
    return;
  }
  std::string techs;
  for (const TechVs& t : r.techs) {
    char b[96];
    snprintf(b, sizeof(b), "%s%s %zu pass%s", techs.empty() ? "" : ", ", t.name.c_str(), t.passVs.size(),
             t.passVs.size() == 1 ? "" : "es");
    techs += b;
  }
  const VariantDiff& d = r.vs[0].diff;
  uint32_t created = 0;
  for (const PassVs& p : r.vs) created += p.vs != nullptr;
  snprintf(line, sizeof(line),
           "shadow inst: [%u] %s (%zu defines): OK, %s; %s; %zu VS (%u created), VS %u->%u instr, "
           "%u->%u temps, +SV_InstanceID v%u, %s %u B posStructOffset->qvPsoBase @0x%x, +qvInstOffsets t127; key %s",
           index, r.path.c_str(), r.defines, Timing(r).c_str(), techs.c_str(), r.vs.size(), created, d.instrA, d.instrB,
           d.tempsA, d.tempsB, d.iidRegister, d.cbName.c_str(), d.cbSize, d.cbOffset, key);
  r.line = line + ReadsSummary(r);
  Log("%s", r.line.c_str());
}
