// GPU map (G1, 2026-12-07): offline tests of gap_ablate.h / gap_run.h, and the W2 empty-indirect GPU micro-bench.
//  - Spec(): plan specs parse (c:, k:, e:, modes, "none"), bad ones are refused; BuildRun's OFF / ON / closing blocks.
//  - Schedule(): the render thread's block steps: frame tags, a class's mode and W2's cull only inside their ON blocks.
//  - Process(): blocks.csv's per-block rows from synthetic timing frames (exclusive ms per kind / call, kind sums, ops
//    rows, frame period, settle frames, skips, pipeline statistics).
//  - W2Pure(): the read-back aggregation (empty share, culls, wrong culls, the last count of a key wins).
//  - Draws(): the real hook path on WARP (DCS's draw entries replaced by gap_ablate.h's): classes from a synthetic draw
//    stream, cull / nops of a class and of a whole kind, bindings put back, nothing classified with no run (off =
//    stock), the recorders' RecDraw on a deferred context, and W2 end to end (InstanceCount read back without waiting,
//    a stale 0 culls a draw that is no longer empty and is reported as a wrong cull).
//  - Perf() (QV_GAP_W2_PERF=1, the hardware GPU only; take artifacts\.lane\quiet.lock, DCS closed): GPU ns per
//    DrawIndexedInstancedIndirect with InstanceCount 0 under G-buffer-like state (4 render targets, depth test and
//    write on), against InstanceCount 1 with one tiny triangle; 10 repeats, then ms/frame at 4000 empty draws.
// Run alone: QV_GAP_ONLY=1 (with QV_GAP_W2_PERF=1 also the bench).
#pragma once

