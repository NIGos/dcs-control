// [Color] StarSize, the worker's part (star_size.h): DCS's installed Star.fx compiled in memory, stock and patched; DCS's
// geometry shader taken as gsStar only when it gives our stock build's output bit for bit on synthetic stars (it may be
// created before this module loads, so its bytes are not known); the log. DCS's files are only read.
// Included after early_shaders.h (TreeInclude, ShaderRoot).
#pragma once

namespace starsz {

struct Build {
  std::vector<uint8_t> vs, ps, gs, gsAngle;  // DCS's stages (stock), our geometry shader
  std::string why;                           // empty: built
  // from our stock geometry shader's reflection
  UINT globals = 0, perFrame = 0, perView = 0;  // buffer sizes ($Globals b0, cPerFrame b6, cPerView b7)
  struct {
    UINT matWorld, uScale, pixelSize, modelTime, earthRadius, atmTop, viewProj, proj, origin, cameraPos;
  } off{};
};

inline bool CompileStar(const std::string& text, const std::wstring& root, const char* entry, const char* target,
                        std::vector<uint8_t>* out, std::string* err) {
  if (!chainfast::LoadCompiler()) {
    *err = "d3dcompiler_47.dll not available";
    return false;
  }
  eshd::TreeInclude inc;
  inc.root = root;
  inc.mainDir.clear();
  const D3D_SHADER_MACRO defs[] = {{"DIRECTX11", "true"}, {"USE_DCS_DEFERRED", "1"}, {nullptr, nullptr}};
  ID3DBlob *code = nullptr, *e = nullptr;
  const HRESULT hr = chainfast::g_compile(text.data(), text.size(), "Star.fx", defs, &inc, entry, target, 0, 0, &code, &e);
  const bool ok = SUCCEEDED(hr) && code;
  if (ok) {
    const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
    out->assign(p, p + code->GetBufferSize());
  } else {
    *err = e ? std::string(static_cast<const char*>(e->GetBufferPointer()), e->GetBufferSize()) : "D3DCompile failed";
    for (char& ch : *err)
      if (ch == '\n' || ch == '\r') ch = ' ';
  }
  if (e) e->Release();
  if (code) code->Release();
  return ok;
}

// The buffers and offsets the hook copies by (star_size.h kProjOff, kPixelSizeOff) and the identity job fills.
inline bool ReflectStar(Build* b) {
  using ReflectFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, REFIID, void**);
  const HMODULE m = GetModuleHandleW(L"d3dcompiler_47.dll");
  const auto fn = m ? reinterpret_cast<ReflectFn>(GetProcAddress(m, "D3DReflect")) : nullptr;
  ID3D11ShaderReflection* r = nullptr;
  if (!fn || FAILED(fn(b->gs.data(), b->gs.size(), __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&r))) || !r) {
    b->why = "no shader reflection";
    return false;
  }
  auto buffer = [&](const char* name, UINT slot, UINT* size) {
    D3D11_SHADER_INPUT_BIND_DESC bd{};
    D3D11_SHADER_BUFFER_DESC sd{};
    if (FAILED(r->GetResourceBindingDescByName(name, &bd)) || bd.BindPoint != slot ||
        FAILED(r->GetConstantBufferByName(name)->GetDesc(&sd)))
      return false;
    *size = (sd.Size + 15) & ~15u;
    return true;
  };
  auto var = [&](const char* cb, const char* name, UINT* at) {
    D3D11_SHADER_VARIABLE_DESC vd{};
    if (FAILED(r->GetConstantBufferByName(cb)->GetVariableByName(name)->GetDesc(&vd))) return false;
    *at = vd.StartOffset;
    return true;
  };
  auto& o = b->off;
  const bool ok = buffer("$Globals", 0, &b->globals) && buffer("cPerFrame", 6, &b->perFrame) &&
                  buffer("cPerView", 7, &b->perView) && var("$Globals", "matWorld", &o.matWorld) &&
                  var("$Globals", "uScale", &o.uScale) && var("$Globals", "pixelSize", &o.pixelSize) &&
                  var("cPerFrame", "gModelTime", &o.modelTime) && var("cPerFrame", "gEarthRadius", &o.earthRadius) &&
                  var("cPerFrame", "gAtmTopRadius", &o.atmTop) && var("cPerView", "gViewProj", &o.viewProj) &&
                  var("cPerView", "gProj", &o.proj) && var("cPerView", "gOrigin", &o.origin) &&
                  var("cPerView", "gCameraPos", &o.cameraPos);
  r->Release();
  if (!ok || o.proj != kProjOff || o.pixelSize != kPixelSizeOff) {
    b->why = "the effect's constants are not laid out as expected";
    return false;
  }
  return true;
}

