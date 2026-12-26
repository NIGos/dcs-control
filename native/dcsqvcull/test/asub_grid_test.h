// Faster object culling (ChainFast 2): addsubobjects with a GPU-sized grid (src/asub_grid.h, [ChainFast] AsubGpuGrid).
// The pure parts (live grid X, binding signature, canonical comparison, integer facts, window line, keys, status).
// On WARP, a transcription of addsubobjects (same bindings, same early exits and atomics) run with the
// stock grid and with the live grid (our arguments kernel + DispatchIndirect) on many parent counts: the same output
// set every time; DCS's own e24f7d0a too when QV_ASUB_DXBC names its .dxbc; then the hook path on a WARP "DCS" device:
// identification by output (a decoy with the same bindings rejected), the substitution through ShaderFast's Dispatch
// hook, d3d11's entry written back after the bind (a setter re-arms; after the last setter the dispatch is missed and
// counted), the same-frame verify (live and stock control; scratch released after each check; a mission event schedules
// one), a verify FAIL latching the grid off, the parent-count samples, the GPU timing, the shutdown; nothing installed
// with the key and the timing key at 0 (the module default), whatever the verify period.
#pragma once

namespace asubtest {

using namespace asubg;

// CPU outputs of a run in "stock order" (parents in order, levels in order), for the pure tests.
Outputs CpuRun(const Synth& s, uint32_t P, uint32_t y) {
  Outputs o;
  o.preS2 = 3;
  o.preCnt = s.m0;
  const uint32_t n = P < s.cap ? P : s.cap;
  uint32_t m = s.m0;
  for (uint32_t p = 0; p < n; ++p) {
    const uint32_t* pr = &s.par[p * 16];
    const uint32_t ob = pr[0] & 0xffffffu, cnt = s.obj[ob * 16 + 10], start = s.obj[ob * 16 + 11];
    const uint32_t pi = ((pr[0] >> 24) << 8) | (pr[1] >> 24);
    for (uint32_t l = 0; l < y && l < cnt; ++l) {
      const uint32_t* sb = &s.sub[(start + l) * 19];
      if (sb[18] != 0 && (pr[15] & 4u) == 0) continue;
      uint32_t idx = kNoMatrix;
      if (pi != kNoMatrix) {
        idx = m++;
        for (int w = 0; w < 16; ++w) o.mats.push_back(s.prev[pi * 16 + w] ^ sb[w]);
      }
      uint32_t r[16];
      for (int w = 0; w < 16; ++w) r[w] = pr[w] ^ sb[w];
      r[0] = ((idx >> 8) << 24) | sb[16];
      r[1] = idx << 24;
      r[12] = pr[12];
      r[15] = pr[15];
      o.ch.insert(o.ch.end(), r, r + 16);
    }
  }
  o.sums[0] = 1;
  o.sums[2] = o.preS2 + static_cast<uint32_t>(o.ch.size() / 16);
  o.cnt = m;
  return o;
}
// The same outputs with the append order of children and matrices permuted (what another stock run may produce).
Outputs Permuted(const Outputs& a, uint64_t seed) {
  Outputs b = a;
  const size_t nc = a.ch.size() / 16, nm = a.mats.size() / 16;
  std::vector<size_t> pc(nc), pm(nm);
  for (size_t i = 0; i < nc; ++i) pc[i] = i;
  for (size_t i = 0; i < nm; ++i) pm[i] = i;
  SynthRng r{seed};
  for (size_t i = nc; i > 1; --i) std::swap(pc[i - 1], pc[r() % i]);
  for (size_t i = nm; i > 1; --i) std::swap(pm[i - 1], pm[r() % i]);
  std::vector<uint32_t> newPos(nm);
  for (size_t k = 0; k < nm; ++k) newPos[pm[k]] = static_cast<uint32_t>(k);  // matrix pm[k] lands at slot k
  for (size_t k = 0; k < nm; ++k)
    for (int w = 0; w < 16; ++w) b.mats[k * 16 + w] = a.mats[pm[k] * 16 + w];
  for (size_t k = 0; k < nc; ++k) {
    const uint32_t* src = &a.ch[pc[k] * 16];
    uint32_t* dst = &b.ch[k * 16];
    for (int w = 0; w < 16; ++w) dst[w] = src[w];
    const uint32_t i16 = MatrixIndex16(src);
    if (i16 != kNoMatrix) {
      const uint32_t idx = a.preCnt + newPos[(i16 - a.preCnt) & 0xffffu];
      dst[0] = (dst[0] & 0x00ffffffu) | ((idx >> 8) << 24);
      dst[1] = (dst[1] & 0x00ffffffu) | (idx << 24);
    }
  }
  return b;
}

void Pure() {
  Check(LiveGroupsX(0, 60000, 469) == 0 && LiveGroupsX(1, 60000, 469) == 1 && LiveGroupsX(128, 60000, 469) == 1 &&
            LiveGroupsX(129, 60000, 469) == 2 && LiveGroupsX(1000, 60000, 469) == 8 &&
            LiveGroupsX(60000, 60000, 469) == 469 && LiveGroupsX(70000, 60000, 469) == 469 &&
            LiveGroupsX(0xffffffffu, 0xffffffffu, 0xffffffffu) == 0x2000000u && LiveGroupsX(5000, 60000, 10) == 10,
        "asub grid: live X = min(ceil(min(parents, parentsBufferSize) / 128), stock X), no overflow");
  BindSig b;
  b.x = 469, b.y = 250, b.z = 1, b.cb0 = true;
  auto st = [](UINT stride) { ViewSig v; v.present = v.buffer = true; v.stride = stride; return v; };
  auto ty = [](DXGI_FORMAT f) { ViewSig v; v.present = v.buffer = true; v.fmt = f; return v; };
  b.srv[0] = st(64), b.srv[1] = st(76), b.srv[2] = st(64), b.srv[3] = ty(DXGI_FORMAT_R32_FLOAT),
  b.srv[4] = ty(DXGI_FORMAT_R32_UINT);
  b.uav[0] = ty(DXGI_FORMAT_R32_UINT), b.uav[1] = st(64), b.uav[2] = st(64), b.uav[3] = st(4);
  int refused = 0, cases = 0;
  auto variant = [&](auto mutate) {
    BindSig v = b;
    mutate(v);
    ++cases;
    refused += !LooksLikeAddSub(v);
  };
  variant([](BindSig& v) { v.z = 2; });
  variant([](BindSig& v) { v.cb0 = false; });
  variant([&](BindSig& v) { v.srv[1] = st(64); });
  variant([&](BindSig& v) { v.srv[3] = ty(DXGI_FORMAT_R32_UINT); });
  variant([](BindSig& v) { v.srv[4].present = false; });
  variant([&](BindSig& v) { v.uav[0] = st(4); });
  variant([&](BindSig& v) { v.uav[3] = st(64); });
  variant([](BindSig& v) { v.uav[2].buffer = false; });
  Check(LooksLikeAddSub(b) && refused == cases,
        "asub grid: the binding signature takes e24f7d0a's exact bindings and refuses each of 8 one-field changes");

  const Synth s = MakeSynth(42, 200, 4, 3000, 6, 300);
  const Outputs a = CpuRun(s, 2500, 6);
  const Outputs p = Permuted(a, 7);
  std::string why;
  const bool permOk = SameOutputs(a, p, &why) && a.ch != p.ch && !a.ch.empty() && !a.mats.empty();
  Outputs bad = p;
  bad.ch[16 * 3 + 5] ^= 1;
  Outputs badM = p;
  badM.mats[16 * 2 + 7] ^= 1;
  Outputs badS = p;
  badS.sums[1] ^= 1;
  Outputs badIdx = p;  // a child names another appended matrix (same multisets otherwise)
  for (size_t k = 0; k + 1 < badIdx.ch.size() / 16; ++k)
    if (MatrixIndex16(&badIdx.ch[k * 16]) != kNoMatrix) {
      badIdx.ch[k * 16 + 1] ^= 1u << 24;
      break;
    }
  Check(permOk && !SameOutputs(a, bad, nullptr) && !SameOutputs(a, badM, nullptr) && !SameOutputs(a, badS, nullptr) &&
            !SameOutputs(a, badIdx, nullptr),
        "asub grid: canonical comparison: a permuted append order (matrix indices renumbered) is the same output; one "
        "changed child word, matrix word, sums word or matrix reference is not");
  const uint32_t pre[8] = {1, 0, 3, 0, 0, 0, 0, 0};
  Outputs miss = a;
  miss.ch.resize(miss.ch.size() - 16);
  miss.sums[2]--;
  Check(IntegerFactsHold(s, 2500, 6, pre, a, &why) && !IntegerFactsHold(s, 2500, 6, pre, miss, nullptr) &&
            !IntegerFactsHold(s, 2600, 6, pre, a, nullptr),
        "asub grid: the integer facts hold for the stock-order CPU run and fail with a child missing or another P");
  Window w;
  w.sec = 5, w.block = 104, w.on = 1, w.timing = 1, w.frames = 100, w.binds = 900, w.seen = 900, w.replaced = 900;
  w.gpuFrames = 90, w.asubMs = 90 * 0.05, w.asubN = 810, w.frameMs = 90 * 9.5, w.frameN = 90, w.gbMs = 90 * 4.0, w.gbN = 360;
  w.verifyOk = 1;
  const std::string line = SummaryLine(w);
  Check(line.find("asub grid: 5.0 s block=104 on=1 timing=1") == 0 && line.find("binds=900 (9.00/f) seen=900 (9.00/f)") !=
            std::string::npos && line.find("replaced=900 (100.0 %)") != std::string::npos &&
            line.find("asub_ms=0.0500 (9.00/f") != std::string::npos && line.find("frame_ms=9.5000") != std::string::npos &&
            line.find("gbuffer_ms=4.0000 (4.00 passes/f)") != std::string::npos &&
            line.find("verify ok=1 fail=0") != std::string::npos,
        "asub grid: the window line carries block, arm, per-frame dispatch counts, replaced share, GPU ms and verify");
  Check(VerifySecFromKey(-3) == 0 && VerifySecFromKey(10) == 10 && VerifySecFromKey(99999) == 3600 &&
            LogSecFromKey(0) == 2 && LogSecFromKey(5) == 5 && LogSecFromKey(99999) == 3600,
        "asub grid: key ranges (verify 0..3600 s, log 2..3600 s)");
  Check(!strcmp(StatusText(true, false, false), "on") && !strcmp(StatusText(false, false, false), "disabled") &&
            !strncmp(StatusText(true, true, false), "off (safety: a fault", 20) &&
            !strncmp(StatusText(false, true, true), "off (safety: an exactness check", 31),
        "asub grid: status line on / disabled / off (safety: fault | exactness check), as the Engine page reads it");
}

// A transcription of addsubobjects for the tests: e24f7d0a's bindings, its two early exits on idx, its exits on the
// level count and on traffic sub-objects, its two atomics and its word layout (matrix index in the top bytes of words 0
// and 1, subobject id in word 0, blend in word 12, options in word 15); the float payload is made up (exact anyway:
// both arms run the same program).
const char kStockLike[] = R"(
cbuffer G : register(b0) { uint parentsBufferSize; uint childsBufferSize; };
struct R16 { uint4 a, b, c, d; };
struct R19 { uint4 a, b, c, d; uint3 e; };
StructuredBuffer<R16> objs : register(t0);
StructuredBuffer<R19> subs : register(t1);
StructuredBuffer<R16> pars : register(t2);
Buffer<float> seeds : register(t3);
Buffer<uint> sumsR : register(t4);
RWBuffer<uint> sums : register(u0);
RWStructuredBuffer<R16> childs : register(u1);
RWStructuredBuffer<R16> prev : register(u2);
RWStructuredBuffer<uint> cnt : register(u3);
[numthreads(128, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 gt : SV_GroupThreadID) {
  uint idx = gid.x * 128 + gt.x;
  if (idx >= parentsBufferSize) return;
  if (idx >= sumsR[1]) return;
  R16 p = pars[idx];
  uint o = p.a.x & 0x00ffffff;
  R16 ob = objs[o];
  if (DECOY == 0 && gid.y >= ob.c.z) return;
  uint opts = p.d.w;
  uint s = ob.c.w + gid.y;
  R19 sb = subs[s];
  if (sb.e.z != 0 && (opts & 4) == 0) return;
  uint pi = ((p.a.x >> 24) << 8) | (p.a.y >> 24);
  uint m = 0xffff;
  if (pi != 0xffff) {
    InterlockedAdd(cnt[0], 1, m);
    R16 q = prev[pi];
    R16 nm;
    nm.a = q.a ^ sb.a; nm.b = q.b ^ sb.b; nm.c = q.c + sb.c; nm.d = q.d ^ p.b;
    prev[m] = nm;
  }
  uint si = (p.d.y & 1023) + s * ((opts & 4) != 0 ? 0 : 1);
  float sd = seeds[si];
  R16 c;
  c.a = uint4(((m >> 8) << 24) | sb.e.x, m << 24, p.a.z ^ sb.a.x, p.a.w + sb.a.y);
  c.b = p.b ^ sb.b;
  c.c = p.c + sb.c;
  c.d = uint4(p.d.x, asuint(sd), sb.d.y, opts);
  uint at;
  InterlockedAdd(sums[2], 1, at);
  childs[at] = c;
}
)";
ID3D11ComputeShader* MakeCs(ID3D11Device* d, const std::string& src, const char* name) {
  std::vector<uint8_t> code;
  std::string err;
  if (!chainfast::Compile(src.c_str(), name, code, &err)) {
    printf("     %s: %s\n", name, err.c_str());
    return nullptr;
  }
  ID3D11ComputeShader* cs = nullptr;
  d->CreateComputeShader(code.data(), code.size(), nullptr, &cs);
  return cs;
}
std::string WithDecoy(int decoy) { return "#define DECOY " + std::to_string(decoy) + "\n" + kStockLike; }

// One run on a plain context: fresh outputs, stock grid or live grid, read back. args: the live X read back too.
bool Run(ID3D11Device* d, Ctx* c, ID3D11ComputeShader* cs, ID3D11ComputeShader* argsCs, Scene& sc, uint32_t P, bool live,
         Outputs& o, uint32_t* liveX) {
  const uint32_t sums[8] = {0, P, 0, 0, 0, 0, 0, 0};
  c->UpdateSubresource(sc.sumsR.b, 0, nullptr, sums, 0, 0);
  RunBufs r;
  GBuf args;
  bool ok = MakeRun(d, sc.s, r) &&
            MakeGBuf(d, 4, 0, DXGI_FORMAT_R32_UINT, nullptr, false, true, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, args);
  const UINT X = (sc.s.cap + kGroupX - 1) / kGroupX;
  const uint32_t gw[4] = {X, sc.s.y, 1, 0};
  ID3D11Buffer* gcb = MakeImmCb(d, gw, 4);
  ok = ok && gcb;
  std::vector<uint32_t> u0, u1, u2, u3, a;
  if (ok) {
    BindStock(c, cs, sc, r);
    if (live)
      LiveArm(c, cs, argsCs, gcb, args.b, args.uav, X, sc.s.y);
    else
      c->Dispatch(X, sc.s.y, 1);
    Unbind(c);
    ok = chainfast::ReadBuf(d, c, r.u0.b, r.u0.bytes, u0) && chainfast::ReadBuf(d, c, r.u3.b, r.u3.bytes, u3) &&
         chainfast::ReadBuf(d, c, r.u1.b, r.u1.bytes, u1) && chainfast::ReadBuf(d, c, r.u2.b, r.u2.bytes, u2) &&
         (!live || chainfast::ReadBuf(d, c, args.b, args.bytes, a));
    ok = ok && ParseRun(u0, u3, u1, u2, kPreS2, sc.s.m0, o);
    if (liveX) *liveX = live && a.size() >= 1 ? a[0] : ~0u;
  }
  RelP(gcb);
  args.Release();
  r.Release();
  return ok;
}
// Stock twice and live once per case: stock/stock and stock/live canonical equality, the stock integer facts, the
// live X read back.
struct Agree {
  int cases = 0, same = 0, facts = 0, stockStock = 0, xRight = 0, nonTrivial = 0;
};
Agree Compare(ID3D11Device* d, Ctx* c, ID3D11ComputeShader* cs, ID3D11ComputeShader* argsCs, Scene& sc,
              const std::vector<uint32_t>& Ps, bool facts) {
  Agree g;
  const uint32_t pre[8] = {11, 22, kPreS2, 33, 44, 55, 66, 77};
  for (uint32_t P : Ps) {
    Outputs s1, s2, v;
    uint32_t x = 0;
    ++g.cases;
    if (!Run(d, c, cs, argsCs, sc, P, false, s1, nullptr) || !Run(d, c, cs, argsCs, sc, P, false, s2, nullptr) ||
        !Run(d, c, cs, argsCs, sc, P, true, v, &x)) {
      printf("     P %u: run failed\n", P);
      continue;
    }
    std::string why;
    const bool same = SameOutputs(s1, v, &why);
    if (!same) printf("     P %u Y %u: live != stock: %s\n", P, sc.s.y, why.c_str());
    g.same += same;
    g.stockStock += SameOutputs(s1, s2, nullptr);
    const bool f = !facts || IntegerFactsHold(sc.s, P, sc.s.y, pre, s1, &why);
    if (!f) printf("     P %u Y %u: stock integer facts: %s\n", P, sc.s.y, why.c_str());
    g.facts += f;
    const UINT X = (sc.s.cap + kGroupX - 1) / kGroupX;
    g.xRight += x == LiveGroupsX(P, sc.s.cap, X);
    g.nonTrivial += !s1.ch.empty();
  }
  return g;
}

// A Dispatch "next" that raises an access violation at its n-th call (the others forward to d3d11's): a fault in the
// middle of our arm (RunLive's arguments kernel, 1st call) or of the check (VerifyEnd's stock re-run, 2nd call).
int g_faultAt = 0, g_nextCalls = 0;
void STDMETHODCALLTYPE FaultingNext(ID3D11DeviceContext* c, UINT x, UINT y, UINT z) {
  if (++g_nextCalls == g_faultAt) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
  reinterpret_cast<sfast::DispFn>(sfast::g_orig)(c, x, y, z);
}

void Warp() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    Check(false, "asub grid: WARP device");
    return;
  }
  std::vector<uint8_t> code;
  std::string err;
  const bool argsOk = chainfast::Compile(kArgsHlsl, "qv_asub_args", code, &err);
  ID3D11ComputeShader* argsCs = nullptr;
  if (argsOk) dev->CreateComputeShader(code.data(), code.size(), nullptr, &argsCs);
  ID3D11ComputeShader* stock = MakeCs(dev, WithDecoy(0), "asub_stock_like");
  ID3D11ComputeShader* decoy = MakeCs(dev, WithDecoy(1), "asub_decoy");
  Check(argsCs && stock && decoy, "asub grid: the arguments kernel and the test transcription compile (cs_5_0)");
  if (!argsCs || !stock || !decoy) {
    Rel(argsCs), Rel(stock), Rel(decoy), ctx->Release(), dev->Release();
    return;
  }
  char what[300];
  // --- the indirect dispatch produces the same output set as the full grid
  struct SceneCase {
    uint64_t seed;
    uint32_t nObj, maxSub, cap, y, m0;
    std::vector<uint32_t> Ps;
  };
  const SceneCase scenes[] = {
      {1, 512, 4, 60000, 8, 300, {0, 1, 127, 128, 129, 1000, 5000, 30000, 60000, 70000}},  // X = 469 (DCS's buffer)
      {2, 64, 5, 1024, 250, 256, {0, 700, 1024, 1500}},                                    // DCS's Y = 250
      {3, 64, 5, 1000, 128, 256, {999, 1000, 1001}},                                       // Y = 128, cap not a multiple of 128
  };
  Agree total;
  for (const SceneCase& k : scenes) {
    Scene sc;
    if (!MakeScene(dev, sc, k.seed, k.nObj, k.maxSub, k.cap, k.y, k.m0)) {
      Check(false, "asub grid: synthetic scene buffers");
      sc.Release();
      continue;
    }
    const Agree g = Compare(dev, ctx, stock, argsCs, sc, k.Ps, true);
    total.cases += g.cases, total.same += g.same, total.facts += g.facts, total.stockStock += g.stockStock;
    total.xRight += g.xRight, total.nonTrivial += g.nonTrivial;
    sc.Release();
  }
  sprintf_s(what, "asub grid on WARP: live grid (arguments kernel + DispatchIndirect) = full grid as sets in %d of %d "
            "cases (X 469 / Y 8, Y 250, Y 128; P 0..70000), stock integer facts %d, stock/stock %d, live X right %d, %d "
            "with children", total.same, total.cases, total.facts, total.stockStock, total.xRight, total.nonTrivial);
  Check(total.cases == 17 && total.same == total.cases && total.facts == total.cases && total.stockStock == total.cases &&
            total.xRight == total.cases && total.nonTrivial >= 10,
        what);
  // --- DCS's own bytecode (optional)
  {
    const wchar_t* path = _wgetenv(L"QV_ASUB_DXBC");
    if (!path || !*path) {
      QvSkip("asub grid: DCS's e24f7d0a (set QV_ASUB_DXBC to the extracted addsubobjects .dxbc)\n");
    } else {
      const std::vector<uint8_t> b = cftest::ReadAll(path);
      ID3D11ComputeShader* real = nullptr;
      if (!b.empty()) dev->CreateComputeShader(b.data(), b.size(), nullptr, &real);
      Agree t;
      for (const SceneCase& k : scenes) {
        Scene sc;
        if (real && MakeScene(dev, sc, k.seed, k.nObj, k.maxSub, k.cap, k.y, k.m0)) {
          const Agree g = Compare(dev, ctx, real, argsCs, sc, k.Ps, true);
          t.cases += g.cases, t.same += g.same, t.facts += g.facts, t.stockStock += g.stockStock, t.xRight += g.xRight;
          t.nonTrivial += g.nonTrivial;
        }
        sc.Release();
      }
      sprintf_s(what, "asub grid on WARP with DCS's e24f7d0a: live grid = full grid as sets in %d of %d cases, integer "
                "facts (the fingerprint's) %d, stock/stock %d, live X right %d", t.same, t.cases, t.facts, t.stockStock,
                t.xRight);
      Check(real && t.cases == 17 && t.same == t.cases && t.facts == t.cases && t.stockStock == t.cases &&
                t.xRight == t.cases && t.nonTrivial >= 10,
            what);
      Rel(real);
    }
  }

  // --- the hook path on a WARP "DCS" device (objects created before the payload)
  ID3D11Device* saveDev = shadowinst::g_device;
  sfilt::Ctx* saveSf = sfilt::g_ctx.load();
  chainfast::Shutdown();
  shadowinst::g_device = dev;
  sfilt::g_ctx = nullptr;
  g_disabled = false;
  g_reopen = false;    // earlier tests' mission events (exports.inc) would hold identification open
  g_resetReq = false;  // ... and drop the first verify's read-backs
  Scene sc;
  bool scOk = MakeScene(dev, sc, 9, 64, 5, 1024, 250, 256);
  const UINT X = (sc.s.cap + kGroupX - 1) / kGroupX;
  auto configure = [&](int on, int timing, int verify, int block) {
    asubg::Configure(on, timing, verify, 5, block);
    sfast::Apply(0);
  };
  // The module default (key and timing key 0): nothing installed, whatever the verify period says.
  asubg::Configure(0, 0, kVerifySecDefault, kLogSecDefault, 0);
  Check(!Wanted() && sfast::g_extDispatch.load() == nullptr && sfast::g_extOnSet.load() == nullptr && !sfast::g_extLive.load() &&
            ptiming::g_asubBoundary.load() == nullptr && g_status.last == "disabled",
        "asub grid: AsubGpuGrid=0 (module default) with the default verify period installs nothing; status disabled");
  for (int i = 0; i < 5; ++i) configure(1, 1, 0, 1);  // the device becomes known, then the arguments kernel
  Check(scOk && sfast::g_live.load() && sfast::g_vt && chainfast::g_ctx == ctx && g_argsCs.load() && g_identOpen.load() &&
            sfast::g_extDispatch.load() == &ExtDispatch && sfast::g_extOnSet.load() == &ExtOnSet && sfast::g_mask.load() == 0,
        "asub grid hook: with [D3D] ShaderFast at 0 the Dispatch hook path is in for [ChainFast] AsubGpuGrid, arguments kernel "
        "on the device, identification open");
  RunBufs rb;
  auto setP = [&](uint32_t P) {
    const uint32_t sums[8] = {0, P, 0, 0, 0, 0, 0, 0};
    ctx->UpdateSubresource(sc.sumsR.b, 0, nullptr, sums, 0, 0);
  };
  auto dispatchVia = [&](ID3D11ComputeShader* cs, uint32_t P) {
    rb.Release();
    MakeRun(dev, sc.s, rb);
    setP(P);
    BindStock(ctx, cs, sc, rb);
    ctx->Dispatch(X, sc.s.y, 1);
    Unbind(ctx);
  };
  auto readOut = [&](Outputs& o) {
    std::vector<uint32_t> u0, u1, u2, u3;
    return chainfast::ReadBuf(dev, ctx, rb.u0.b, rb.u0.bytes, u0) && chainfast::ReadBuf(dev, ctx, rb.u3.b, rb.u3.bytes, u3) &&
           chainfast::ReadBuf(dev, ctx, rb.u1.b, rb.u1.bytes, u1) && chainfast::ReadBuf(dev, ctx, rb.u2.b, rb.u2.bytes, u2) &&
           ParseRun(u0, u3, u1, u2, kPreS2, sc.s.m0, o);
  };
  const uint64_t cand0 = g_candidates.load(), rej0 = g_rejected.load();
  {  // DCS stands still for longer than the test's 20 seconds (a loading step): the shader is tested again
    dispatchVia(stock, 700);
    configure(1, 1, 0, 1);
    FpJob* const j = g_fpJob.load();
    const bool waits = g_status.last.rfind("waiting (", 0) == 0;
    if (j) j->t0 -= 30000;
    configure(1, 1, 0, 1);
    configure(1, 1, 0, 1);
    Check(j && j->cand.cs != stock && g_fpJob.load() && g_fpJob.load() != j && g_fpJob.load()->cand.cs == stock && g_rejected.load() == rej0,
          "asub grid hook: a test not run in 20 s is no verdict: the shader is tested again");
    Check(waits, "asub grid: the status does not say on while DCS's shader is not identified");
  }
  for (int i = 0; i < 400 && (g_nObj.load() < 1 || g_rejected.load() - rej0 < 1); ++i) {
    dispatchVia(decoy, 700);
    dispatchVia(stock, 700);
    for (int k = 0; k < 4; ++k) {
      BetweenPasses(ctx);
      gpttest::WaitGpuIdle(dev, ctx);
    }
    configure(1, 1, 0, 1);
  }
  sprintf_s(what, "asub grid hook: identified by output on the device: the transcription taken, the decoy with the same "
            "bindings rejected (%d objects, %llu candidates, %llu rejected)", g_nObj.load(),
            static_cast<unsigned long long>(g_candidates.load() - cand0),
            static_cast<unsigned long long>(g_rejected.load() - rej0));
  Check(g_nObj.load() == 1 && IndexOf(stock) == 0 && IndexOf(decoy) < 0 && g_candidates.load() - cand0 == 2 &&
            g_rejected.load() - rej0 == 1,
        what);
  configure(1, 1, 0, 2);
  Check(!g_identOpen.load(), "asub grid hook: identification closes once an object is known");
  Check(g_status.last == "on", "asub grid: ... and says on once it is");
  asubg::g_on = false;  // the kill switch off (engine.inc SetEngineOff) and on again within one worker tick
  configure(1, 1, 0, 2);
  Check(asubg::g_on.load(), "asub grid: kill switch off and on within one worker tick: the grid is back on (REVIEW_R1 #11)");
  // ON vs OFF through the hook (a configure change starts a new window: counters are read around each dispatch)
  {
    Outputs on, off;
    const uint64_t r0 = c_replaced.load(), s0 = c_seen.load(), b0 = c_binds.load();
    dispatchVia(stock, 700);
    const bool okOn = readOut(on);
    const bool onCounts = c_replaced.load() - r0 == 1 && c_seen.load() - s0 == 1 && c_binds.load() - b0 == 1;
    configure(0, 1, 0, 3);  // timing keeps the hook on the dispatches: OFF = stock grid through the same hook
    const uint64_t st0 = c_stock.load(), s1 = c_seen.load(), b1 = c_binds.load(), r1 = c_replaced.load();
    dispatchVia(stock, 700);
    const bool okOff = readOut(off);
    const bool offCounts = c_stock.load() - st0 == 1 && c_seen.load() - s1 == 1 && c_binds.load() - b1 == 1 &&
                           c_replaced.load() == r1;
    std::string why;
    const bool same = okOn && okOff && SameOutputs(on, off, &why) && !on.ch.empty();
    sprintf_s(what, "asub grid hook: ON (live grid: bind, seen, replaced %d) and OFF (stock grid through the hook: bind, "
              "seen, stock %d) give the same outputs as sets (%zu children%s%s)", onCounts ? 1 : 0, offCounts ? 1 : 0,
              on.ch.size() / 16, same ? "" : ": ", why.c_str());
    Check(same && onCounts && offCounts, what);
    ID3D11ComputeShader* bnd = nullptr;
    dispatchVia(stock, 10);
    BindStock(ctx, stock, sc, rb);
    ctx->CSGetShader(&bnd, nullptr, nullptr);
    Rel(bnd);
    Unbind(ctx);
    Check(bnd == stock, "asub grid hook: DCS's own object is bound again after the dispatch");
  }
  // d3d11 writes its Dispatch entry back between the bind and the dispatch
  configure(1, 1, 0, 4);
  {
    void** vt = *reinterpret_cast<void***>(ctx);
    const uint64_t r0 = c_replaced.load(), sr0 = c_setterRearms.load();
    setP(700);
    rb.Release();
    MakeRun(dev, sc.s, rb);
    BindStock(ctx, stock, sc, rb);  // the bind re-arms the hook and arms the setters
    d3ds::WriteTablePointer(&vt[sfast::g_slot], sfast::g_orig);  // d3d11's normal entries back (R32 4.5)
    ID3D11UnorderedAccessView* uu[4] = {rb.u0.uav, rb.u1.uav, rb.u2.uav, rb.u3.uav};
    ctx->CSSetUnorderedAccessViews(0, 4, uu, nullptr);  // a setter DCS calls before its dispatch
    ctx->Dispatch(X, sc.s.y, 1);
    Unbind(ctx);
    const bool viaSetter = c_replaced.load() - r0 == 1 && c_setterRearms.load() - sr0 == 1;
    // ... and after the last setter: missed (stock, exact), counted as a bind without a dispatch seen
    const uint64_t b1 = c_binds.load(), s1 = c_seen.load(), r1 = c_replaced.load();
    rb.Release();
    MakeRun(dev, sc.s, rb);
    BindStock(ctx, stock, sc, rb);
    d3ds::WriteTablePointer(&vt[sfast::g_slot], sfast::g_orig);
    ctx->Dispatch(X, sc.s.y, 1);
    Unbind(ctx);
    Outputs missed;
    const bool exact = readOut(missed) && missed.sums[2] > kPreS2;
    Check(viaSetter && c_binds.load() - b1 == 1 && c_seen.load() == s1 && c_replaced.load() == r1 && exact,
          "asub grid hook: d3d11's Dispatch entry back after the bind: a CS setter re-arms it (dispatch replaced); after "
          "the last setter the dispatch runs stock and shows as a bind without a dispatch seen");
  }
  // same-frame verify: live arm, then the stock control
  for (int on = 1; on >= 0; --on) {
    configure(on, on ? 0 : 1, 1, 10 + on);  // the stock control needs the timing key (with both keys 0 nothing is in)
    g_v.next = 0;
    const uint64_t ok0 = g_verifyOk.load(), f0 = g_verifyFail.load(), sk0 = c_verifySkipped.load();
    dispatchVia(stock, 900);
    for (int i = 0; i < 400 && g_verifyOk.load() == ok0 && g_verifyFail.load() == f0 && c_verifySkipped.load() == sk0;
         ++i) {
      gpttest::WaitGpuIdle(dev, ctx);
      RenderPoll(ctx, dev);
      asubg::WorkerLog();
    }
    sprintf_s(what, "asub grid verify (%s): the dispatch re-run stock on the pre-dispatch copies, compared as sets: ok %llu "
              "fail %llu skipped %llu", on ? "live grid" : "stock control",
              static_cast<unsigned long long>(g_verifyOk.load() - ok0),
              static_cast<unsigned long long>(g_verifyFail.load() - f0),
              static_cast<unsigned long long>(c_verifySkipped.load() - sk0));
    Check(g_verifyOk.load() - ok0 == 1 && g_verifyFail.load() == f0 && c_verifySkipped.load() == sk0 && !g_disabled.load(), what);
    Check(!ScratchHeld() && g_v.phase == 0,
          "asub grid verify: the scratch copies and read-backs are released once the check is done (no VRAM held between checks)");
  }
  // a mission event: read-backs dropped, one check scheduled ~20 s later
  {
    const ULONGLONG t0 = GetTickCount64();
    NoteMissionEvent();
    RenderPoll(ctx, dev);
    Check(g_v.next >= t0 + kVerifyAfterEventMs && g_v.next <= GetTickCount64() + kVerifyAfterEventMs && !ScratchHeld(),
          "asub grid verify: a mission event schedules one check once the scene has settled");
    g_reopen = false;
  }
  // parent-count samples and GPU timing of the dispatch
  {
    for (int i = 0; i < 50; ++i) {  // earlier samples read back, then dropped with the window below
      ctx->Flush();
      RenderPoll(ctx, dev);
    }
    configure(1, 1, 0, 20);
    g_rt.dispatches = 0;  // the next dispatch is sampled
    OpenFrameSlot(ctx, dev);
    dispatchVia(stock, 777);
    CloseFrameSlot(ctx);
    const uint64_t gf0 = c_gpuFrames.load();
    for (int i = 0; i < 400 && c_gpuFrames.load() == gf0; ++i) {
      gpttest::WaitGpuIdle(dev, ctx);
      RenderPoll(ctx, dev);
    }
    for (int i = 0; i < 50; ++i) {
      ctx->Flush();
      RenderPoll(ctx, dev);
    }
    const Window w = asubg::TakeWindow(1.0, false);
    sprintf_s(what, "asub grid: parent-count sample and GPU timing of the dispatch read back without waiting (samples %llu, "
              "parents max %u, live X max %u, gpu frames %llu, timed dispatches %llu)",
              static_cast<unsigned long long>(w.samples), w.pMax, w.xMax, static_cast<unsigned long long>(w.gpuFrames),
              static_cast<unsigned long long>(w.asubN));
    Check(w.samples >= 1 && w.pMax == 777 && w.xMax == LiveGroupsX(777, sc.s.cap, X) && w.gpuFrames == 1 && w.asubN == 1,
          what);
  }
  // a verify FAIL latches the grid off for the session: DCS's own grid from the next dispatch, status says why
  {
    configure(1, 0, 300, 30);
    VJob j;
    j.on = true;
    j.s.sums[2] = 7;
    j.o.sums[2] = 8;  // the sums differ: FAIL
    {
      std::lock_guard<std::mutex> lock(g_vjMu);
      g_vjobs.push_back(j);
    }
    const uint64_t f0 = g_verifyFail.load(), r0 = c_replaced.load();
    asubg::WorkerLog();
    configure(1, 0, 300, 30);
    dispatchVia(stock, 700);
    Outputs after;
    const bool exact = readOut(after) && after.sums[2] > kPreS2;
    Check(g_verifyFail.load() - f0 == 1 && g_disabled.load() && g_verifyLatched.load() && !Wanted() && !g_on.load() &&
              c_replaced.load() == r0 && exact && g_status.last.find("exactness check") != std::string::npos,
          "asub grid verify: a FAIL latches the grid off (the next dispatch runs DCS's own grid; status off (safety: an "
          "exactness check ...))");
    g_disabled = false;
    g_verifyLatched = false;
  }
  // A fault in the middle of a hooked dispatch (REVIEW_R1 #12, REVIEW_R2 #9): DCS's shader, b13 and u0..u4 are bound
  // again afterwards, whether the fault hit our arm (arguments kernel, b13, u4 rebound) or the check (scratch u0..u3).
  {
    GBuf dcsU4;
    const uint32_t zero = 0;
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = 16;
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* dcsCb = nullptr;
    const bool made = MakeGBuf(dev, 1, 4, DXGI_FORMAT_UNKNOWN, &zero, false, true, 0, dcsU4) &&
                      SUCCEEDED(dev->CreateBuffer(&cbd, nullptr, &dcsCb));
    for (int kind = 0; kind < 2; ++kind) {
      g_disabled = false;  // the previous fault's latch (Configure keeps everything off while it is set)
      if (kind == 0)
        configure(1, 0, 0, 40);  // the live arm, no check: the fault in RunLive's arguments kernel
      else
        configure(0, 1, 1, 41);  // the stock control with a check: the fault in VerifyEnd's stock re-run
      g_v.next = 0;
      rb.Release();
      MakeRun(dev, sc.s, rb);
      setP(700);
      BindStock(ctx, stock, sc, rb);
      ctx->CSSetConstantBuffers(kOurCbSlot, 1, &dcsCb);
      ctx->CSSetUnorderedAccessViews(kOurUavSlot, 1, &dcsU4.uav, nullptr);
      g_nextCalls = 0;
      g_faultAt = kind == 0 ? 1 : 2;
      const uint64_t r0 = c_replaced.load();
      const bool dispatched = made && DispatchSeh(ctx, stock, X, sc.s.y, 1, &FaultingNext);
      const bool faulted = g_nextCalls == g_faultAt && g_disabled.load() && !sfast::t_inside;
      ID3D11ComputeShader* bs = nullptr;
      ID3D11Buffer* bc = nullptr;
      ID3D11UnorderedAccessView* bu[kOurUavSlot + 1] = {};
      ctx->CSGetShader(&bs, nullptr, nullptr);
      ctx->CSGetConstantBuffers(kOurCbSlot, 1, &bc);
      ctx->CSGetUnorderedAccessViews(0, kOurUavSlot + 1, bu);
      const bool back = bs == stock && bc == dcsCb && bu[0] == rb.u0.uav && bu[1] == rb.u1.uav && bu[2] == rb.u2.uav &&
                        bu[3] == rb.u3.uav && bu[4] == dcsU4.uav;
      Rel(bs);
      Rel(bc);
      for (auto*& v : bu) Rel(v);
      Unbind(ctx);
      ReleaseScratch();  // the check stopped half way (its scratch copies stay with it after a fault)
      g_v.phase = 0;
      sprintf_s(what, "asub grid: a fault in %s: DCS's shader, b13 and u0..u4 bound again (REVIEW_R1 #12 with the "
                "bindings noted only while rebound, REVIEW_R2 #9; next calls %d, faulted %d, dispatched %d, bound back %d)",
                kind == 0 ? "our arm (arguments kernel)" : "the check's stock re-run", g_nextCalls, faulted ? 1 : 0,
                dispatched ? 1 : 0, back ? 1 : 0);
      // (the check runs after DCS's own dispatch: that one counts as dispatched)
      Check(made && dispatched == (kind == 1) && faulted && back && (kind == 1 || c_replaced.load() == r0), what);
    }
    g_faultAt = 0;
    g_disabled = false;
    dcsU4.Release();
    Rel(dcsCb);
  }
  // shutdown
  {
    void** vt = *reinterpret_cast<void***>(ctx);
    const int slot = sfast::g_slot;
    int setSlots[kSetters];
    for (int i = 0; i < kSetters; ++i) setSlots[i] = g_setSlot[i];
    asubg::Shutdown();
    bool settersBack = true;
    for (int i = 0; i < kSetters; ++i) settersBack = settersBack && setSlots[i] >= 0 && vt[setSlots[i]] != kSetHooks[i];
    Check(settersBack && sfast::g_extDispatch.load() == nullptr && sfast::g_extOnSet.load() == nullptr &&
              !sfast::g_extLive.load() && ptiming::g_asubBoundary.load() == nullptr && g_nObj.load() == 0 &&
              !g_argsCs.load(),
          "asub grid: shutdown takes the setter hooks and ShaderFast callbacks out and releases the objects");
    sfast::Apply(0);
    sfast::Shutdown();
    chainfast::Shutdown();
    Check(vt[slot] != reinterpret_cast<void*>(&sfast::H_Dispatch) && !sfast::g_live.load(),
          "asub grid: with the grid gone ShaderFast at 0 leaves the Dispatch entry");
  }
  rb.Release();
  sc.Release();
  shadowinst::g_device = saveDev;
  sfilt::g_ctx = saveSf;
  Rel(argsCs), Rel(stock), Rel(decoy);
  ctx->ClearState();
  ctx->Release();
  dev->Release();
}
void Run() {
  Pure();
  Warp();
}

}  // namespace asubtest
