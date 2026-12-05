// Instanced-draw census (inst_census.h, research): the fetch arithmetic, the per-frame rows (indirect calls scaled from
// their sampled arguments), the ranking and the log words the summary script reads. Research build, on WARP: a census
// through early_shaders.h's per-pass arm of DCS's table (vb_spread_test.h's rig): every draw kind recorded with its IA
// state, indirect arguments sampled and read back, the picture unchanged, the arms re-armed after a d3d11 table toggle,
// the table written and freed. QV_VBSP_ONLY=1 runs these with the VB spread tests.
#pragma once

namespace icentest {
using namespace icen;

void PureTests() {
  Key k;
  k.kind = kKIdxInd;
  k.vbBytes[0] = 720, k.vbStride[0] = 72;
  Check(Vb0Verts(k) == 10 && Fetches(k, 18, 1000) == 10000 && Fetches(k, 6, 5) == 30,
        "icen: slot-0 fetches = instances x min(VB vertices, vertices or indices per instance)");
  Key none;
  Check(Vb0Verts(none) == 0 && Fetches(none, 18, 1000) == 0, "icen: no slot-0 VB: no fetches");
  k.vbOff[0] = 144;
  Check(Vb0Verts(k) == 8, "icen: the slot-0 offset counts");
  k.vbOff[0] = 0;

  std::vector<Rec> recs(3);
  recs[0].key = k;  // billboard-like: indirect, 100 calls, 10 sampled with 2000 instances each
  recs[0].draws = 100, recs[0].iDraws = 100, recs[0].sDraws = 10, recs[0].sInst = 20000, recs[0].sVerts = 360000,
  recs[0].sFetch = 200000;
  recs[1].key.kind = kKIdxInst;  // a model: 90 KB VB, direct
  recs[1].key.vbBytes[0] = 90000, recs[1].key.vbStride[0] = 56;
  recs[1].draws = recs[1].dDraws = 50, recs[1].dInst = 200, recs[1].dVerts = 2000000, recs[1].dFetch = 2000000;
  recs[2].key.kind = kKInstInd;  // indirect without a sample
  recs[2].key.vbBytes[0] = 512, recs[2].key.vbStride[0] = 32;
  recs[2].draws = recs[2].iDraws = 10;
  const Row r0 = MakeRow(recs[0], 10);
  Check(fabs(r0.drawsPf - 10) < 1e-9 && fabs(r0.instPf - 20000) < 1e-9 && fabs(r0.fetchPf - 200000) < 1e-9 &&
            fabs(r0.fetchBytesPf - 200000.0 * 72) < 1e-3 && r0.tiny && !r0.estimated,
        "icen: an indirect class is scaled from its sampled calls to all its calls, per frame");
  const Row r2 = MakeRow(recs[2], 10);
  Check(r2.estimated && r2.fetchPf == 0 && r2.tiny, "icen: indirect calls never sampled: flagged, fetches unknown (0)");
  const std::vector<Row> all = Rank(recs, 10, false), tiny = Rank(recs, 10, true);
  Check(all.size() == 3 && all[0].r == &recs[0] && all[1].r == &recs[1] && tiny.size() == 2 && tiny[0].r == &recs[0],
        "icen: ranked by slot-0 fetches per frame; the tiny list keeps VBs <= 4 KB only");
  const std::vector<std::string> passes = {"GBufferPassData:GBufferPass"};
  recs[0].key.pass = 0;
  recs[0].vsHash = "early";
  const std::string l = RowLine("tiny", 1, MakeRow(recs[0], 10), passes);
  Check(l.rfind("inst census: tiny #1 pass=GBufferPassData:GBufferPass kind=DrawIndexedInstancedIndirect draws/f=10.0 "
                "inst/f=20000 verts/f=360000 fetch0/f=200000 fetch0_MB/f=14.40 | vb=0:720/s72/o0 vb0_verts=10",
                0) == 0,
        "icen: row line words (the summary script reads them)");
}

#if DCSQV_DEV_RESEARCH
void WarpTests() {
  vbsptest::Rig r;
  if (!r.Make()) {
    QvSkip("icen: WARP or the compiler not available: census path tests\n");
    return;
  }
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = r.w.c, eshd::g_dev = r.w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};
  vbsptest::FakePass tr{&vbsptest::g_vt[0], 16, "TransparentPass"};
  eshd::g_passLabel[&gb] = "GBufferPassData:GBufferPass";
  eshd::g_passLabel[&tr] = "SimplePassData:TransparentPass";
  eshd::g_passSsao[&gb] = eshd::g_passSsao[&tr] = false;
  vbsp::g_stride = 0, vbsp::g_timing = 0, vbsp::g_disabled = false;
  g_disabled = false;
  ReleaseAll();
  g_sampleEvery = 1;
  // a DrawInstancedIndirect argument buffer: 6 vertices x 4 instances
  ID3D11Buffer* args2 = nullptr;
  {
    static const uint32_t a[4] = {6, 4, 0, 0};
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    D3D11_SUBRESOURCE_DATA sd{a, 0, 0};
    r.w.d->CreateBuffer(&bd, &sd, &args2);
  }
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = tmp;