namespace gaptest {

inline bool Near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

void Spec() {
  std::vector<gap::Term> t;
  const bool a = gap::ParseSpec("c:12", &t) && t.size() == 1 && !t[0].kind && t[0].id == 12 && t[0].mode == gap::kCull;
  const bool b = gap::ParseSpec("k:3:nops+c:7:vsonly+c:8:degen", &t) && t.size() == 3 && t[0].kind && t[0].id == 3 &&
                 t[0].mode == gap::kNoPs && t[1].mode == gap::kVsOnly && t[2].mode == gap::kDegen;
  const bool c = gap::ParseSpec("e:1", &t) && t.size() == 1 && t[0].id == gap::kW2Term && t[0].mode == 1;
  const bool d = gap::ParseSpec("none", &t) && t.empty();
  const bool bad = !gap::ParseSpec("c:12:fast", &t) && !gap::ParseSpec("x:1", &t) && !gap::ParseSpec("c:", &t) &&
                   !gap::ParseSpec("c:1x", &t) && !gap::ParseSpec("", &t);
  Check(a && b && c && d && bad, "gap: plan specs parse (class, kind, modes, W2 term, none); bad specs are refused");
  std::vector<gap::Step> steps(2);
  gap::ParseSpec("c:4", &steps[0].terms);
  gap::ParseSpec("e:1", &steps[1].terms);
  std::vector<gap::Block> blocks;
  std::vector<gap::BlockInfo> info;
  gap::BuildRun(steps, 3, 40, &blocks, &info);
  bool shape = blocks.size() == 13 && info.size() == 13 && info.back().step == -1 && !info.back().on;
  for (size_t i = 0; i + 1 < blocks.size(); ++i)
    shape = shape && blocks[i].frames == 40 && info[i].on == (i % 2 == 1) && info[i].step == static_cast<int>((i / 2) % 2) &&
            info[i].round == static_cast<int>(i / 4) && (info[i].on ? blocks[i].terms.size() == 1 : blocks[i].terms.empty());
  Check(shape, "gap: a run = per round and step an OFF and an ON block (terms only in ON), then a closing OFF block");
}

void Schedule() {
  gap::Class* k = gap::Find(gap::Meta(gap::kKindGBuffer, gap::kRecIndexed, false), reinterpret_cast<void*>(0x5100),
                            reinterpret_cast<void*>(0x5200));
  if (!k) return Check(false, "gap schedule: a class slot");
  std::vector<gap::Step> steps(2);
  gap::ParseSpec("c:" + std::to_string(k->id), &steps[0].terms);
  gap::ParseSpec("e:1", &steps[1].terms);
  std::vector<gap::Block> blocks;
  std::vector<gap::BlockInfo> info;
  gap::BuildRun(steps, 2, 3, &blocks, &info);
  const int len = static_cast<int>(blocks.size());
  gap::g_sched = blocks;
  gap::g_blockIdx = -1;
  gap::g_schedLen = len;
  bool ok = len == 9;
  for (int f = 0; f < 27; ++f) {
    const uint32_t tag = gap::ScheduleStep();
    const int b = f / 3, fib = f % 3;
    const bool classOn = info[b].on && info[b].step == 0, w2On = info[b].on && info[b].step == 1;
    ok = ok && tag == (static_cast<uint32_t>(b + 1) << 10 | static_cast<uint32_t>(fib)) &&
         (k->mode.load() == gap::kCull) == classOn && gap::g_w2Cull.load() == w2On;
  }
  const uint32_t end = gap::ScheduleStep();
  ok = ok && end == 0 && k->mode.load() == 0 && !gap::g_w2Cull.load() && gap::g_blockIdx.load() == len;
  gap::g_schedLen = 0;
  gap::g_blockIdx = -1;
  gap::g_sched.clear();
  gap::ClearAllModes();
  Check(ok, "gap schedule: tags (block + 1, frame in block) per frame; a class's mode and W2's cull hold only in their "
            "ON blocks; nothing left on after the last block");
}

void Process() {
  void* const p1 = reinterpret_cast<void*>(0x7001);
  void* const p2 = reinterpret_cast<void*>(0x7002);
  void* const p3 = reinterpret_cast<void*>(0x7003);
  std::vector<gpt::Done> done;
  for (uint64_t s = 100; s < 106; ++s) {
    gpt::Done d;
    d.serial = s;
    d.freq = 1000000;  // ticks = us
    const uint64_t t0 = s * 1000;
    auto ev = [&](gpt::EvType ty, void* p, uint8_t depth, uint16_t kind, uint64_t t) {
      gpt::Event e{p, static_cast<uint8_t>(ty), depth};
      e.kind = kind;
      d.ev.push_back(e);
      d.ticks.push_back(t0 + t);
    };
    ev(gpt::kBegin, p1, 0, 5, 0);
    ev(gpt::kBegin, p2, 1, 6, 10);
    ev(gpt::kOpBegin, reinterpret_cast<void*>(static_cast<intptr_t>(gpt::kDispatch)), 0, 6, 12);
    ev(gpt::kOpEnd, reinterpret_cast<void*>(static_cast<intptr_t>(gpt::kDispatch)), 0, 6, 14);
    ev(gpt::kEnd, p2, 1, 6, 30);
    ev(gpt::kEnd, p1, 0, 5, 50);
    ev(gpt::kBegin, p3, 0, 5, 60);
    ev(gpt::kEnd, p3, 0, 5, 70);
    d.stats = {{p1, 100, 0, 0, 0, 0, 0}, {p3, 50, 0, 0, 0, 0, 0}};
    done.push_back(d);
    gap::g_tag[s & (gap::kTagRing - 1)] = static_cast<uint32_t>((s < 103 ? 1 : 2) << 10 | (s - (s < 103 ? 100 : 103)));
    gap::g_tagSkips[s & (gap::kTagRing - 1)] = s < 103 ? 0 : 7;
  }
  gap::g_agg.clear();
  gap::g_agg.resize(2);
  gap::g_prev = gap::Prev{};
  const int settle = gap::g_settle;
  gap::g_settle = 1;
  std::reverse(done.begin(), done.end());  // Process sorts by serial
  gap::Process(done);
  const gap::BlockAgg& a = gap::g_agg[0];
  const gap::BlockAgg& b = gap::g_agg[1];
  auto row = [](const gap::BlockAgg& g, int kind, int occ) -> const gap::Row* {
    auto it = g.rows.find(static_cast<uint32_t>(kind) << 8 | static_cast<uint32_t>(occ + 1));
    return it == g.rows.end() ? nullptr : &it->second;
  };
  const gap::Row* r50 = row(a, 5, 0);
  const gap::Row* r51 = row(a, 5, 1);
  const gap::Row* r5 = row(a, 5, -1);
  const gap::Row* r60 = row(a, 6, 0);
  const gap::Row* rop = row(a, 6, 200 + gpt::kDispatch);
  const bool times = r50 && r51 && r5 && r60 && rop && r50->ms.n == 2 && Near(r50->ms.Mean(), 0.030) &&
                     Near(r51->ms.Mean(), 0.010) && Near(r5->ms.Mean(), 0.040) && Near(r60->ms.Mean(), 0.020) &&
                     Near(rop->ms.Mean(), 0.002);
  const bool stats = r50 && r5 && r50->statN == 2 && Near(r50->ia / r50->statN, 100.0) && r5->statN == 2 &&
                     Near(r5->ia / r5->statN, 150.0);
  const bool frame = a.period.n == 2 && Near(a.period.Mean(), 1.0) && b.period.n == 1 && a.span.n == 2 &&
                     Near(a.span.Mean(), 0.070) && b.skips.n == 2 && Near(b.skips.Mean(), 7.0) && a.skips.n == 2 &&
                     Near(a.skips.Mean(), 0.0);
  gap::g_settle = settle;
  for (uint64_t s = 100; s < 106; ++s) gap::g_tag[s & (gap::kTagRing - 1)] = 0, gap::g_tagSkips[s & (gap::kTagRing - 1)] = 0;
  gap::g_agg.clear();
  gap::g_prev = gap::Prev{};
  Check(times, "gap blocks: exclusive GPU ms per kind and call order, the kind's sum, GPU ms inside ops (row 200 + op)");
  Check(stats, "gap blocks: pipeline statistics per outermost call and per kind (per-frame means)");
  Check(frame, "gap blocks: settle frames left out, frame period on the earlier frame's block, span, skips per frame");
}

void W2Pure() {
  const void* buf = reinterpret_cast<const void*>(0x9000);
  std::vector<gap::W2Rec> recs = {{{buf, 0}, 5, 0}, {{buf, 20}, 5, 1}, {{buf, 40}, 5, 1}, {{buf, 0}, 7, 0}};
  const uint32_t counts[4] = {0, 0, 3, 2};
  gap::W2Map last;
  last[{reinterpret_cast<const void*>(0x1), 0}] = 0;  // a key of an older frame: gone after this one
  gap::W2Agg a;
  gap::W2AddFrame(recs, counts, &last, &a);
  bool known = false;
  const bool cull20 = gap::W2ShouldCull(last, {buf, 20}, &known) && known;
  const bool keep40 = !gap::W2ShouldCull(last, {buf, 40}, &known) && known;
  const bool unknown = !gap::W2ShouldCull(last, {buf, 60}, &known) && !known;
  Check(a.frames == 1 && a.k[5].draws == 3 && a.k[5].empty == 2 && a.k[5].culled == 2 && a.k[5].wrong == 1 &&
            a.k[7].draws == 1 && a.k[7].empty == 0 && last.size() == 3 && last[{buf, 0}] == 2 && cull20 && keep40 && unknown,
        "gap W2: read-back frame counted per kind (empty, culled, wrong cull); the cull map = that frame only, a key "
        "drawn twice keeps its last count; unknown keys are drawn");
}

// ---------------------------------------------------------------------------
// WARP rig
// ---------------------------------------------------------------------------
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11VertexShader* vs[2] = {};
  ID3D11PixelShader* ps[2] = {};
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *args = nullptr;
  ID3D11Texture2D* rt = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Query* q = nullptr;
  ~Rig() {
    for (auto* p : vs)
      if (p) p->Release();
    for (auto* p : ps)
      if (p) p->Release();
    for (IUnknown* p : std::initializer_list<IUnknown*>{il, vb, ib, args, rtv, rt, q, ctx, dev})
      if (p) p->Release();
  }
  bool Make() {
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
      return false;
    static const char kVs[] =
        "float4 main(float2 p : POS) : SV_Position { return float4(p * SCALE, 0, 1); }";
    static const char kPs[] = "float4 main() : SV_Target { return float4(COLOR, 1); }";
    for (int i = 0; i < 2; ++i) {
      std::string v = kVs, p = kPs;
      v.replace(v.find("SCALE"), 5, i ? "0.5" : "1.0");
      p.replace(p.find("COLOR"), 5, i ? "0, 1, 0" : "1, 0, 0");
      ID3DBlob* cv = nullptr;
      ID3DBlob* cp = nullptr;
      if (!dlssrig::Compile(v.c_str(), v.size(), "vs_5_0", &cv) || !dlssrig::Compile(p.c_str(), p.size(), "ps_5_0", &cp))
        return false;
      dev->CreateVertexShader(cv->GetBufferPointer(), cv->GetBufferSize(), nullptr, &vs[i]);
      dev->CreatePixelShader(cp->GetBufferPointer(), cp->GetBufferSize(), nullptr, &ps[i]);
      if (i == 0) {
        D3D11_INPUT_ELEMENT_DESC e{"POS", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
        dev->CreateInputLayout(&e, 1, cv->GetBufferPointer(), cv->GetBufferSize(), &il);
      }
      cv->Release();
      cp->Release();
    }
    const float verts[6] = {-0.5f, -0.5f, 0.0f, 0.5f, 0.5f, -0.5f};
    const uint16_t idx[3] = {0, 1, 2};
    const UINT argData[10] = {3, 0, 0, 0, 0, 3, 1, 0, 0, 0};  // InstanceCount 0, then 1
    D3D11_BUFFER_DESC bd{sizeof(verts), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{verts, 0, 0};
    dev->CreateBuffer(&bd, &sd, &vb);
    bd = {sizeof(idx), D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    sd.pSysMem = idx;
    dev->CreateBuffer(&bd, &sd, &ib);
    bd = {sizeof(argData), D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    sd.pSysMem = argData;
    dev->CreateBuffer(&bd, &sd, &args);
    D3D11_TEXTURE2D_DESC td{64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    dev->CreateTexture2D(&td, nullptr, &rt);
    if (rt) dev->CreateRenderTargetView(rt, nullptr, &rtv);
    D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS, 0};
    dev->CreateQuery(&qd, &q);
    return vs[0] && vs[1] && ps[0] && ps[1] && il && vb && ib && args && rtv && q;
  }
  void Bind(ID3D11DeviceContext* c, int pair) {
    const UINT stride = 8, off = 0;
    c->IASetInputLayout(il);
    c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    c->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs[pair], nullptr, 0);
    c->PSSetShader(ps[pair], nullptr, 0);
    c->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
    c->RSSetViewports(1, &vp);
  }
  template <class F>
  D3D11_QUERY_DATA_PIPELINE_STATISTICS Stats(F&& f) {
    ctx->Begin(q);
    f();
    ctx->End(q);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS s{};
    while (ctx->GetData(q, &s, sizeof(s), 0) == S_FALSE) Sleep(0);
    return s;
  }
};

void Draws() {
  Rig r;
  if (!r.Make()) return Check(false, "gap draws: WARP rig (device, shaders, buffers)");
  void** vt = *reinterpret_cast<void***>(r.ctx);
  for (int s = 0; s < gap::kSlotCount; ++s) gap::g_orig[s] = vt[DcsQv_ContextSlot(gap::kSlotNames[s])];
  gap::g_ctx = r.ctx;
  const int kind = gap::RegisterKind("gaptest:SyntheticPass");
  auto stream = [&] {  // 3 x pair 0 indexed, 2 x pair 1 indexed, 1 x pair 1 non-indexed
    r.Bind(r.ctx, 0);
    for (int i = 0; i < 3; ++i) gap::H_kIndexed(r.ctx, 3, 0, 0);
    r.Bind(r.ctx, 1);
    for (int i = 0; i < 2; ++i) gap::H_kIndexed(r.ctx, 3, 0, 0);
    gap::H_kDraw(r.ctx, 3, 0);
  };
  // No run: the hooks forward and classify nothing (off = stock).
  const uint32_t classes0 = gap::g_classCount.load();
  const auto off = r.Stats(stream);
  Check(off.IAPrimitives == 6 && gap::g_classCount.load() == classes0, "gap draws: with no run every draw is issued, no class made");
  // A run inside a pass of a synthetic kind.
  gap::g_on = true;
  gap::BoundaryKind(kind, true);
  const auto on = r.Stats(stream);
  gap::Class* ka = gap::Find(gap::Meta(kind, gap::kIndexed, false), r.vs[0], r.ps[0]);
  gap::Class* kb = gap::Find(gap::Meta(kind, gap::kIndexed, false), r.vs[1], r.ps[1]);
  gap::Class* kd = gap::Find(gap::Meta(kind, gap::kDraw, false), r.vs[1], r.ps[1]);
  Check(on.IAPrimitives == 6 && ka && kb && kd && ka->draws == 3 && kb->draws == 2 && kd->draws == 1 &&
            ka->idx == 9 && gap::g_classCount.load() == classes0 + 3 && ka->topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
        "gap draws: a synthetic stream gives one class per (kind, call, VS, PS) with its draws and indices");
  // Cull class A.
  const uint64_t skips0 = gap::g_skips.load();
  ka->mode = gap::kCull;
  const auto cull = r.Stats(stream);
  ka->mode = 0;
  Check(cull.IAPrimitives == 3 && gap::g_skips.load() - skips0 == 3 && ka->skipped == 3,
        "gap draws: cull of one class drops exactly its draws");
  // nops on the whole kind: every draw runs, no pixel shader; DCS's pixel shader is bound again afterwards.
  gap::g_kindMode[kind] = gap::kNoPs;
  const auto nops = r.Stats(stream);
  gap::g_kindMode[kind] = 0;
  ID3D11PixelShader* after = nullptr;
  r.ctx->PSGetShader(&after, nullptr, nullptr);
  const bool psBack = after == r.ps[1];
  if (after) after->Release();
  Check(nops.IAPrimitives == 6 && nops.PSInvocations == 0 && off.PSInvocations > 0 && psBack,
        "gap draws: nops of a kind keeps vertex work, runs no pixel shader, puts DCS's pixel shader back");

  // The recorders' draws on a deferred context.
  ID3D11DeviceContext* dc = nullptr;
  r.dev->CreateDeferredContext(0, &dc);
  auto rec = [&](int mode) {
    gap::g_kindMode[gap::kKindGBuffer] = static_cast<uint8_t>(mode);
    r.Bind(dc, 0);
    gap::RecDraw(gap::kKindGBuffer, dc, r.vs[0], r.ps[0], nullptr, 0, 3, 0);
    gap::RecDraw(gap::kKindGBuffer, dc, r.vs[0], r.ps[0], nullptr, 0, 3, 2);
    ID3D11CommandList* cl = nullptr;
    dc->FinishCommandList(FALSE, &cl);
    gap::g_kindMode[gap::kKindGBuffer] = 0;
    const auto s = r.Stats([&] { r.ctx->ExecuteCommandList(cl, TRUE); });
    if (cl) cl->Release();
    return s;
  };
  if (dc) {
    const auto rn = rec(gap::kNone), rc = rec(gap::kCull), rp = rec(gap::kNoPs);
    gap::Class* kr = gap::Find(gap::Meta(gap::kKindGBuffer, gap::kRecIndexed, false), r.vs[0], r.ps[0]);
    gap::Class* ki = gap::Find(gap::Meta(gap::kKindGBuffer, gap::kRecInstanced, false), r.vs[0], r.ps[0]);
    Check(rn.IAPrimitives == 3 && rc.IAPrimitives == 0 && rp.IAPrimitives == 3 && rp.PSInvocations == 0 && kr && ki &&
              kr->draws == 3 && ki->draws == 3 && ki->inst == 6,
          "gap draws: the recorders' draws (RecDraw, deferred context) are classified, culled and run without pixel "
          "shader like DCS's own");
    dc->Release();
  } else {
    Check(false, "gap draws: a deferred context");
  }

  // W2 end to end: InstanceCount read back without waiting, a draw that read 0 culled in an ON block.
  ID3D11Device* gdev = gpt::g_dev;
  gpt::g_dev = r.dev;
  gap::W2Reset();
  gap::g_w2Every = 1000;  // the first W2Frame of each phase samples, the later ones only read back
  gap::g_w2On = true;
  r.Bind(r.ctx, 0);
  auto frameUntil = [&](uint64_t frames, bool draw, bool cull, UINT64* ia) {
    gap::g_w2Cull = cull;
    const auto s = r.Stats([&] {
      gap::W2Frame();
      if (draw) {
        gap::H_kIndexedIndirect(r.ctx, r.args, 0);
        gap::H_kIndexedIndirect(r.ctx, r.args, 20);
      }
    });
    if (ia) *ia = s.IAPrimitives;
    gap::g_w2Cull = false;
    for (int i = 0; i < 400; ++i) {
      {
        std::lock_guard<std::mutex> lock(gap::g_w2Mu);
        if (gap::g_w2Agg.frames >= frames) return true;
      }
      gpttest::WaitGpuIdle(r.dev, r.ctx);
      gap::W2Frame();
    }
    return false;
  };
  gap::g_w2FrameNo = 0;
  UINT64 ia1 = 0, ia2 = 0, ia3 = 0;
  const bool read1 = frameUntil(1, true, false, &ia1);
  bool known = false;
  const bool map1 = gap::W2ShouldCull(gap::g_w2Last, {r.args, 0}, &known) && known &&
                    !gap::W2ShouldCull(gap::g_w2Last, {r.args, 20}, &known) && known;
  // The first record is no longer empty; the map still says 0: the ON block culls it (a wrong cull).
  const UINT one = 1;
  const D3D11_BOX box{4, 0, 0, 8, 1, 1};
  r.ctx->UpdateSubresource(r.args, 0, &box, &one, 0, 0);
  gap::g_w2FrameNo = 0;
  const uint64_t culled0 = gap::g_w2Culled.load();
  const bool read2 = frameUntil(2, true, true, &ia2);
  const uint64_t culled = gap::g_w2Culled.load() - culled0;
  gap::W2Agg agg;
  {
    std::lock_guard<std::mutex> lock(gap::g_w2Mu);
    agg = gap::g_w2Agg;
  }
  gap::g_w2FrameNo = 1;  // no sample: the map from the second read-back decides
  frameUntil(0, true, true, &ia3);
  Check(read1 && map1 && ia1 == 1, "gap W2: InstanceCount of each DrawIndexedInstancedIndirect read back without waiting "
                                   "(0 and 1 by args offset), nothing culled outside an ON block");
  Check(read2 && culled == 1 && ia2 == 1 && agg.k[kind].draws == 4 && agg.k[kind].empty == 1 && agg.k[kind].culled == 1 &&
            agg.k[kind].wrong == 1 && ia3 == 2,
        "gap W2: an ON block culls the draw that read 0; the same frame's read-back shows it was no longer empty "
        "(wrong cull counted); the next decision uses the new count");
  gap::g_w2On = false;
  gap::W2Release();
  gap::W2Reset();
  gpt::g_dev = gdev;

  gap::BoundaryKind(0, false);
  gap::g_on = false;
  gap::ClearAllModes();
  gap::g_ctx = nullptr;
  for (auto& o : gap::g_orig) o = nullptr;
  Check(gap::g_sp == 0 && gap::g_curKind == 0, "gap draws: the pass stack is empty again after the pass end");
}

// ---------------------------------------------------------------------------
// W2 GPU micro-bench (QV_GAP_W2_PERF=1; hardware GPU, never with DCS running)
// ---------------------------------------------------------------------------
void Perf() {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c)))
    return QvSkip("gap W2 bench: no hardware device\n");
  {
    IDXGIDevice* xd = nullptr;
    IDXGIAdapter* ad = nullptr;
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&xd))) && SUCCEEDED(xd->GetAdapter(&ad)))
      ad->GetDesc(&desc);
    if (ad) ad->Release();
    if (xd) xd->Release();
    printf("  GPU: %ls\n", desc.Description);
    if (desc.VendorId == 0x1414) {  // Microsoft Basic Render Driver
      c->Release(), d->Release();
      return QvSkip("gap W2 bench: no hardware device (basic render driver)\n");
    }
  }
  // G-buffer-like state: 4 render targets (RGBA16F, RGBA8 x2, RG16F) of 2048x2048, depth 32F with test and write on.
  constexpr UINT W = 2048, H = 2048;
  const DXGI_FORMAT fmts[4] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
                               DXGI_FORMAT_R16G16_FLOAT};
  ID3D11Texture2D* tex[4] = {};
  ID3D11RenderTargetView* rtv[4] = {};
  for (int i = 0; i < 4; ++i) {
    D3D11_TEXTURE2D_DESC td{W, H, 1, 1, fmts[i], {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    d->CreateTexture2D(&td, nullptr, &tex[i]);
    if (tex[i]) d->CreateRenderTargetView(tex[i], nullptr, &rtv[i]);
  }
  ID3D11Texture2D* dt = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  {
    D3D11_TEXTURE2D_DESC td{W, H, 1, 1, DXGI_FORMAT_D32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    d->CreateTexture2D(&td, nullptr, &dt);
    if (dt) d->CreateDepthStencilView(dt, nullptr, &dsv);
  }
  ID3D11DepthStencilState* dss = nullptr;
  {
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    d->CreateDepthStencilState(&dd, &dss);
  }
  // A model-like VS (instance matrix rows from a structured buffer, as DCS's instanced draws) and a 4-target PS.
  static const char kVs[] =
      "StructuredBuffer<float4> inst : register(t0);\n"
      "struct O { float4 p : SV_Position; float3 n : N; float2 uv : UV; };\n"
      "O main(float3 p : POS, float3 n : NRM, float2 uv : TEX, uint i : SV_InstanceID) {\n"
      "  O o; float4 r0 = inst[i * 3], r1 = inst[i * 3 + 1], r2 = inst[i * 3 + 2];\n"
      "  float3 w = float3(dot(r0, float4(p, 1)), dot(r1, float4(p, 1)), dot(r2, float4(p, 1)));\n"
      "  o.p = float4(w.xy, 0.5, 1); o.n = n; o.uv = uv; return o; }\n";
  static const char kPs[] =
      "struct O { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; float2 e : SV_Target3; };\n"
      "O main(float4 p : SV_Position, float3 n : N, float2 uv : UV) {\n"
      "  O o; o.a = float4(n, 1); o.b = float4(uv, 0, 1); o.c = float4(0.5, 0.5, 0.5, 1); o.e = uv; return o; }\n";
  ID3DBlob* cv = nullptr;
  ID3DBlob* cp = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  if (!dlssrig::Compile(kVs, sizeof(kVs) - 1, "vs_5_0", &cv) || !dlssrig::Compile(kPs, sizeof(kPs) - 1, "ps_5_0", &cp)) {
    Check(false, "gap W2 bench: shaders compile");
    return;
  }
  d->CreateVertexShader(cv->GetBufferPointer(), cv->GetBufferSize(), nullptr, &vs);
  d->CreatePixelShader(cp->GetBufferPointer(), cp->GetBufferSize(), nullptr, &ps);
  const D3D11_INPUT_ELEMENT_DESC ie[3] = {{"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"NRM", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"TEX", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  d->CreateInputLayout(ie, 3, cv->GetBufferPointer(), cv->GetBufferSize(), &il);
  cv->Release(), cp->Release();
  // One tiny triangle (about 2 x 2 pixels) and an instance buffer of identity-like rows.
  const float px = 2.0f / W;
  const float verts[24] = {0, 0, 0, 0, 0, 1, 0, 0, px * 2, 0, 0, 0, 0, 1, 1, 0, 0, px * 2, 0, 0, 0, 1, 0, 1};
  const uint32_t idx[3] = {0, 1, 2};
  const float rows[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
  constexpr UINT kN = 4000;
  std::vector<UINT> argsEmpty(kN * 5), argsOne(kN * 5);
  for (UINT i = 0; i < kN; ++i) {
    const UINT e[5] = {3, 0, 0, 0, 0}, o[5] = {3, 1, 0, 0, 0};
    memcpy(&argsEmpty[i * 5], e, sizeof(e));
    memcpy(&argsOne[i * 5], o, sizeof(o));
  }
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *sb = nullptr, *ae = nullptr, *ao = nullptr;
  ID3D11ShaderResourceView* sv = nullptr;
  {
    D3D11_BUFFER_DESC bd{sizeof(verts), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{verts, 0, 0};
    d->CreateBuffer(&bd, &sd, &vb);
    bd = {sizeof(idx), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    sd.pSysMem = idx;
    d->CreateBuffer(&bd, &sd, &ib);
    bd = {sizeof(rows), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
    sd.pSysMem = rows;
    d->CreateBuffer(&bd, &sd, &sb);
    if (sb) d->CreateShaderResourceView(sb, nullptr, &sv);
    bd = {kN * 20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    sd.pSysMem = argsEmpty.data();
    d->CreateBuffer(&bd, &sd, &ae);
    sd.pSysMem = argsOne.data();
    d->CreateBuffer(&bd, &sd, &ao);
  }
  ID3D11Query *dj = nullptr, *t0 = nullptr, *t1 = nullptr;
  {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
    d->CreateQuery(&qd, &dj);
    d->CreateQuery(&qt, &t0);
    d->CreateQuery(&qt, &t1);
  }
  const bool ready = rtv[0] && rtv[1] && rtv[2] && rtv[3] && dsv && dss && vs && ps && il && vb && ib && sv && ae && ao && dj &&
                     t0 && t1;
  if (!ready) {
    Check(false, "gap W2 bench: GPU objects");
  } else {
    const UINT stride = 32, off = 0;
    c->IASetInputLayout(il);
    c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs, nullptr, 0);
    c->VSSetShaderResources(0, 1, &sv);
    c->PSSetShader(ps, nullptr, 0);
    c->OMSetRenderTargets(4, rtv, dsv);
    c->OMSetDepthStencilState(dss, 0);
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1};
    c->RSSetViewports(1, &vp);
    // mode 0: no draw (the two stamps alone); 1: N empty; 2: N one-instance tiny; 3: N empty with a VS SRV rebind
    // before each (DCS binds per draw: the driver re-validates).
    auto timeMs = [&](int mode, UINT n) {
      const FLOAT z[4] = {0, 0, 0, 0};
      for (auto* v : rtv) c->ClearRenderTargetView(v, z);
      c->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
      c->Begin(dj);
      c->End(t0);
      for (UINT i = 0; i < (mode ? n : 0); ++i) {
        if (mode == 3) c->VSSetShaderResources(0, 1, &sv);
        c->DrawIndexedInstancedIndirect(mode == 2 ? ao : ae, i * 20);
      }
      c->End(t1);
      c->End(dj);
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd{};
      while (c->GetData(dj, &dd, sizeof(dd), 0) == S_FALSE) Sleep(0);
      UINT64 a = 0, b = 0;
      while (c->GetData(t0, &a, sizeof(a), 0) == S_FALSE) Sleep(0);
      while (c->GetData(t1, &b, sizeof(b), 0) == S_FALSE) Sleep(0);
      return dd.Disjoint || !dd.Frequency ? -1.0 : static_cast<double>(b - a) * 1000.0 / static_cast<double>(dd.Frequency);
    };
    for (int w = 0; w < 5; ++w) timeMs(1, kN), timeMs(2, kN), timeMs(3, kN);  // warm-up
    constexpr int kRep = 10;
    std::vector<double> base, empty, one, rebind;
    for (int r = 0; r < kRep; ++r) {
      base.push_back(timeMs(0, kN));
      empty.push_back(timeMs(1, kN));
      one.push_back(timeMs(2, kN));
      rebind.push_back(timeMs(3, kN));
    }
    auto stat = [](std::vector<double> v, double* med, double* lo, double* hi) {
      std::sort(v.begin(), v.end());
      *med = (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2, *lo = v.front(), *hi = v.back();
    };
    double bm, bl, bh, em, el, eh, om, ol, oh, rm, rl, rh;
    stat(base, &bm, &bl, &bh);
    stat(empty, &em, &el, &eh);
    stat(one, &om, &ol, &oh);
    stat(rebind, &rm, &rl, &rh);
    const double nsE = (em - bm) * 1e6 / kN, nsO = (om - bm) * 1e6 / kN, nsR = (rm - bm) * 1e6 / kN;
    printf("  gap W2 bench: %u DrawIndexedInstancedIndirect per sample, %d repeats, 4 RTs %ux%u + D32 depth test/write\n", kN,
           kRep, W, H);
    printf("    stamps alone        median %.4f ms (min %.4f, max %.4f)\n", bm, bl, bh);
    printf("    InstanceCount 0     median %.4f ms (min %.4f, max %.4f) -> %.1f ns per draw\n", em, el, eh, nsE);
    printf("    InstanceCount 1     median %.4f ms (min %.4f, max %.4f) -> %.1f ns per draw (one ~2 px triangle)\n", om, ol, oh,
           nsO);
    printf("    0 + VS SRV rebind   median %.4f ms (min %.4f, max %.4f) -> %.1f ns per draw\n", rm, rl, rh, nsR);
    printf("    at 4000 empty draws per frame: %.3f ms GPU (%.3f ms with a rebind before each)\n", nsE * 4000 / 1e6,
           nsR * 4000 / 1e6);
    Check(em > 0 && om > 0 && bm >= 0, "gap W2 bench: timestamps read (no disjoint sample)");
  }
  for (IUnknown* p : std::initializer_list<IUnknown*>{dj, t0, t1, ae, ao, sv, sb, ib, vb, il, ps, vs, dss, dsv, dt})
    if (p) p->Release();
  for (int i = 0; i < 4; ++i) {
    if (rtv[i]) rtv[i]->Release();
    if (tex[i]) tex[i]->Release();
  }
  c->Release();
  d->Release();
}

void Run() {
  Spec();
  Schedule();
  Process();
  W2Pure();
  Draws();
}

}  // namespace gaptest