inline bool BuildStar(const std::string& src, const std::wstring& root, Build* b) {
  std::string patched, why;
  if (!PatchStarSource(src, &patched, &why)) {
    b->why = "Star.fx is not the expected text (" + why + ")";
    return false;
  }
  std::string err;
  if (!CompileStar(src, root, "vsStar", "vs_4_0", &b->vs, &err) || !CompileStar(src, root, "psStar", "ps_4_0", &b->ps, &err) ||
      !CompileStar(src, root, "gsStar", "gs_4_0", &b->gs, &err) ||
      !CompileStar(patched, root, "gsStar", "gs_4_0", &b->gsAngle, &err)) {
    b->why = "compile failed: " + err.substr(0, 200);
    return false;
  }
  return ReflectStar(b);
}

// --- identity by output -----------------------------------------------------------------------------------------------
constexpr UINT kIdSize = 128, kIdCases = 4, kIdStars = 48;
struct StarVertex {
  float pos[3];
  float mag, tint;
};
struct IdCase {
  std::vector<StarVertex> v;
  std::vector<uint8_t> globals, perFrame, perView;
};
inline void Put(std::vector<uint8_t>& b, UINT at, std::initializer_list<float> f) {
  for (float x : f) memcpy(b.data() + at, &x, 4), at += 4;
}
struct Rand {  // xorshift: the same stars every time
  uint32_t s;
  uint32_t operator()() {
    s ^= s << 13, s ^= s >> 17, s ^= s << 5;
    return s;
  }
};
inline IdCase MakeIdCase(const Build& b, uint32_t seed) {
  Rand g{seed};
  auto u = [&](float lo, float hi) { return lo + (hi - lo) * static_cast<float>(g() >> 8) / 16777216.0f; };
  IdCase k;
  auto fill = [&](std::vector<uint8_t>& v, UINT n) {
    v.resize(n);
    for (UINT i = 0; i + 4 <= n; i += 4) Put(v, i, {u(0.1f, 2.0f)});
  };
  fill(k.globals, b.globals), fill(k.perFrame, b.perFrame), fill(k.perView, b.perView);
  const float a = u(-0.3f, 0.3f), ca = cosf(a), sa = sinf(a);
  // Row vectors, matrices stored by columns (HLSL's default): a turn about z, then a plain perspective, w = z.
  Put(k.globals, b.off.matWorld, {ca, -sa, 0, 0, sa, ca, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
  Put(k.globals, b.off.uScale, {u(0.5f, 1.5f), u(0.8f, 1.3f) / kIdSize, u(0.8f, 1.3f) / kIdSize});
  const float px = u(0.8f, 1.4f), py = u(0.8f, 1.4f), ox = u(-0.2f, 0.2f), oy = u(-0.2f, 0.2f);
  const std::initializer_list<float> proj = {px, 0, ox, 0, 0, py, oy, 0, 0, 0, 0.5f, 0.1f, 0, 0, 1, 0};
  Put(k.perView, b.off.viewProj, proj);
  Put(k.perView, b.off.proj, proj);
  Put(k.perView, b.off.origin, {0, u(0, 3000), 0});
  Put(k.perView, b.off.cameraPos, {u(-0.1f, 0.1f), u(-0.1f, 0.1f), u(-0.1f, 0.1f)});
  Put(k.perFrame, b.off.modelTime, {u(0, 500)});
  Put(k.perFrame, b.off.earthRadius, {6371.0f});
  Put(k.perFrame, b.off.atmTop, {6471.0f});
  for (UINT i = 0; i < kIdStars; ++i)
    k.v.push_back({{u(-90, 90), u(-10, 90), u(60, 110)}, u(0, 1), u(0, 1)});  // some below the horizon, some outside
  return k;
}

struct IdJob {
  ID3D11GeometryShader* gs = nullptr;  // AddRef'd: the one asked about
  ID3D11CommandList* cl = nullptr;
  ID3D11Texture2D* stage = nullptr;    // kIdCases wide, 2 high: ours above, the asked one below
  std::vector<uint32_t> data;
  std::atomic<int> state{1};           // 1 recorded, 2 executed, 3 read back, -1 failed
  ULONGLONG at = 0;
  void Release() {
    if (cl) cl->Release(), cl = nullptr;
    if (stage) stage->Release(), stage = nullptr;
  }
};
inline std::atomic<IdJob*> g_job{nullptr};

inline bool RecordJob(ID3D11Device* d, const Build& b, ID3D11GeometryShader* ask, IdJob* j) {
  std::vector<IUnknown*> own;
  auto keep = [&](auto* p) {
    if (p) own.push_back(p);
    return p != nullptr;
  };
  ID3D11DeviceContext* dc = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* ours = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Texture2D *rt[2] = {}, *tr = nullptr;  // ours, the asked one: the same viewport, as the last bits depend on it
  ID3D11RenderTargetView* rtv[2] = {};
  ID3D11ShaderResourceView* trv = nullptr;
  ID3D11SamplerState* smp = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  const D3D11_INPUT_ELEMENT_DESC el[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                         {"COLOR", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  D3D11_TEXTURE2D_DESC td{kIdSize * kIdCases, kIdSize, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                          D3D11_BIND_RENDER_TARGET};
  D3D11_TEXTURE2D_DESC sd = td;
  sd.Height = kIdSize * 2, sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  std::vector<float> noise(32 * 16 * 4);  // the transmittance table's stand-in
  Rand g{77};
  for (float& f : noise) f = 0.2f + 0.8f * static_cast<float>(g() >> 8) / 16777216.0f;
  const D3D11_TEXTURE2D_DESC nd{32, 16, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
  const D3D11_SUBRESOURCE_DATA ni{noise.data(), 32 * 16, 0};
  D3D11_SAMPLER_DESC pd{D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
  pd.MaxLOD = D3D11_FLOAT32_MAX, pd.ComparisonFunc = D3D11_COMPARISON_NEVER, pd.MaxAnisotropy = 1;
  D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE};
  rd.DepthClipEnable = TRUE;
  bool ok = SUCCEEDED(d->CreateDeferredContext(0, &dc)) && keep(dc) &&
            SUCCEEDED(d->CreateVertexShader(b.vs.data(), b.vs.size(), nullptr, &vs)) && keep(vs) &&
            SUCCEEDED(d->CreatePixelShader(b.ps.data(), b.ps.size(), nullptr, &ps)) && keep(ps) &&
            SUCCEEDED(d->CreateGeometryShader(b.gs.data(), b.gs.size(), nullptr, &ours)) && keep(ours) &&
            SUCCEEDED(d->CreateInputLayout(el, 2, b.vs.data(), b.vs.size(), &il)) && keep(il) &&
            SUCCEEDED(d->CreateTexture2D(&td, nullptr, &rt[0])) && keep(rt[0]) &&
            SUCCEEDED(d->CreateTexture2D(&td, nullptr, &rt[1])) && keep(rt[1]) &&
            SUCCEEDED(d->CreateRenderTargetView(rt[0], nullptr, &rtv[0])) && keep(rtv[0]) &&
            SUCCEEDED(d->CreateRenderTargetView(rt[1], nullptr, &rtv[1])) && keep(rtv[1]) &&
            SUCCEEDED(d->CreateTexture2D(&nd, &ni, &tr)) && keep(tr) &&
            SUCCEEDED(d->CreateShaderResourceView(tr, nullptr, &trv)) && keep(trv) &&
            SUCCEEDED(d->CreateSamplerState(&pd, &smp)) && keep(smp) && SUCCEEDED(d->CreateRasterizerState(&rd, &rs)) && keep(rs) &&
            SUCCEEDED(d->CreateTexture2D(&sd, nullptr, &j->stage));
  if (ok) {
    const float zero[4] = {};
    for (auto* v : rtv) dc->ClearRenderTargetView(v, zero);
    dc->RSSetState(rs);
    dc->IASetInputLayout(il);
    dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    dc->VSSetShader(vs, nullptr, 0);
    dc->PSSetShader(ps, nullptr, 0);
    ID3D11SamplerState* smps[16];
    for (auto*& s : smps) s = smp;
    dc->GSSetSamplers(0, 16, smps);
    dc->GSSetShaderResources(125, 1, &trv);
  }
  for (UINT i = 0; i < kIdCases && ok; ++i) {
    const IdCase k = MakeIdCase(b, 0x57A2 + i);
    auto buf = [&](const void* p, size_t n, UINT bind) {
      const D3D11_BUFFER_DESC bd{static_cast<UINT>(n), D3D11_USAGE_DEFAULT, bind};
      const D3D11_SUBRESOURCE_DATA in{p};
      ID3D11Buffer* x = nullptr;
      ok = SUCCEEDED(d->CreateBuffer(&bd, &in, &x)) && keep(x) && ok;
      return x;
    };
    ID3D11Buffer* vb = buf(k.v.data(), k.v.size() * sizeof(StarVertex), D3D11_BIND_VERTEX_BUFFER);
    ID3D11Buffer* cb[3] = {buf(k.globals.data(), k.globals.size(), D3D11_BIND_CONSTANT_BUFFER),
                           buf(k.perFrame.data(), k.perFrame.size(), D3D11_BIND_CONSTANT_BUFFER),
                           buf(k.perView.data(), k.perView.size(), D3D11_BIND_CONSTANT_BUFFER)};
    if (!ok) break;
    const UINT stride = sizeof(StarVertex), off = 0;
    dc->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    dc->GSSetConstantBuffers(0, 1, &cb[0]), dc->GSSetConstantBuffers(6, 2, &cb[1]);
    dc->PSSetConstantBuffers(0, 1, &cb[0]);
    for (int half = 0; half < 2; ++half) {
      const D3D11_VIEWPORT vp{static_cast<float>(i * kIdSize), 0, kIdSize, kIdSize, 0, 1};
      dc->OMSetRenderTargets(1, &rtv[half], nullptr);
      dc->RSSetViewports(1, &vp);
      dc->GSSetShader(half ? ask : ours, nullptr, 0);
      dc->Draw(kIdStars, 0);
    }
  }
  if (ok) {
    for (UINT half = 0; half < 2; ++half) dc->CopySubresourceRegion(j->stage, 0, 0, half * kIdSize, 0, rt[half], 0, nullptr);
    dc->ClearState();
    ok = SUCCEEDED(dc->FinishCommandList(FALSE, &j->cl)) && j->cl;
  }
  for (size_t i = own.size(); i-- > 0;) own[i]->Release();  // the command list keeps what it uses
  if (!ok) j->Release();
  return ok;
}
// Render thread, at a pass begin with no arm of ours in the table: execute, then read back without waiting.
inline void JobStep(ID3D11DeviceContext* c) {
  IdJob* j = g_job.load(std::memory_order_acquire);
  if (!j) return;
  const int st = j->state.load(std::memory_order_acquire);
  if (st == 1) {
    c->ExecuteCommandList(j->cl, TRUE);  // TRUE: DCS's state is put back
    j->state.store(2, std::memory_order_release);
  } else if (st == 2) {
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(j->stage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
    if (SUCCEEDED(hr)) {
      const size_t row = kIdSize * kIdCases * 4;
      j->data.resize(row * kIdSize * 2);
      for (UINT y = 0; y < kIdSize * 2; ++y)
        memcpy(&j->data[row * y], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, row * 4);
      c->Unmap(j->stage, 0);
    }
    j->state.store(SUCCEEDED(hr) ? 3 : -1, std::memory_order_release);
  }
}
// 1 the same picture, 0 another one, -1 our own build drew too little to tell.
inline int JobVerdict(const std::vector<uint32_t>& d) {
  const size_t half = static_cast<size_t>(kIdSize) * kIdCases * kIdSize * 4;
  if (d.size() != half * 2) return -1;
  size_t lit = 0;
  for (size_t i = 0; i < half; i += 4) lit += (d[i] & 0x7fffffffu) != 0 && (d[i] & 0x7f800000u) != 0x7f800000u;
  if (lit < 200) return -1;
  return memcmp(d.data(), d.data() + half, half * 4) == 0 ? 1 : 0;
}

// --- worker, every second ---------------------------------------------------------------------------------------------
inline Build g_build;
inline int g_buildState = 0;  // 0 not tried, 1 ready, -1 refused
inline int g_rejected = 0;

inline void Refuse(const std::string& why) {
  g_buildState = -1;
  Log("stars: [Color] StarSize stays off, DCS's stars are drawn stock: %s", why.c_str());
}
// The geometry shader draws seen, by pass: "TransparentPass DrawIndexed topology 1 b0 160 B x 12; ...".
inline std::string NotesText() {
  static const char* const kinds[] = {"Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto", "DrawIndexedInstancedIndirect", "DrawInstancedIndirect"};
  std::lock_guard<std::mutex> lock(g_candMu);
  std::string s;
  for (int i = 0; i < g_nNotes; ++i) {
    const GsNote& x = g_notes[i];
    char b[160];
    snprintf(b, sizeof(b), "%s%s %s topology %d b0 %u B x %llu", i ? "; " : "", x.pass, x.kind >= 0 && x.kind < 7 ? kinds[x.kind] : "?", x.topo, x.b0,
             static_cast<unsigned long long>(x.n));
    s += b;
  }
  return s.empty() ? "none" : s;
}
inline void Tick(bool want) {
  static bool last = false;
  if (want != last) {
    Log("stars: [Color] StarSize=%d%s", want ? 1 : 0, want ? " (one angular size in every view, with Quad Views)" : "");
    last = want;
  }
  g_want.store(want, std::memory_order_relaxed);
  static bool faultLogged = false;
  if (g_fault.load() && !faultLogged) {
    faultLogged = true;
    Log("stars: a fault in our part of the star draw: off for this session, DCS's stars are drawn stock");
  }
  if (IdJob* j = g_job.load()) {  // also with the key off: a job under way ends
    const int st = j->state.load(std::memory_order_acquire);
    if (st == 3 || st == -1) {
      g_job = nullptr;
      const int v = st == 3 ? JobVerdict(j->data) : -1;
      if (v == 1 && g_nIdent.load() < kMaxIdent) {
        const int n = g_nIdent.load();
        g_ident[n] = j->gs;  // the reference goes with it
        g_nIdent.store(n + 1, std::memory_order_release);
        Log("stars: DCS's geometry shader %p gives our build of gsStar's output bit for bit: taken; geometry shader draws seen: %s", static_cast<void*>(j->gs),
            NotesText().c_str());
      } else {
        ++g_rejected;
        Log("stars: geometry shader %p is not gsStar as we build it (%s): left stock", static_cast<void*>(j->gs),
            v == 0 ? "other output" : "no usable output");
        j->gs->Release();
      }
      j->Release();
      delete j;
    }
  }
  static bool holdSaid = false;
  if (const bool h = g_hold.load(); h != holdSaid) {
    holdSaid = h;
    Log(h ? "stars: the two eyes' star draws differ: DCS's own stars in every view until they match again (frames that differed %llu)"
          : "stars: the two eyes' star draws match again: by angle in every view (frames that differed %llu)",
        static_cast<unsigned long long>(g_uneven.load()));
  }
  if (!want || g_fault.load()) return;
  ID3D11Device* dev = g_devSeen.load(std::memory_order_acquire);
  if (!dev) return;
  if (g_buildState == 0) {
    const std::wstring root = eshd::ShaderRoot();
    std::string src;
    if (!eshd::TreeInclude::ReadAll(root + L"Star.fx", &src)) return Refuse("Bazar\\shaders\\Star.fx not readable");
    if (!BuildStar(src, root, &g_build)) return Refuse(g_build.why);
    if (!g_obj.Make(dev, g_build.gsAngle, g_build.globals)) return Refuse("our objects could not be made");
    g_jobStep = &JobStep;
    g_buildState = 1;
    g_ready.store(true, std::memory_order_release);
    Log("stars: DCS's Star.fx compiled with the angular size; smallest half size %.2f px", kMinHalfPx);
  }
  if (g_buildState != 1) return;
  if (!g_job.load()) {
    ID3D11GeometryShader* gs = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_candMu);
      if (!g_cands.empty()) gs = g_cands.back(), g_cands.pop_back();
    }
    if (gs) {
      IdJob* j = new IdJob;
      j->gs = gs;
      if (RecordJob(dev, g_build, gs, j)) {
        g_job.store(j, std::memory_order_release);
      } else {
        Log("stars: identity job for %p not recorded: left stock", static_cast<void*>(gs));
        gs->Release();
        delete j;
      }
    }
  }
  // Not found 3 s after the build: the other passes are looked at too, until the draw is found.
  static ULONGLONG readyAt = 0;
  if (!readyAt) readyAt = GetTickCount64();
  static bool noneLogged = false;
  g_search.store(!g_kinds.load() && GetTickCount64() - readyAt > 3000, std::memory_order_relaxed);
  if (!noneLogged && !g_nIdent.load() && !g_job.load() && GetTickCount64() - readyAt > 20000 && g_passesLooked.load()) {
    noneLogged = true;
    Log("stars: no star draw found yet (%d geometry shaders judged, %llu passes looked at): stock so far; geometry shader draws seen: %s",
        g_rejected, static_cast<unsigned long long>(g_passesLooked.load()), NotesText().c_str());
  }
  static ULONGLONG lineAt = 0;
  static uint64_t lineSum = 0;
  const ULONGLONG now = GetTickCount64();
  const uint64_t s[4] = {g_swapped[0].load(), g_swapped[1].load(), g_swapped[2].load(), g_swapped[3].load()};
  const uint64_t sum = s[0] + s[1] + s[2] + s[3] + g_noRef.load() + g_noArm.load();
  if (sum != lineSum && now - lineAt >= 10000) {
    lineAt = now, lineSum = sum;
    Log("stars: draws by angle so far: periphery %llu / %llu, focus %llu / %llu; stock for want of the focus view's size "
        "%llu; passes not armed %llu; focus sizes copied %llu",
        static_cast<unsigned long long>(s[0]), static_cast<unsigned long long>(s[1]), static_cast<unsigned long long>(s[2]),
        static_cast<unsigned long long>(s[3]), static_cast<unsigned long long>(g_noRef.load()),
        static_cast<unsigned long long>(g_noArm.load()), static_cast<unsigned long long>(g_refCopies.load()));
    const auto n = [](const std::atomic<uint64_t>& x) { return static_cast<unsigned long long>(x.load(std::memory_order_relaxed)); };
    Log("stars: both eyes: frames that differed %llu, fell back to DCS's stars %llu times%s; star draws past our draw hook, by angle all the same: periphery %llu / "
        "%llu, focus %llu / %llu; star passes %llu / %llu, %llu / %llu",
        n(g_uneven), n(g_holds), g_hold.load() ? " (now)" : "", n(g_past[0]), n(g_past[1]), n(g_past[2]), n(g_past[3]), n(g_passes[0]), n(g_passes[1]), n(g_passes[2]),
        n(g_passes[3]));
  }
}
// The payload's stop, after fixation depth's hooks are out and drained.
inline void Shutdown() {
  g_want = false, g_ready = false;
  g_jobStep = nullptr;
  if (IdJob* j = g_job.exchange(nullptr)) {
    j->gs->Release();
    j->Release();
    delete j;
  }
  for (int i = 0; i < g_nIdent.load(); ++i) g_ident[i]->Release(), g_ident[i] = nullptr;
  g_nIdent = 0;
  for (ID3D11GeometryShader* gs : g_cands) gs->Release();
  g_cands.clear();
  for (int i = 0; i < g_nSeen; ++i) g_seen[i]->Release(), g_seen[i] = nullptr;
  g_nSeen = 0;
  g_search = false, g_kinds = 0, g_passAlso[0] = 0, g_nNotes = 0, g_passesLooked = 0;
  g_refValid = false;
  g_tally = Tally{}, g_lastStar = nullptr;
  g_hold = false, g_unevenSum = g_evenRun = 0, g_holdLen = kHoldFrames;
  g_obj.Release();
  memset(g_cbNow, 0, sizeof(g_cbNow));
  if (ID3D11Device* d = g_devSeen.exchange(nullptr)) d->Release();
  g_buildState = 0;
}

}  // namespace starsz