  // one frame: a G-buffer stand-in with four draw kinds, a transparent stand-in with one
  auto frame = [&](uint64_t f, bool* armedAll) {
    ptiming::g_execFrame = f;
    r.Bind(r.vb);
    eshd::OnBoundaryBody(&gb, true, 0);
    if (armedAll) *armedAll = eshd::ArmedAll(0, eshd::kDDisp);
    r.w.c->DrawIndexedInstanced(18, 3, 0, 0, 0);
    r.w.c->DrawIndexedInstancedIndirect(r.args, 0);
    r.w.c->DrawInstancedIndirect(args2, 0);
    r.w.c->DrawInstanced(6, 2, 0, 0);
    eshd::OnBoundaryBody(&gb, false, 0);
    eshd::OnBoundaryBody(&tr, true, 0);
    r.w.c->Draw(3, 0);
    eshd::OnBoundaryBody(&tr, false, 0);
    return r.Read();
  };
  const std::vector<uint8_t> stock = frame(20000, nullptr);
  Check(!eshd::AnyArmed() && g_state.load() == 0, "icen: nothing armed while no census runs");

  Configure(30, 7, dir);
  Check(g_state.load() == 1, "icen: InstancedCensusSec=30 / Run=7: a census is requested");
  bool armedAll = false;
  std::vector<uint8_t> img;
  for (int i = 0; i < 4; ++i) {
    img = frame(20001 + i, &armedAll);
    r.w.c->Flush();
    Sleep(2);
  }
  Check(g_state.load() == 2 && armedAll, "icen: recording; a census pass arms every draw entry");
  Check(img == stock, "icen: the picture with the census armed equals the stock one");
  // d3d11's table toggle (Flush + a call through a toggled entry) inside a census pass: the setters re-arm the draws
  {
    ptiming::g_execFrame = 20010;
    r.Bind(r.vb);
    eshd::OnBoundaryBody(&gb, true, 0);
    void** vt = eshd::g_vt;
    for (int k = 0; k < eshd::kDDisp; ++k)
      if (eshd::g_armed[k]) d3ds::WriteTablePointer(&vt[eshd::g_slot[k]], eshd::g_orig[k]);  // all lost (the live case)
    const uint64_t d0 = g_drawsSeen;
    r.w.c->IASetIndexBuffer(r.ib, DXGI_FORMAT_R32_UINT, 0);  // a re-arm point
    r.w.c->DrawIndexedInstanced(18, 3, 0, 0, 0);
    Check(g_drawsSeen == d0 + 1, "icen: draw entries lost to a table toggle are put back by the next setter, the draw is recorded");
    eshd::OnBoundaryBody(&gb, false, 0);
  }
  g_stopReq = true;
  for (int i = 0; i < 200 && g_state.load() != 4; ++i) {
    r.w.c->Flush();
    Sleep(2);
    ptiming::g_execFrame = 21000 + i;
    eshd::OnBoundaryBody(&gb, true, 0);
    eshd::OnBoundaryBody(&gb, false, 0);
  }
  Check(g_state.load() == 4, "icen: stopped and drained");
  const Rec *idxInst = nullptr, *idxInd = nullptr, *instInd = nullptr, *inst = nullptr, *draw = nullptr;
  for (const Rec& x : g_recs) {
    if (x.key.kind == kKIdxInst) idxInst = &x;
    if (x.key.kind == kKIdxInd) idxInd = &x;
    if (x.key.kind == kKInstInd) instInd = &x;
    if (x.key.kind == kKInst) inst = &x;
    if (x.key.kind == kKDraw) draw = &x;
  }
  Check(idxInst && idxInd && instInd && inst && draw && g_passNames.size() == 2,
        "icen: every draw kind is a class of its own, two pass labels");
  if (idxInst && idxInd && instInd && inst && draw) {
    Check(idxInst->key.vbBytes[0] == 720 && idxInst->key.vbStride[0] == 72 && idxInst->key.ibBytes == 72 &&
              idxInst->key.ibFmt == DXGI_FORMAT_R32_UINT && idxInst->vb0s.size() == 1 && idxInst->vb0Usage == D3D11_USAGE_IMMUTABLE,
          "icen: IA state of a class: VB 720 / stride 72, IB 72 R32, one distinct VB, usage IMMUTABLE");
    Check(idxInst->dDraws == idxInst->draws && idxInst->dInst == 3 * idxInst->draws &&
              idxInst->dFetch == 30 * idxInst->draws && idxInst->dVerts == 54 * idxInst->draws,
          "icen: direct DrawIndexedInstanced: instances, vertices, fetches (3 x min(10, 18))");
    Check(idxInd->iDraws == idxInd->draws && idxInd->sDraws >= 3 && idxInd->sInst == 2 * idxInd->sDraws &&
              idxInd->sFetch == 20 * idxInd->sDraws && idxInd->sMaxInst == 2,
          "icen: DrawIndexedInstancedIndirect: arguments sampled and read back (2 instances x 10 fetches)");
    Check(instInd->sDraws >= 3 && instInd->sInst == 4 * instInd->sDraws && instInd->sVerts == 24 * instInd->sDraws &&
              instInd->sFetch == 24 * instInd->sDraws,
          "icen: DrawInstancedIndirect: arguments sampled (6 vertices x 4 instances)");
    Check(inst->dInst == 2 * inst->draws && draw->key.ibBytes == 0 && draw->key.vs != nullptr && !draw->vsHash.empty(),
          "icen: DrawInstanced / Draw counted, no IB read for a non-indexed draw, the VS kept");
  }
  const uint64_t frames = g_frames;
  Configure(30, 7, dir);  // the worker's next tick: report and free
  wchar_t name[MAX_PATH];
  swprintf_s(name, L"%sinst_census_7.csv", dir.c_str());
  const DWORD attr = GetFileAttributesW(name);
  Check(g_state.load() == 0 && g_recs.empty() && attr != INVALID_FILE_ATTRIBUTES && frames >= 4,
        "icen: the finished census is written (inst_census_7.csv) and freed");
  DeleteFileW(name);
  Configure(30, 7, dir);
  Check(g_state.load() == 0, "icen: the same run tag again: no new census");
  Configure(30, 8, dir);
  Check(g_state.load() == 1, "icen: a new run tag: the next census is requested");
  Configure(0, 8, dir);
  Check(g_state.load() == 0, "icen: InstancedCensusSec=0 before it started: request withdrawn");

  if (args2) args2->Release();
  ReleaseAll();
  g_sampleEvery = 30;
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(&gb), eshd::g_passSsao.erase(&gb);
  eshd::g_passLabel.erase(&tr), eshd::g_passSsao.erase(&tr);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
}
#endif

void Run() {
  PureTests();
#if DCSQV_DEV_RESEARCH
  WarpTests();
#endif
}

}  // namespace icentest
