// [RtMeasure] EmptyItemsSkip (empty_item_skip.h, measure only): the list file; 40 items of two levels with textures on stand-ins of DCS's objects, drawn
// by this file into real WARP targets through the real hooks. Each way an item or a chain is refused has a case that fails without its guard.
#pragma once

namespace eiskiptest {

using namespace eiskip;
namespace rig = terrig;
using tholdtest::P;
using tholdtest::U;

constexpr int kN = 40, kTexs = 3;
constexpr uint32_t kGen = 77;
struct alignas(16) Fake {
  uint8_t mat[0x1f8], item[0x1a0], impl[0x400], sub[0x120], arr9[24], arr10[16], subs[16];
  uint8_t head[16], first[16];
};
Fake g_it[kN];
alignas(16) uint8_t g_ctxObj[0x400], g_rcObj[0x400], g_mgr[0x400], g_argsObj[0x40], g_dispObj[16], g_loadedRef[8];
void *g_rcVt[4], *g_mgrVt[4], *g_dispVt[16], *g_texVt[32], *g_matVt[4];
struct alignas(16) FakeTex {
  uint8_t b[0x1c0], next[0x60];
};
FakeTex g_tex[kTexs];
uint32_t g_table[(kN + 1) * 12], g_bits[8];  // behind its end: what looks like a proven item
ID3D11Buffer* g_argsBuf = nullptr;
ID3D11Texture2D* g_dsTex = nullptr;
ID3D11DepthStencilView* g_dsv = nullptr;
std::vector<uint32_t> g_words;  // DCS's argument buffer
std::vector<void*> g_asked;     // textures asked for, in order
std::vector<int> g_calls;       // items DCS's own call was made for
std::function<void(int i)> g_before, g_inside;
std::function<void()> g_tail;   // DCS's loop goes on to items of classes the hook does not see
// In DCS's list behind the last item: one that DCS draws by all that can be read of it, and that this DCS passes over all the same; none; one of another class.
enum Behind : int { bRejected, bNone, bUnseen };
Behind g_behind = bRejected;
alignas(16) uint8_t g_view[0x900];
const void* g_viewAt5 = nullptr;  // another view handed to item 5
uint8_t g_kindsOff[50];
std::function<void()> g_overHow;  // what the item behind the last one says of the pass
int g_unseenAt = kN;                              // in front of this item stands one of another class
alignas(16) uint8_t g_self[0x820], g_groups[3 * tahead::kGroupSize], g_recs[kN + 3][tahead::kRecSize], g_itOther[0x110], g_matOther[0x1f8], g_itSeen[0x1a0], g_skips[tahead::kSkipGroups];
void* g_vtOther[2];
int g_perCall = kN, g_dispatches = 0, g_nothing = -1;  // the item DCS's call does nothing for
int g_elsewhere = -1;  // the item whose second draw reads another place; 100 more: whose second draw is not made
int g_otherBuf = -1;   // the item whose draws read the same places of another argument buffer
alignas(16) uint8_t g_argsOther[0x40];
bool g_inst[kN];                // DCS draws something for it
std::vector<uint32_t> g_blocks;
std::vector<uint8_t> g_cb10, g_cb11;

int g_tech = 2;
int __fastcall Tech(const void*) { return g_tech; }
void* __fastcall Mgr(const void*) { return g_mgr; }
void* Dispatch() { return ++g_dispatches, g_dispObj; }
uint64_t __fastcall AskTex(void* t, uint64_t size) { return g_asked.push_back(size ? nullptr : t), 0; }
uint64_t __fastcall AskThrows(void*, uint64_t) { RaiseException(0xE0000ED1u, 0, 0, nullptr); return 0; }
int Of(const void* item) { return static_cast<int>(reinterpret_cast<const Fake*>(static_cast<const uint8_t*>(item) - offsetof(Fake, item)) - g_it); }
uint32_t Place(int i, int lod) { return static_cast<uint32_t>(i * 2 + lod) * 8; }

// DCS's item call: asks for its textures, Apply, draw; one with instances leaves a pixel.
void __fastcall DcsItem(void*, void* item, void*, void*) {
  const int i = Of(item);
  g_calls.push_back(i);
  AskTex(g_tex[i % kTexs].b, 0), AskTex(g_tex[(i + 1) % kTexs].b, 0);
  tholdtest::g_cbv[0] = static_cast<float>(i);
  tholdtest::g_vbNow = rig::g.vb, tholdtest::g_drawArg = 0;
  if (i == g_nothing) return;
  if (g_inside) g_inside(i);
  eiskip::ApplyHook(tholdtest::g_pass, 0, nullptr, 0);
  for (int l = 0; l < 2; ++l)
    if (const uint32_t* e = g_table + i * 12 + l * 4; !(l && g_elsewhere == 100 + i) && e[0] < 256 && g_bits[e[0] >> 5] >> (e[0] & 31) & 1)
      eiskip::IndHook(rig::g_renderer.data(), 0, reinterpret_cast<uint64_t>(&tholdtest::g_shader), 4, reinterpret_cast<uint64_t>(i == g_otherBuf ? g_argsOther : g_argsObj), e[3] + tholdtest::g_drawArg + (i == g_elsewhere && l), 0, 0);
  if (!g_inst[i]) return;
  const D3D11_BOX box{static_cast<UINT>(i), 0, 0, static_cast<UINT>(i) + 1, 1, 1};
  const uint32_t px = 0xff000000u + static_cast<uint32_t>(i);
  rig::g.ctx->UpdateSubresource(rig::g.rt[0], 0, &box, &px, 4, 4);
}
void __fastcall DcsTerr(void*, int, void*, uint32_t) {
  const size_t at = g_frame == ~0ull ? 0 : static_cast<size_t>(g_ord) * static_cast<size_t>(g_perCall) % kN;
  // its list: the first group is skipped, the second holds the first three records (one without an item), the third the rest
  memset(g_groups, 0, sizeof(g_groups)), memset(g_recs, 0, sizeof(g_recs)), memset(g_skips, 0, sizeof(g_skips));
  P(g_matOther, g_vtOther), P(g_itOther + 8, g_matOther), P(g_itSeen + 8, g_it[0].mat), g_itSeen[0xa0] = 1, U(g_itSeen + 0xb8, 1), memset(g_itSeen + 0xdc, 1, 37), memset(g_itOther + 0xdc, 1, 37), memset(g_matOther + 0x1f0, 0xff, 8);
  if (g_overHow) g_overHow();
  size_t n = 0;
  auto add = [&](const void* item) { P(g_recs[n++] + tahead::kRecItem, item); };
  add(nullptr);
  for (size_t i = at; i < at + static_cast<size_t>(g_perCall) && i < kN; ++i) {
    if (static_cast<int>(i) == g_unseenAt) add(g_itOther);
    add(g_it[i].item);
  }
  if (g_behind != bNone) add(g_behind == bUnseen ? g_itOther : g_itSeen);
  const size_t cut[][2] = {{0, n}, {0, 3}, {3, n}};
  for (size_t g = 0; g < 3; ++g) P(g_groups + g * tahead::kGroupSize + tahead::kGroupItems, g_recs[cut[g][0]]), P(g_groups + g * tahead::kGroupSize + tahead::kGroupItems + 8, g_recs[cut[g][1]]);
  P(g_self + tahead::kGroups, g_groups), P(g_self + tahead::kGroups + 8, g_groups + sizeof(g_groups));
  g_skips[0] = 1, P(g_ctxObj + tahead::kCtxSkip, g_skips);
  for (size_t i = at; i < at + static_cast<size_t>(g_perCall) && i < kN; ++i) {
    U(g_ctxObj + 0x358, static_cast<uint32_t>(i) + 0x3f800000u);
    if (g_before) g_before(static_cast<int>(i));
    tslots::ItemHook<1>(g_it[i].mat, g_it[i].item, g_ctxObj, i == 5 && g_viewAt5 ? const_cast<void*>(g_viewAt5) : g_view);
  }
  if (g_tail) g_tail();
}
// An item of another class: its pass, its state, its draw.
alignas(16) uint8_t g_passOther[0x100];
void Unseen(UINT ref) {
  eiskip::ApplyHook(g_passOther, 0, nullptr, 0);
  rig::g.ctx->OMSetDepthStencilState(nullptr, ref), rig::g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
}

eilist::CamKey Key() {
  eilist::CamKey k;
  k.lodZero[0] = 100, k.lodZero[1] = 20, k.lodZero[2] = -50, k.origin[0] = 96, k.rtLights = 7, k.factor = 2.1652f;
  return k;
}
void SetCam(const eilist::CamKey& k) {
  g_cb10.assign(eoracle::kCb10Bytes, 0), g_cb11.assign(eoracle::kCb11Bytes, 0);
  memcpy(&g_cb10[144], k.lodZero, 12), memcpy(&g_cb10[792], &k.rtLights, 4);
  memcpy(&g_cb11[560], k.origin, 12), memcpy(&g_cb11[704], &k.ortho, 4), memcpy(&g_cb11[708], &k.orthoDist, 4), memcpy(&g_cb11[992], &k.factor, 4);
}
std::vector<uint32_t> File(const std::vector<eilist::Place>& more = {}) {  // items with an odd number are proven, both levels
  std::vector<eilist::Place> p;
  for (int i = 0; i < kN; ++i)
    for (int l = 0; l < 2; ++l) p.push_back({Place(i, l), static_cast<uint32_t>(1000 + i * 2 + l), static_cast<uint32_t>(i & 1)});
  p.insert(p.end(), more.begin(), more.end());
  std::vector<uint8_t> harmless(100, 1);
  harmless[50] = 0;
  // DCS's tables: type 50 has a level up to 100 (217 m at this zoom) whose bucket is the one of item 1, a proven one; type 49 one of item 0
  eoracle::Obj obj[100] = {};
  eoracle::Lod lod[2] = {};
  for (int i = 0; i < 2; ++i) {
    eoracle::Obj& o = obj[50 - i];
    o.lodsMaxFar = 100, o.lodCount = 1, o.lodStart = i, o.lightIndex = -1;
    lod[i].d[3] = 100, lod[i].mask = -1, lod[i].iFragment = i ? 1000 : 1002;
  }
  std::vector<uint32_t> tab[3];
  tab[0].resize(1600), memcpy(tab[0].data(), obj, 6400), tab[1].resize(24), memcpy(tab[1].data(), lod, 96);
  return eilist::Write(kGen, p, {{Key(), 1, {0x0000ffffu, 1u}}}, harmless, eilist::kSubSeen | eilist::kGroundSeen, tab);
}
// DCS's buffers of a chain: real ones, behind stand-ins of dx11backend's objects, written through the guard's own hooks.
enum Buf : int { bObj, bLod, bInst, bBlk, bList, bSub, bObjs, bGround, bOther, bMain, bCb10, bCb11, bufs };
ID3D11Buffer* g_b[bufs];
ID3D11ShaderResourceView* g_sv[bufs];
ID3D11ShaderResourceView *g_instLater = nullptr, *g_objsLater = nullptr, *g_objLater = nullptr;
ID3D11UnorderedAccessView *g_mainU = nullptr, *g_otherU = nullptr;
alignas(16) uint8_t g_bo[bufs][0x60];
bool g_took = true, g_mapsItself = false, g_send = true;  // DCS's update says yes; a dynamic buffer; the block list is uploaded
int g_parser = 0;                                         // its address stands for the parser's shader
std::function<void()> g_mid;                              // the other producers of the chain
ID3D11ComputeShader* Parser() { return reinterpret_cast<ID3D11ComputeShader*>(&g_parser); }
void* __fastcall DcsMap(void*, int) { return nullptr; }
bool __fastcall DcsSb(void* self, uint32_t, const void*, int32_t) { return (g_mapsItself ? eiguard::SbMap(self, 0) : nullptr), g_took; }
bool g_tookCb = true;
bool __fastcall DcsCb(void*, const void*, int32_t) { return g_tookCb; }
int g_passed = 0;
void* __fastcall DcsCbMap(void*, void*, void*, void*) { return ++g_passed, nullptr; }
void __fastcall DcsCopy(void*, const void*, const void*) { ++g_passed; }
void __fastcall DcsCopyPart(void*, const void*, const void*, int a, int b, int c) { g_passed += a == 1 && b == 2 && c == 3; }
bool __fastcall DcsCount(void*, const void*, uint32_t at) { return g_passed += at == 12, true; }
void Up(Buf b, uint32_t off, const void* p, size_t n) { eiguard::SbUpdate(g_bo[b], off, p, static_cast<int32_t>(n)); }
void UpObjs(std::initializer_list<int32_t> types) {
  std::vector<uint8_t> v(types.size() * 52);
  size_t i = 0;
  for (int32_t t : types) memcpy(&v[i++ * 52 + 36], &t, 4);
  Up(bObjs, 0, v.data(), v.size());
}
bool MakeBufs() {
  const struct {
    UINT stride, n, bind;
  } how[bufs] = {{64, 8, 0}, {48, 8, 0}, {32, 128 * 64, 0}, {20, 64, 0}, {4, 64, 0}, {76, 4, 0}, {52, 16, 0}, {32, 16, 0}, {20, 16, D3D11_BIND_UNORDERED_ACCESS}, {64, 16, D3D11_BIND_UNORDERED_ACCESS}, {0, 1280, 0}, {0, 2176, 0}};
  bool ok = true;
  for (int i = 0; i < bufs; ++i) {
    D3D11_BUFFER_DESC d{how[i].stride ? how[i].stride * how[i].n : how[i].n, D3D11_USAGE_DEFAULT, how[i].stride ? D3D11_BIND_SHADER_RESOURCE | how[i].bind : D3D11_BIND_CONSTANT_BUFFER, 0,
                        how[i].stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0u, how[i].stride};
    ok = ok && SUCCEEDED(rig::g.dev->CreateBuffer(&d, nullptr, &g_b[i])) && (!how[i].stride || SUCCEEDED(rig::g.dev->CreateShaderResourceView(g_b[i], nullptr, &g_sv[i])));
    memset(g_bo[i], 0, sizeof(g_bo[i]));
    P(g_bo[i] + (how[i].stride ? eiguard::kSbBuf : eiguard::kCbBuf), g_b[i]);
  }
  D3D11_SHADER_RESOURCE_VIEW_DESC v{};
  v.Format = DXGI_FORMAT_UNKNOWN, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.FirstElement = 1, v.Buffer.NumElements = 4;
  return ok && SUCCEEDED(rig::g.dev->CreateShaderResourceView(g_b[bGround], &v, &g_instLater)) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(g_b[bObjs], &v, &g_objsLater)) &&
         SUCCEEDED(rig::g.dev->CreateShaderResourceView(g_b[bObj], &v, &g_objLater)) &&
         SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_b[bMain], nullptr, &g_mainU)) && SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_b[bOther], nullptr, &g_otherU));
}
void FreeBufs() {
  for (int i = 0; i < bufs; ++i) {
    if (g_sv[i]) g_sv[i]->Release();
    if (g_b[i]) g_b[i]->Release();
    g_sv[i] = nullptr, g_b[i] = nullptr;
  }
  for (IUnknown* u : {static_cast<IUnknown*>(g_instLater), static_cast<IUnknown*>(g_objsLater), static_cast<IUnknown*>(g_objLater), static_cast<IUnknown*>(g_mainU), static_cast<IUnknown*>(g_otherU)})
    if (u) u->Release();
  g_instLater = g_objsLater = g_objLater = nullptr, g_mainU = g_otherU = nullptr;
}
void Args() {
  g_words.assign(kN * 16, 0);
  for (int i = 0; i < kN; ++i)
    for (int l = 0; l < 2; ++l) {
      g_words[Place(i, l) + 1] = g_inst[i] && !l ? 3u : 0u;
      g_words[Place(i, l) + 7] = static_cast<uint32_t>(1000 + i * 2 + l) | 0x5000000u;  // the upper byte is something else
    }
  rig::g.ctx->UpdateSubresource(g_argsBuf, 0, nullptr, g_words.data(), 0, 0);
}
void Chain();
void Others();
void Unchecked() { g_nSites = 0; }  // no call was made by a check yet
void Checked() {                    // ... and all of them were, a new list's too: it is the one in use now
  for (int i = 0; i < g_nSites; ++i) g_site[i].next = true;
  if (g_cand.load()) Promote();
  Unchecked();
  for (int i = 0; i < 4; ++i) {
    Site* const s = SiteOf(-1, 20, 1);
    s->control = s->compared = true;
  }
  for (int i = 0; i < 4; ++i) g_site[i].frame = perfgov::g_frames.load() - 1000000;
}
bool g_clockStands = true;  // NextFrame
void Build() {
  g_clockStands = true;
  tholdtest::Build();
  thold::g_on = false;
  thold::g_f = thold::Frame{};
  g_dead = false, g_phase = kOff, g_watch = false;
  ResetState();
  g_lines.clear();
  c_read = c_places = c_lost = c_noCopy = 0;
  memset(g_it, 0, sizeof(g_it)), memset(g_ctxObj, 0, sizeof(g_ctxObj)), memset(g_mgr, 0, sizeof(g_mgr)), memset(g_tex, 0, sizeof(g_tex));
  g_rcVt[0] = reinterpret_cast<void*>(&Tech), g_dispVt[11] = reinterpret_cast<void*>(&Mgr), g_texVt[23] = reinterpret_cast<void*>(&AskTex);
  P(g_rcObj, g_rcVt), P(g_dispObj, g_dispVt), P(g_mgr, g_mgrVt), P(g_ctxObj + 0x370, g_rcObj);
  P(g_mgr + 0xe0, g_table), P(g_mgr + 0xe8, g_table + kN * 12), P(g_mgr + 0x210, g_loadedRef), P(g_loadedRef, g_bits), P(g_mgr + 0x370, g_argsObj), P(g_argsObj + 0x20, g_argsBuf);
  eiskip::g_env = tplan::Env{};
  eiskip::g_env.vtInst = g_matVt, eiskip::g_env.tex.texVtbl = g_texVt, eiskip::g_vtMgr = g_mgrVt, eiskip::g_dispatch = &Dispatch;
  memset(g_table, 0xff, sizeof(g_table)), memset(g_bits, 0xff, sizeof(g_bits));
  for (FakeTex& t : g_tex) P(t.b, g_texVt), P(t.b + 0x190, &t), P(t.b + 0x1a0, t.next);
  for (int i = 0; i < kN; ++i) {
    Fake& f = g_it[i];
    memset(f.mat + 0x1f0, 0xff, 8), memset(f.item + 0xdc, 1, 37), f.item[0xa0] = 1;
    P(f.item + 8, f.mat), P(f.mat, g_matVt), P(f.mat + 0x188, f.impl), f.impl[0x10] = 1, P(f.impl + 0x3c8, f.head), P(f.head, f.first);
    U(f.item + 0x108 + 8, static_cast<uint32_t>(i)), U(f.item + 0xb8, 1), P(f.item + 0xc0, f.subs), P(f.subs, f.sub);
    P(f.sub + 0xc8, f.arr9), P(f.sub + 0xe0, f.arr10);
    const int64_t whole = -1;
    memcpy(f.arr9, &whole, 8), P(f.arr9 + 8, g_tex[i % kTexs].b), P(f.arr10, g_tex[(i + 1) % kTexs].b);
    for (uint32_t l = 0; l < 2; ++l) {
      uint32_t* e = g_table + i * 12 + l * 4;
      e[0] = static_cast<uint32_t>(i * 2) + l, e[1] = e[2] = 0, e[3] = Place(i, static_cast<int>(l));
    }
    Plan& p = g_plans[f.impl];
    p.head = f.head, p.first = f.first, p.ok = true, p.req = {Req{0, 0xc8, 0, true}, Req{0, 0xe0, 0, false}};
    g_inst[i] = !(i & 1) && i % 4 == 0;
  }
  memcpy(g_table + kN * 12, g_table + 5 * 12, 48);
  auto l = std::make_unique<eilist::List>();
  Check(!eilist::Read(File(), *l), "empty items skip: the list for the test");
  eiskip::g_list = l.release();
  g_typeAt.assign(eilist::kMaxPlaces / eilist::List::kStep, 0);
  memset(g_passOther, 0, sizeof(g_passOther)), P(g_passOther + 0xc0, g_passOther), g_tech = 2, g_tail = {}, g_behind = bRejected, g_unseenAt = kN, g_overHow = {}, memset(g_view, 0, sizeof(g_view)), g_viewAt5 = nullptr, memset(g_kindsOff, 0, sizeof(g_kindsOff)), g_vtKin[1] = nullptr, memset(g_self, 0, sizeof(g_self)), memset(g_itOther, 0, sizeof(g_itOther)), memset(g_itSeen, 0, sizeof(g_itSeen));
  Checked();
  g_before = {}, g_inside = {}, g_perCall = kN, g_dispatches = 0, g_nothing = -1, g_elsewhere = -1, g_otherBuf = -1, g_asked.clear(), g_calls.clear();
  P(g_argsOther + 0x20, g_argsOther);  // a buffer that is not the pass's
  g_blocks = {3, 7, 32};
  SetCam(Key()), Args();
  const float zero[4] = {};
  rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero), rig::g.ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
  rig::g.ctx->OMSetRenderTargets(1, &rig::g.rtv[0], g_dsv);
  eiskip::g_applyOrig = &tholdtest::FakeApply, eiskip::g_drawOrig = eiskip::g_indOrig = &tholdtest::FakeDraw;
  tslots::g_terrOrig = &DcsTerr, tslots::g_matOrig[0] = tslots::g_matOrig[1] = &DcsItem;
  tslots::g_obs = &eiskip::kObserver;
  g_hookFlags.texDedupe = true, texbind::g_attached = true;
  g_tscUs = 1000;
  eiguard::g_sbUpdate = &DcsSb, eiguard::g_sbMap = &DcsMap, eiguard::g_cbUpdate = &DcsCb;
  eiguard::g_cbMap = &DcsCbMap, eiguard::g_copy = eiguard::g_copyCb = &DcsCopy, eiguard::g_copyPart = &DcsCopyPart, eiguard::g_countTo = &DcsCount, g_passed = 0;
  g_took = g_tookCb = g_send = true, g_mapsItself = false, g_mid = {};
  eolive::fastp::g_varOf[Parser()] = 1;
  eiguard::g_hooked = true;
  eiguard::Begin(kGen);
  Chain(), Others(), UpObjs({3, 49});  // as after the recordings: every buffer is known, and nothing was written to since
}
void Produce(uint8_t kind, std::initializer_list<std::pair<int, ID3D11ShaderResourceView*>> in, UINT x) {
  ID3D11ShaderResourceView* sr[10] = {};
  for (const auto& e : in) sr[e.first] = e.second;
  ID3D11UnorderedAccessView* u[2] = {nullptr, g_mainU};
  ID3D11Buffer* cb[2] = {g_b[bCb10], g_b[bCb11]};
  rig::g.ctx->CSSetConstantBuffers(10, 2, cb);
  eolive::GuardProducer(rig::g.ctx, kind, Parser(), x, sr, u);
}
void Aux1(ID3D11ShaderResourceView* t7, UINT x = 1) { Produce(eolive::kParseAux, {{3, g_sv[bObj]}, {4, g_sv[bLod]}, {7, t7}}, x); }
void Sub() { Produce(eolive::kAsub, {{1, g_sv[bSub]}}, 1); }
void Others() { Aux1(g_sv[bObjs]), Aux1(g_sv[bGround]), Sub(); }
void UpCam() { eiguard::CbUpdate(g_bo[bCb10], g_cb10.data(), static_cast<int32_t>(g_cb10.size())), eiguard::CbUpdate(g_bo[bCb11], g_cb11.data(), static_cast<int32_t>(g_cb11.size())); }
void Parse() { Produce(eolive::kParseBlocks, {{3, g_sv[bObj]}, {4, g_sv[bLod]}, {7, g_sv[bInst]}, {8, g_sv[bBlk]}, {9, g_sv[bList]}}, static_cast<UINT>(g_blocks.size())); }
void Chain() {
  if (g_send) Up(bList, 0, g_blocks.data(), g_blocks.size() * 4);
  UpCam(), Parse();
  if (g_mid) g_mid();
}
// The end of a frame as Present has it: the CPU waits when the GPU is more than three frames behind. Without it this file ran hundreds of frames ahead of a
// WARP that had no core, and a read-back counted as lost (6 of 96 runs under load, 2026-12-22).
constexpr uint64_t kAhead = 3;
ID3D11Query* g_ends[kAhead] = {};
uint64_t g_endN = 0;
void Present() {
  if (!rig::g.ctx) return;
  ID3D11Query*& q = g_ends[g_endN++ % kAhead];
  if (q) {
    while (rig::g.ctx->GetData(q, nullptr, 0, 0) == S_FALSE) Sleep(0);
  } else {
    const D3D11_QUERY_DESC d{D3D11_QUERY_EVENT, 0};
    if (FAILED(rig::g.dev->CreateQuery(&d, &q))) return;
  }
  rig::g.ctx->End(q), rig::g.ctx->Flush();
}
// The tests count frames: a check in them has no time limit (15 s for the control, 45 s in all), or a loaded PC gives a list up that needs 16 tries (night of
// 2026-12-23, shard 3). A test of the limits lets the clock run and sets it back itself; Build stops it again.
void NextFrame() {
  Present(), perfgov::g_frames.fetch_add(1);
  if (g_clockStands && g_started) g_checkT0 = __rdtsc();
}
void Terr() { tslots::TerrHook(g_self, 20, nullptr, 0); }
// One frame in a block with items left out. Returns how many were.
uint64_t OnFrame1() {
  g_phase = kBlocksRun, g_started = true, g_block = kNoise, g_blockT0 = __rdtsc();
  const uint64_t was = g_acc.skipped + g_acc.late;
  g_asked.clear(), g_calls.clear();
  NextFrame(), Chain(), Terr();
  return g_acc.skipped + g_acc.late - was;  // the late one was left out by the loop
}
bool Called(int i) { return std::find(g_calls.begin(), g_calls.end(), i) != g_calls.end(); }
bool Say1(const char* part) {
  for (const std::string& l : g_lines)
    if (l.find(part) != std::string::npos) return true;
  return false;
}

void ListTest() {
  using namespace eilist;
  const std::vector<uint32_t> w = File();
  List l;
  const bool ok = !Read(w, l) && l.places == kN * 2 && l.proven == kN && l.Proven(Place(1, 0)) && l.Proven(Place(39, 1)) && !l.Proven(Place(2, 0)) && !l.Proven(Place(1, 0) + 1) &&
                  !l.Proven(1u << 19) && l.Bucket(Place(3, 1)) == 1007 && l.Bucket(Place(3, 1) + 1) == ~0u && l.Bucket(1u << 19) == ~0u;
  Check(ok, "empty items skip: the list says which places are proven and what bucket each has");
  auto bad = [&](size_t at, uint32_t v) {
    std::vector<uint32_t> x = w;
    x[at] = v;
    return Read(x, l) != nullptr;
  };
  std::vector<uint32_t> cut(w.begin(), w.end() - 1), none;
  const size_t sizes = w.size() - 1600 - 24 - 3;
  Check(l.tab[0].size() == 1600 && l.tab[1].size() == 24 && l.tab[2].empty() && l.buckets.size() == kN && bad(sizes, 1584) && bad(sizes + 1, 23) && bad(sizes + 1, 36) && bad(sizes + 2, 19) && bad(sizes + 2, 1) && !Read(w, l),
        "empty items skip: the list has DCS's tables, whole");
  std::vector<uint32_t> moved = w;
  moved[sizes] = 1588, moved[sizes + 1] = 36;  // as many words, the border between two tables elsewhere
  Check(Read(moved, l) && !Read(w, l),
        "empty items skip: the list has DCS's tables, whole");
  Check(bad(0, 1) && bad(1, 1) && bad(3, 5) && bad(4, 0) && bad(5, 0) && bad(6, 0) && bad(6, 500) && bad(7, 4) && bad(8, 4) && bad(8, 8) && bad(10, 2) && Read(cut, l) && Read(none, l) && Read(w, l) == nullptr,
        "empty items skip: a list that is cut, of another version or with impossible numbers is not used");
  Read(w, l);
  const uint32_t in[] = {0, 15, 32}, out[] = {0, 16}, past[] = {64};
  Check(l.gen == kGen && l.types == 100 && l.Harmless(49) && l.Harmless(99) && !l.Harmless(50) && !l.Harmless(100), "empty items skip: the list says which object types can fill no proven place");
  std::vector<uint32_t> written(8, 0), fits;
  int layout = 1;
  // not a generic lambda: below the function's `using namespace eilist` MSVC loses the module's names in one (C2039, with the
  // precompiled header)
  auto why = [&](const std::function<void(CamKey&)>& set, const uint32_t* b = nullptr, size_t n = 0) {
    CamKey k = Key();
    set(k);
    return Usable(l, k, layout, b ? b : in, b ? n : 3, written, fits);
  };
  auto same = [](CamKey&) {};
  Check(why(same) == kOk && why([](CamKey& k) { k.lodZero[0] += 24.9f; }) == kOk && why([](CamKey& k) { k.rtLights = 12345; }) == kOk, "empty items skip: the proof holds within 25 m");
  Check(why([](CamKey& k) { k.lodZero[0] += 20, k.lodZero[1] += 20; }) == kCell && why([](CamKey& k) { k.lodZero[2] = NAN; }) == kCell, "empty items skip: further away it does not");
  Check(why([](CamKey& k) { k.origin[1] = 1; }) == kOrigin, "empty items skip: nor for another origin");
  Check(why([](CamKey& k) { k.factor = 2.1653f; }) == kZoom && why([](CamKey& k) { k.ortho = 2; }) == kZoom && why([](CamKey& k) { k.orthoDist = 1; }) == kZoom &&
            why([](CamKey& k) { k.rtLights = 0; }) == kZoom,
        "empty items skip: nor for another zoom, projection or light list");
  Check(why(same, out, 2) == kBlock && why(same, past, 1) == kBlock, "empty items skip: nor with a block it did not know");
  written[0] = 1u << 15;
  const bool w1 = why(same) == kWritten && why(same, in, 1) == kOk;
  written[0] = 0, written[1] = 1;
  const bool w2 = why(same) == kWritten && why(same, in, 2) == kOk;
  written.resize(1);
  Check(w1 && w2 && why(same) == kBlock, "empty items skip: nor with a block that was written to since");
  written.assign(8, 0), written[0] = 1u << 15, fits = {1u << 15 | 1u << 16};
  const bool judged = why(same) == kOk && why(same, out, 2) == kOk && why(same, past, 1) == kBlock;
  fits = {1u << 16};
  Check(judged && why(same) == kWritten && why(same, out, 2) == kOk, "empty items skip: ... unless its new content was judged");
  // what is judged: the test of the proof itself, 25 m around its camera, with the zoom of the recording
  auto fit = [&](int type, float x, uint32_t count, size_t words, size_t at = 0) {
    eoracle::Block blk{{x, 20, -50}, 1, count};
    std::vector<uint32_t> i(128 * 8, 0);
    for (int k = 0; k < 128; ++k) i[static_cast<size_t>(k) * 8 + 3] = k == static_cast<int>(at) ? static_cast<uint32_t>(type) : 0xffff;
    return Fits(l, blk, i.data(), words);
  };
  Check(fit(50, 500, 1, 8) && !fit(50, 430, 1, 8) && !fit(50, 100, 1, 8) && fit(49, 100, 1, 8) && fit(0xffff, 100, 1, 8), "empty items skip: a new block fits when none of its instances can fill a proven place, 25 m further too");
  Check(!fit(50, 100, 128, 1024, 127) && fit(50, 100, 127, 1024, 127) && !fit(49, 100, 128, 1016) && fit(50, 100, 0, 0) && !fit(50, 100, 4000, 1024, 127), "empty items skip: ... all of its instances count, and one nobody saw is none");
  {
    List away = l;
    away.cams.push_back(away.cams[0]), away.cams[1].k.lodZero[0] += 300;
    const eoracle::Block blk{{500, 20, -50}, 1, 1};
    const uint32_t one[8] = {0, 0, 0, 50};
    away.cams[0].layout = l.cams[0].layout;
    Check(Fits(l, blk, one, 8) && !Fits(away, blk, one, 8), "empty items skip: ... for each recorded camera");
  }
  fits.clear(), written.assign(8, 0), layout = 0;
  const bool other = why(same) == kLayout;
  layout = -1;
  Check(other && why(same) == kLayout, "empty items skip: nor for a parser that reads the instances another way");
}

void Items() {
  Build();
  const uint64_t n = OnFrame1();
  bool right = n == kN / 2 && g_asked.size() == kN * 2 + 2;  // the last one is drawn after all, and asks once more
  for (int i = 0; i < kN; ++i) {
    right = right && Called(i) == (!(i & 1) || i == kN - 1);
    right = right && g_asked[static_cast<size_t>(i) * 2] == g_tex[i % kTexs].b && g_asked[static_cast<size_t>(i) * 2 + 1] == g_tex[(i + 1) % kTexs].b;
  }
  Check(right, "empty items skip: proven items are left out, the others drawn, the textures asked for all the same and in DCS's order");
  Check(g_acc.late == 1 && g_calls.back() == kN - 1, "empty items skip: an item left out at the end of the loop is drawn after it");
  Check(g_acc.reqs == kN && g_dispatches == 1, "empty items skip: DCS's getters are asked once a render call");
  Build();
  g_perCall = kN - 1;
  Check(OnFrame1() == kN / 2 - 0 - 1 && g_acc.late == 0, "empty items skip: a loop that ends on a drawn item needs no late call");

  // what stands behind an item in DCS's list
  Build();
  g_behind = bNone;
  Check(OnFrame1() == kN / 2 - 1 && !g_acc.late && !g_acc.cut && g_acc.why[kBehind] == 1 && Called(kN - 1) && g_calls.back() == kN - 1 && !Called(1) && !Called(3), "empty items skip: the last item of the list is DCS's, in its place");
  Build();
  g_behind = bUnseen, g_tail = [] { Unseen(9); };
  Check(OnFrame1() == kN / 2 - 1 && !g_acc.late && !g_acc.cut && g_acc.other == 1 && g_acc.why[kBehind] == 1 && Called(kN - 1), "empty items skip: an item in front of one of another class is DCS's");
  Build();
  g_unseenAt = 8, g_before = [](int i) { if (i == 8) Unseen(9); };
  Check(OnFrame1() == kN / 2 - 1 && g_acc.why[kBehind] == 1 && Called(7) && !Called(5) && !Called(9) && !g_acc.cut && g_acc.late == 1, "empty items skip: ... also in the middle");
  Build();
  tslots::g_terrOrig = [](void*, int a, void* b, uint32_t c) { DcsTerr(nullptr, a, b, c); };
  {
    Walk w;
    Pass p;
    w.self = g_self, w.view = g_view, w.shading = 20, w.levels = ~0u;
    DcsTerr(nullptr, 0, nullptr, 0);
    const bool read = PassRaw(g_ctxObj, p);
    const bool other = read && !SeenBehind(w, g_itSeen + 1, g_ctxObj, p) && !w.next && !w.group && SeenBehind(w, g_it[4].item, g_ctxObj, p) && w.group == 2 && !SeenBehind(w, g_it[4].item, g_ctxObj, p) && SeenBehind(w, g_it[5].item, g_ctxObj, p);
    Check(other, "empty items skip: an item that is not in the list is DCS's, and the place in the list is kept");
    w.view = nullptr;
    Check(!SeenBehind(w, g_it[6].item, g_ctxObj, p), "empty items skip: without DCS's view nothing is known of the next item");
  }
  // an item that DCS passes over for certain is looked past: here one of another class of the family, in front of item 8
  const std::function<void()> over[] = {[] {}, [] { memset(g_matOther + 0x1f0, 0, 8), g_matOther[0x1f0] = 4; }, [] { memset(g_matOther + 8 + 16, 0xff, 8); }, [] { g_itOther[0xdc + 2] = 0; }, [] { U(g_itOther + 0x24, 3); }};
  for (int kin = 0; kin < 2; ++kin)
    for (int i = 0; i < 5; ++i) {
      Build();
      memset(g_matOther, 0, sizeof(g_matOther));
      g_unseenAt = 8, g_overHow = over[i], g_vtKin[1] = kin ? g_vtOther : nullptr;
      if (i == 4) memset(g_self + 0x810, 0xff, 8);  // one level in the list, number 0
      const uint64_t n = OnFrame1();
      Check((kin && i) || i == 4 ? n == kN / 2 && !Called(7) && !g_acc.why[kBehind] : n == kN / 2 - 1 && Called(7) && g_acc.why[kBehind] == 1, "empty items skip: an item DCS passes over for certain does not count as the one behind, if its class is known");
    }
  Build();
  g_overHow = [] { g_itSeen[0xdc + 2] = 0; };
  Check(OnFrame1() == kN / 2 - 1 && g_acc.why[kBehind] == 1 && Called(kN - 1), "empty items skip: ... nor does one of a seen class");
  Build();
  g_overHow = [] { U(g_itSeen + 0x108 + 8, ~0u); };
  Check(OnFrame1() == kN / 2 - 1 && g_acc.why[kBehind] == 1, "empty items skip: ... nor an Instancer2 without a number");
  // each test of DCS's loop, on the item behind the last one (round 20261217-1316: 29 items had stood in front of one DCS passed over)
  {
    struct Last {
      const char* what;
      std::function<void()> set;
      uint64_t left, behind;
    };
    auto seen = [](std::function<void()> f) { return [f] { g_overHow = f; }; };
    const Last last[] = {
        {"its level is switched off in the view", seen([] { U(g_itSeen + 0x24, 5), g_view[0x253 + 5] = 1; }), kN / 2 - 1, 1},
        {"another level is", seen([] { U(g_itSeen + 0x24, 5), g_view[0x253 + 6] = 1; }), kN / 2, 0},
        {"a level past the view's ten", seen([] { U(g_itSeen + 0x24, 10), g_view[0x253 + 10] = 1; }), kN / 2, 0},
        {"its kind is switched off in the view", seen([] { U(g_itSeen + 0x20, 7), g_self[0x748] = 1, g_view[0x1bc + 7] = 1; }), kN / 2 - 1, 1},
        {"... which counts where the renderable asks for it", seen([] { U(g_itSeen + 0x20, 7), g_view[0x1bc + 7] = 1; }), kN / 2, 0},
        {"its kind is switched off in the renderable", seen([] { U(g_itSeen + 0x20, 7), P(g_self + 0x780, g_kindsOff), g_kindsOff[7] = 1; }), kN / 2 - 1, 1},
        {"another kind is", seen([] { U(g_itSeen + 0x20, 8), P(g_self + 0x780, g_kindsOff), g_kindsOff[7] = 1; }), kN / 2, 0},
        {"the view has Instancer2 switched off", [] { U(g_view + 0x8b0, 1); }, 0, kN / 2},
        {"neither type of it is loaded", [] { g_bits[0] &= ~(3u << 4), g_overHow = [] { U(g_itSeen + 0x110, 2); }; }, kN / 2 - 1, 1},
        {"one type of it is loaded", [] { g_bits[0] &= ~(1u << 4), g_overHow = [] { U(g_itSeen + 0x110, 2); }; }, kN / 2, 0},
        {"its number is past the table", seen([] { U(g_itSeen + 0x110, kN); }), kN / 2 - 1, 1},
        {"a type number nobody has", [] { g_table[2 * 12] = 1u << 24, g_overHow = [] { U(g_itSeen + 0x110, 2); }; }, kN / 2 - 1, 1},
        {"it may not be loaded", seen([] { g_itSeen[0xa0] = 0; }), kN / 2 - 1, 1},
        {"it has conditions of its own", seen([] { P(g_itSeen + 0x78, g_itSeen); }), kN / 2 - 1, 1},
        {"its call draws nothing", seen([] { U(g_itSeen + 0xb8, 0); }), kN / 2 - 1, 1},
        {"a MetaMaterial without a number to draw", seen([] { static void* mv[4]; eiskip::g_env.vtMat = mv, P(g_matOther, mv), P(g_itSeen + 8, g_matOther); }), kN / 2 - 1, 1},
        {"a MetaMaterial that draws", seen([] { static void* mv[4]; eiskip::g_env.vtMat = mv, P(g_matOther, mv), P(g_matOther + 0x188, g_it[0].impl), P(g_itSeen + 8, g_matOther), U(g_itSeen + 0xd8, 1); }), kN / 2, 0},
        {"one in the middle may be passed over, the one behind it is certain", [] { g_it[8].item[0xa0] = 0; }, kN / 2, 0},
        {"... the one behind it is of another class", [] { g_it[8].item[0xa0] = 0, g_unseenAt = 9; }, kN / 2 - 1, 1},
        {"another view in the middle of the loop", [] { static uint8_t v[0x900]; g_viewAt5 = v; }, 2, kN / 2 - 2},
    };
    for (const Last& c : last) {
      Build();
      c.set();
      const uint64_t n = OnFrame1(), b = g_acc.why[kBehind];
      const std::string what = std::string("empty items skip: the item behind: ") + c.what;
      Check(n == c.left && b == c.behind && !g_dead.load(), what.c_str());
      if (n != c.left || b != c.behind) printf("   left out %llu, behind %llu\n", static_cast<unsigned long long>(n), static_cast<unsigned long long>(b));
    }
  }
  // DCS runs its loop once for each level in its list
  static uint32_t lv[2] = {5, 6};
  for (int n = 0; n < 3; ++n) {
    Build();
    P(g_self + 0x790, lv), P(g_self + 0x798, lv + n);
    for (Fake& f : g_it) U(f.item + 0x24, 5);
    g_overHow = [] { U(g_itSeen + 0x24, 5); };
    Check(OnFrame1() == (n < 2 ? kN / 2 : 0) && (n < 2 || g_acc.why[kNumber] == 1), "empty items skip: with several levels DCS runs its loop again: nothing is left out");
  }
  // DCS passes over the one behind, and then: an item of another class (round 20261217-0523)
  Build();
  g_tail = [] { Unseen(9); };
  const uint64_t tail = OnFrame1();
  Check(tail == kN / 2 && !g_acc.late && g_acc.other == 1 && !Called(kN - 1) && !g_dead.load(), "empty items skip: when another class's item is drawn behind it, the last one left out is not drawn after the loop");
  Check(g_acc.cut == 1, "empty items skip: ... and that is counted");
  Build();
  g_tail = [] { P(g_passOther + 0xd8, g_passOther), P(g_passOther + 0xc0, nullptr), Unseen(9); };
  Check(OnFrame1() == kN / 2 && g_acc.late == 1 && g_acc.other == 1 && g_calls.back() == kN - 1, "empty items skip: ... a compute pass does not stand for it");
  Build();
  g_before = [](int i) { if (i == kN - 1) Unseen(9); };
  Check(OnFrame1() == kN / 2 && g_acc.late == 1 && g_acc.other == 1, "empty items skip: ... nor does one in front of it");
  // an item that applies nothing leaves the state of the one before it, as in DCS
  Build();
  P(g_it[38].item + 0xb8, nullptr), g_nothing = 38, g_perCall = kN - 1;
  Check(OnFrame1() == kN / 2 - 1 && g_acc.late == 1 && Called(38) && g_calls.back() == 37, "empty items skip: an item that applies nothing does not stand for the one left out before it");
  Build();
  Call none;
  none.next = &DcsItem;
  Applied(none, reinterpret_cast<const uint8_t*>(8));
  Check(g_dead.load() && Say1("a read failed"), "empty items skip: a pass that cannot be read ends it");
  // Codex review 2026-12-21
  Build();
  g_texVt[23] = reinterpret_cast<void*>(&AskThrows);
  Check(OnFrame1() == 0 && g_dead.load() && Say1("a texture request failed") && g_calls.size() == kN && Called(1), "empty items skip: an item whose texture request fails is DCS's, and so is every one after it");
  Build();
  g_mid = [] { eiguard::Break("a test"); };
  Check(OnFrame1() == 0 && g_calls.size() == kN && g_acc.missed == 1 && !g_dead.load(), "empty items skip: the guard breaks off after the chain was taken: nothing of it is left out");
  Build();
  g_before = [](int i) { if (i == 20) eiguard::Break("a test"); };
  const uint64_t half = OnFrame1();
  Check(half == 10 && !Called(19) && Called(21) && Called(39), "empty items skip: ... and in the middle of the loop, nothing from there on");
  Build();
  g_phase = kBlocksRun, g_started = true, g_block = kNoise, g_acc = Acc{}, g_acc.cut = 3, g_blockT0 = __rdtsc() - static_cast<uint64_t>(0.6 * g_tscUs * 1e6);
  NextFrame(), Step();
  Check(g_acc.t0 && g_acc.cut == 3 && !g_acc.frames, "empty items skip: the time of a block starts after half a second, its cut= counts from its start");
  // every technique DCS has: the cascades are number 20
  for (const int tech : {20, 36, 37}) {
    Build();
    g_tech = tech;
    for (int i = 0; i < kN; ++i) {
      U(g_it[i].item + 0x110, ~0u);
      if (tech < 37) U(g_it[i].item + 0x108 + tech * 4, static_cast<uint32_t>(i));
    }
    const uint64_t n = OnFrame1();
    Check(tech < 37 ? n == kN / 2 : !n && g_acc.why[kNumber] == 1 && g_calls.size() == kN, "empty items skip: an item has a number for each of DCS's 37 techniques, and no more");
  }

  struct Case {
    const char* what;
    std::function<void()> set;
    int item;  // the one that must be drawn now; -1: all of them
  };
  static uint8_t other[0x200];
  static void* otherVt[32];
  otherVt[23] = reinterpret_cast<void*>(&AskTex), P(other, otherVt), P(other + 0x190, other);  // all as it should be but its class
  const Case cases[] = {
      {"empty items skip: one level with a place that is not proven", [] { g_table[5 * 12 + 4 + 3] = Place(4, 0); }, 5},
      {"empty items skip: a number past the table", [] { U(g_it[5].item + 0x110, kN); }, 5},
      {"empty items skip: no number for this pass", [] { U(g_it[5].item + 0x110, ~0u); }, 5},
      {"empty items skip: no instances wanted", [] { U(g_it[5].item + 0xb8, 0); }, 5},
      {"empty items skip: no technique for this pass", [] { memset(g_it[5].mat + 8 + 16, 0xff, 8); }, 5},
      {"empty items skip: both levels switched off", [] { g_bits[0] &= ~(3u << 10); }, 5},
      {"empty items skip: a type number nobody has", [] { g_table[5 * 12] = 0xffffffffu; }, 5},
      {"empty items skip: a shader with a parameter nobody read", [] { g_plans[g_it[5].impl].ok = false; }, 5},
      {"empty items skip: a shader that is not ready", [] { g_it[5].impl[0x10] = 0; }, 5},
      {"empty items skip: no values for the shader", [] { P(g_it[5].subs, nullptr); }, 5},
      {"empty items skip: another class of texture", [] { P(g_it[5].arr10, other); }, 5},
      {"empty items skip: a texture whose load has finished",
       [] {
         static uint8_t t[0x1c0], set[0x60];
         memset(t, 0, sizeof(t)), memset(set, 0, sizeof(set));
         P(t, g_texVt), P(t + 0x1a0, set), U(set + 0x40, 5), P(set + 0x20, set);
         P(g_it[5].arr9 + 8, t);
       },
       5},
      {"empty items skip: a texture without its next set",
       [] {
         static uint8_t t[0x1c0];
         memset(t, 0, sizeof(t)), P(t, g_texVt), P(g_it[5].arr10, t);
       },
       5},
      {"empty items skip: a material of another class", [] { P(g_it[5].mat, other); }, 5},
      {"empty items skip: another pass object in the middle of the loop",
       [] {
         static uint8_t rc2[16];
         P(rc2, g_rcVt);
         g_before = [](int i) { P(g_ctxObj + 0x370, i == 5 ? rc2 : g_rcObj); };
       },
       5},
      {"empty items skip: an instance manager of another class", [] { P(g_mgr, g_rcVt); }, -1},
      {"empty items skip: a manager without its arguments", [] { P(g_mgr + 0x370, nullptr); }, -1},
  };
  for (const Case& c : cases) {
    Build();
    c.set();
    const uint64_t left = OnFrame1();
    const bool ok = c.item < 0 ? left == 0 && g_calls.size() == kN : left == kN / 2 - 1 && Called(c.item) && !Called(7);
    Check(ok && !g_dead.load(), c.what);
    P(g_mgr, g_mgrVt);
  }
  Build();
  g_bits[0] &= ~(1u << 10), g_table[5 * 12 + 3] = Place(4, 0);
  Check(OnFrame1() == kN / 2 && !Called(5), "empty items skip: a level DCS does not draw need not be proven");
  Build();
  g_it[5].arr9[0] = 4, memset(g_it[5].arr9 + 1, 0, 7);
  U(g_tex[2].next + 0x40, 5), P(g_tex[2].next + 0x20, g_tex[2].next);
  memset(g_tex[2].b + 0x190, 0, 8), P(g_it[5].arr10, nullptr);  // a numbered view is never exchanged; no texture: nothing to ask
  const uint64_t left = OnFrame1();
  Check(left < kN / 2 && !Called(5) && std::count(g_asked.begin(), g_asked.end(), nullptr) == 0, "empty items skip: a numbered view and an empty parameter are read as DCS reads them");
  Build();
  tslots::g_matOrig[0] = &DcsItem;
  tslots::g_terrOrig = [](void*, int, void*, uint32_t) { tslots::ItemHook<0>(g_it[5].mat, g_it[5].item, g_ctxObj, nullptr); };
  Check(OnFrame1() == 0 && Called(5), "empty items skip: only instanced items are left out");
}

void Chains() {
  struct Case {
    const char* what;
    std::function<void()> set;
    eilist::Why why;
  };
  const Case cases[] = {
      {"empty items skip: a camera that moved away stops it", [] { auto k = Key(); k.lodZero[0] += 26; SetCam(k); }, eilist::kCell},
      {"empty items skip: another origin stops it", [] { auto k = Key(); k.origin[2] = 4; SetCam(k); }, eilist::kOrigin},
      {"empty items skip: another zoom stops it", [] { auto k = Key(); k.factor = 3; SetCam(k); }, eilist::kZoom},
      {"empty items skip: a new block stops it", [] { g_blocks.push_back(40); }, eilist::kBlock},
      {"empty items skip: an upload nobody saw stops it", [] { g_send = false; }, eilist::kNoInput},
      {"empty items skip: a camera nobody saw stops it", [] { g_cb11.resize(100); }, eilist::kNoInput},
  };
  for (const Case& c : cases) {
    Build();
    c.set();
    Check(OnFrame1() == 0 && g_calls.size() == kN && g_acc.chains[c.why] == 1 && !g_dead.load(), c.what);
  }
  Build();
  OnFrame1();
  const uint64_t one = g_acc.skipped;
  auto k = Key();
  k.factor = 3, SetCam(k), Chain(), Terr();
  const bool second = g_acc.skipped == one;
  SetCam(Key()), Chain(), Terr();
  const bool third = g_acc.skipped == one * 2;
  NextFrame(), Terr();
  Check(second && third && g_acc.skipped == one * 2, "empty items skip: each chain is asked for itself, and a new frame starts without one");
  Build();
  g_phase = kBlocksRun, g_started = true, g_block = kNoise + 1, g_blockT0 = __rdtsc();
  NextFrame(), Chain(), Terr();
  Check(g_acc.skipped == 0 && g_calls.size() == kN && g_acc.loop > 0 && !g_watch.load(), "empty items skip: a block without is DCS alone, timed the same way");
  int on = 0;
  bool order = true;
  for (int b = 0; b < kBlocks; ++b) on += BlockOn(b), order = order && (b >= kNoise || !BlockOn(b));
  for (int q = 0; q < kQuads; ++q) order = order && BlockOn(kNoise + q * 4) && !BlockOn(kNoise + q * 4 + 1) && !BlockOn(kNoise + q * 4 + 2) && BlockOn(kNoise + q * 4 + 3);
  Check(order && on == kQuads * 2, "empty items skip: the blocks stand in the order the reader expects");
}

void Ends() {
  struct Case {
    const char* what;
    std::function<void()> set;
  };
  const Case cases[] = {
      {"empty items skip: a mission event ends it", [] { eiskip::NoteMission(); }},
      {"empty items skip: StreamDedupe off ends it", [] { g_hookFlags.texDedupe = false; }},
      {"empty items skip: StreamDedupe without its hook ends it", [] { texbind::g_attached = false; }},
      {"empty items skip: a fault ends it", [] { P(g_it[5].sub + 0xc8, reinterpret_cast<void*>(8)); }},
  };
  for (const Case& c : cases) {
    Build();
    const bool ran = OnFrame1() == kN / 2;
    c.set();
    OnFrame1();
    const bool dead = g_dead.load();
    const uint64_t more = OnFrame1();
    Check(ran && dead && more == 0 && g_calls.size() == kN && Say1("KILLED"), c.what);
  }
  Build();
  eiskip::NoteMission();
  g_dead = false, g_phase = kOff;
  Check(!eiskip::Wanted(), "empty items skip: off, nothing is wanted");
  // the counts under the items left out
  auto back = [](std::function<void()> set) {
    Build();
    set();
    for (int i = 0; i < 24 && !g_dead.load(); ++i) OnFrame1(), gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
    return g_dead.load();
  };
  // the last copies are judged before the end is said
  Build();
  OnFrame1();
  g_back[0].used = true, g_back[0].waits = 0;
  D3D11_BUFFER_DESC sd{kN * 64, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  if (g_back[0].st) g_back[0].st->Release();
  rig::g.dev->CreateBuffer(&sd, nullptr, &g_back[0].st);
  g_back[0].bytes = sd.ByteWidth, g_back[0].places = {Place(7, 0)}, g_back[0].buckets = {g_list.load()->Bucket(Place(7, 0))}, g_inst[7] = true, Args();
  rig::g.ctx->CopyResource(g_back[0].st, g_argsBuf);
  g_phase = kDrain;
  for (int i = 0; i < 300 && g_phase.load() == kDrain && !g_dead.load(); ++i) NextFrame(), Chain(), Terr(), gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
  Check(g_dead.load() && Say1("a count other than 0"), "empty items skip: the last copies are judged before it is done");
  Build();
  g_phase = kDrain;
  NextFrame(), Chain(), Terr();
  Check(g_phase.load() == kDone && !g_dead.load(), "empty items skip: with no copy left it is done");
  int hit[8] = {}, every[4] = {};
  for (uint64_t i = 0; i < 8000; ++i)
    if (Sampled(i)) ++hit[i % 8], ++every[0];
  Check(*std::min_element(hit, hit + 8) > 80 && every[0] > 900 && every[0] < 1100, "empty items skip: one frame in eight is read back, in no fixed step");
  // a place DCS gives to another type
  Build();
  const uint64_t had = OnFrame1();
  g_table[7 * 12] = 15;
  const uint64_t moved = OnFrame1();
  Check(had == kN / 2 && moved == kN / 2 - 1 && !g_dead.load(), "empty items skip: a place whose type has changed is DCS's");
  const bool good = !back([] {}) && c_read.load() >= 1 && c_places.load() >= 1 * kN;
  Check(good, "empty items skip: one frame in eight the counts under the items left out are read back, all 0");
  Check(back([] { g_inst[7] = true, Args(); }) && Say1("a count other than 0"), "empty items skip: one count other than 0 ends it");
  Check(back([] { g_words[Place(7, 1) + 7] = 5, rig::g.ctx->UpdateSubresource(g_argsBuf, 0, nullptr, g_words.data(), 0, 0); }) && Say1("another bucket"),
        "empty items skip: another bucket at a place ends it");
  const eilist::List* l = eiskip::g_list.load();
  Check(Judge(*l, {Place(7, 0)}, g_words.data(), Place(7, 0) + 7) != nullptr && !Judge(*l, {Place(7, 0)}, g_words.data(), Place(7, 0) + 8),
        "empty items skip: a place past the end of the buffer is not read");
  // another thread
  Build();
  OnFrame1();
  const uint64_t was = g_acc.items, rendered = g_acc.calls;
  g_calls.clear();
  std::thread([] { Terr(); }).join();
  Check(g_calls.size() == kN && g_acc.items == was && g_acc.calls == rendered, "empty items skip: a terrain call of another thread only passes on");
  Build();
  static int from = 0;
  from = 0;
  g_before = [](int i) {
    if (i == 4) std::thread([] { tslots::ItemHook<1>(g_it[5].mat, g_it[5].item, g_ctxObj, nullptr), from = Called(5); }).join();
  };
  Check(OnFrame1() == kN / 2 && from == 1, "empty items skip: an item call of another thread only passes on");
}

// [D3D] PayloadLean kPlGuard: the watch takes its buffers (a chain after Begin) while another thread is inside one of the hooks, or has just left it.
void ChainBesideHook(bool inside) {
  const uint32_t lean = g_payloadLean.load();
  SetPayloadLean(kPlGuard);
  std::atomic<bool> in{false}, go{false};
  std::thread t([&] {
    {
      eiguard::InHook h;
      if (inside) in = true;
      while (inside && !go) Sleep(0);
    }
    in = true;
  });
  while (!in) Sleep(0);
  eiguard::Begin(kGen), Chain();
  go = true, t.join();
  g_payloadLean = lean;
}
// The proof still holds only while DCS wrote to nothing it read and no producer brings in what it does not know (empty_item_guard.h).
void Guard() {
  static const uint32_t zeros[2048] = {};
  struct Case {
    const char* what;
    std::function<void()> set;
    eilist::Why why;
  };
  const Case cases[] = {
      {"empty items guard: a write to a buffer the proof never read", [] { Up(bOther, 0, zeros, 20); }, eilist::kOk},
      {"empty items guard: the table entry of a block not listed", [] { Up(bBlk, 8 * 20, zeros, 20); }, eilist::kOk},
      {"empty items guard: the table entry of a listed block", [] { Up(bBlk, 7 * 20, zeros, 20); }, eilist::kWritten},
      {"empty items guard: several entries at once, the listed one last", [] { Up(bBlk, 5 * 20, zeros, 60); }, eilist::kWritten},
      {"empty items guard: a few bytes of a listed entry", [] { Up(bBlk, 32 * 20 + 16, zeros, 4); }, eilist::kWritten},
      {"empty items guard: the instances of a block not listed", [] { Up(bInst, 8 * 4096, zeros, 4096); }, eilist::kOk},
      {"empty items guard: the instances of a listed block", [] { Up(bInst, 32 * 4096 + 4064, zeros, 32); }, eilist::kWritten},
      {"empty items guard: a write that runs into a listed block's instances", [] { Up(bInst, 6 * 4096, zeros, 4100); }, eilist::kWritten},
      {"empty items guard: written to by another thread", [] { std::thread([] { Up(bBlk, 3 * 20, zeros, 20); }).join(); }, eilist::kTables},
      {"empty items guard: a block table mapped by DCS", [] { eiguard::SbMap(g_bo[bBlk], 0); }, eilist::kTables},
      {"empty items guard: a write past the blocks", [] { Up(bBlk, 4000 * 20, zeros, 20); }, eilist::kTables},
      {"empty items guard: the objects' table written to", [] { Up(bObj, 64, zeros, 64); }, eilist::kTables},
      {"empty items guard: the levels' table written to", [] { Up(bLod, 0, zeros, 48); }, eilist::kTables},
      {"empty items guard: the sub-objects' table written to", [] { Up(bSub, 0, zeros, 76); }, eilist::kTables},
      {"empty items guard: the ground details written to", [] { Up(bGround, 0, zeros, 32); }, eilist::kTables},
      {"empty items guard: another table of objects", [] { std::swap(g_sv[bObj], g_sv[bOther]); }, eilist::kTables},
      {"empty items guard: another table of levels", [] { std::swap(g_sv[bLod], g_sv[bOther]); }, eilist::kTables},
      {"empty items guard: another block table", [] { std::swap(g_sv[bBlk], g_sv[bOther]); }, eilist::kTables},
      {"empty items guard: other instances", [] { std::swap(g_sv[bInst], g_sv[bOther]); }, eilist::kTables},
      {"empty items guard: a parser with another layout", [] { eolive::fastp::g_varOf[Parser()] = 0; }, eilist::kLayout},
      {"empty items guard: a parser nobody has read", [] { eolive::fastp::g_varOf.erase(Parser()); }, eilist::kLayout},
      {"empty items guard: a list longer than its upload", [] { Up(bList, 0, g_blocks.data(), 8), g_send = false; }, eilist::kNoInput},
      {"empty items guard: an upload DCS refused", [] { g_took = false, Up(bList, 0, g_blocks.data(), 12), g_send = false; }, eilist::kNoInput},
      {"empty items guard: a list mapped by DCS", [] { Up(bList, 0, g_blocks.data(), 12), eiguard::SbMap(g_bo[bList], 0), g_send = false; }, eilist::kNoInput},
      {"empty items guard: a list that is only added to is read whole", [] { Up(bList, 0, g_blocks.data(), 4), Up(bList, 4, g_blocks.data() + 1, 8), g_send = false; }, eilist::kOk},
      {"empty items guard: an update that maps its own buffer is no strange write", [] { g_mapsItself = true; }, eilist::kOk},
      {"empty items guard: another buffer written to by another thread", [] { std::thread([] { Up(bOther, 0, zeros, 20); }).join(); }, eilist::kOk},
      {"empty items guard: a table written to past DCS's classes", [] { eiguard::Direct(g_b[bObj]); }, eilist::kTables},
      {"empty items guard: constants written to past DCS's classes", [] { eiguard::Direct(g_b[bCb10]); }, eilist::kTables},
      {"empty items guard: another buffer written to past DCS's classes", [] { eiguard::Direct(g_b[bOther]); }, eilist::kOk},
      {"empty items guard: a camera DCS did not take", [] { g_tookCb = false; }, eilist::kNoInput},
      {"empty items guard: a table read from a later element", [] { std::swap(g_sv[bObj], g_objLater); }, eilist::kTables},
      {"empty items guard: DCS copies into a table", [] { eiguard::Copy(nullptr, g_bo[bOther], g_bo[bBlk]); }, eilist::kTables},
      {"empty items guard: DCS copies a part into the instances", [] { eiguard::CopyPart(nullptr, g_bo[bOther], g_bo[bInst], 1, 2, 3); }, eilist::kTables},
      {"empty items guard: DCS copies into the block list", [] { Up(bList, 0, g_blocks.data(), 12), eiguard::Copy(nullptr, g_bo[bOther], g_bo[bList]), g_send = false; }, eilist::kNoInput},
      {"empty items guard: DCS puts a counter into a table", [] { eiguard::CountTo(g_bo[bOther], g_bo[bLod], 12); }, eilist::kTables},
      {"empty items guard: DCS copies out of a table", [] { eiguard::Copy(nullptr, g_bo[bBlk], g_bo[bOther]), eiguard::CopyPart(nullptr, g_bo[bBlk], g_bo[bOther], 1, 2, 3), eiguard::CountTo(g_bo[bBlk], g_bo[bOther], 12); }, eilist::kOk},
      {"empty items guard: the block list mapped by another thread", [] { std::thread([] { eiguard::SbMap(g_bo[bList], 0); }).join(); }, eilist::kTables},
      {"empty items guard: a camera written by another thread", [] { std::thread([] { UpCam(); }).join(); }, eilist::kTables},
      {"empty items guard: an upload runs on another thread while a buffer is taken", [] { eiguard::Begin(kGen), eiguard::g_inHook.shared = 1, Chain(), eiguard::g_inHook.shared = 0; }, eilist::kTables},
      {"empty items guard: ... on that thread's lane (PayloadLean)", [] { ChainBesideHook(true); }, eilist::kTables},
      {"empty items guard: ... and one that has left its lane does not matter", [] { ChainBesideHook(false); }, eilist::kOk},
      {"empty items guard: a buffer whose writes throw the rest away", [] { eiguard::g_list.dyn = true, Up(bList, 0, g_blocks.data(), 4), Up(bList, 4, g_blocks.data() + 1, 8), g_send = false; }, eilist::kNoInput},
      {"empty items guard: new recordings have begun", [] { eiguard::Begin(kGen + 1), Chain(); }, eilist::kTables},
      {"empty items guard: another hook over the slots", [] { eiguard::Tick(); }, eilist::kTables},
      {"empty items guard: a mission event", [] { eiguard::Mission(); }, eilist::kTables},
      {"empty items guard: the hooks are gone", [] { eiguard::g_live = false; }, eilist::kNoInput},
      {"empty items guard: the chain's other producers as recorded", [] { g_mid = &Others; }, eilist::kOk},
      {"empty items guard: an object that can fill a proven place", [] { UpObjs({3, 50}), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: an object type nobody knows", [] { UpObjs({3, 100}), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: an object an upload DCS refused did not replace", [] { UpObjs({3, 50}), g_took = false, UpObjs({3, 3}), g_took = true, UpObjs({3}), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: ... and known again after one as long", [] { UpObjs({3, 50}), g_took = false, UpObjs({3, 3}), g_took = true, UpObjs({3, 3}), g_mid = &Others; }, eilist::kOk},
      {"empty items guard: an object left behind by a longer upload", [] { UpObjs({3, 50}), UpObjs({3}), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: more objects read than the last upload had", [] { g_mid = [] { Aux1(g_sv[bObjs], 2); }; }, eilist::kProducer},
      {"empty items guard: ground details the recordings did not have", [] { const_cast<eilist::List*>(eiskip::g_list.load())->roles = eilist::kSubSeen, g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: sub-objects the recordings did not have", [] { const_cast<eilist::List*>(eiskip::g_list.load())->roles = eilist::kGroundSeen, g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: an empty object", [] { UpObjs({3, -1}), g_mid = &Others; }, eilist::kOk},
      {"empty items guard: half an upload of objects", [] { Up(bObjs, 0, zeros, 60), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: objects added behind the first", [] { Up(bObjs, 52, zeros, 52), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: objects in a buffer not seen before", [] { eiguard::Wrote(g_b[bObjs], 0, nullptr, 0), g_mid = &Others; }, eilist::kProducer},
      {"empty items guard: a producer's list that starts later", [] { g_mid = [] { Aux1(g_objsLater); }; }, eilist::kProducer},
      {"empty items guard: ground details that start later", [] { g_mid = [] { Aux1(g_instLater); }; }, eilist::kProducer},
      {"empty items guard: a producer of another shape", [] { g_mid = [] { Aux1(g_sv[bOther]); }; }, eilist::kProducer},
      {"empty items guard: a producer with another camera", [] { g_mid = [] { auto k = Key(); k.lodZero[0] += 1, SetCam(k), UpCam(), Aux1(g_sv[bObjs]), SetCam(Key()); }; }, eilist::kProducer},
      {"empty items guard: a producer whose camera DCS did not take", [] { g_mid = [] { g_tookCb = false, UpCam(), g_tookCb = true, Aux1(g_sv[bObjs]); }; }, eilist::kProducer},
      {"empty items guard: a producer with another table", [] { g_mid = [] { Produce(eolive::kParseAux, {{3, g_sv[bOther]}, {4, g_sv[bLod]}, {7, g_sv[bObjs]}}, 1); }; }, eilist::kTables},
      {"empty items guard: other ground details", [] { std::swap(g_b[bGround], g_b[bInst]), g_mid = [] { Aux1(g_sv[bInst]); }; }, eilist::kTables},
      {"empty items guard: other sub-objects", [] { g_mid = [] { Produce(eolive::kAsub, {{1, g_sv[bOther]}}, 1); }; }, eilist::kTables},
      {"empty items guard: a kernel nobody knows writes the chain's records",
       [] { g_mid = [] { rig::g.ctx->CSSetUnorderedAccessViews(3, 1, &g_mainU, nullptr), eolive::GuardOther(rig::g.ctx); }; }, eilist::kProducer},
      {"empty items guard: a kernel nobody knows writes something else",
       [] { g_mid = [] { rig::g.ctx->CSSetUnorderedAccessViews(3, 1, &g_otherU, nullptr), eolive::GuardOther(rig::g.ctx); }; }, eilist::kOk},
  };
  for (const Case& c : cases) {
    ID3D11ShaderResourceView* keepS[bufs];
    ID3D11Buffer* keepB[bufs];
    Build();
    memcpy(keepS, g_sv, sizeof(g_sv)), memcpy(keepB, g_b, sizeof(g_b));
    c.set();
    const uint64_t left = OnFrame1();
    const bool ok = left == (c.why == eilist::kOk ? kN / 2 : 0) && g_acc.chains[c.why] == 1 && (c.why == eilist::kOk || !g_acc.chains[eilist::kOk]) && !g_dead.load();
    Check(ok, c.what);
    if (!ok)
      for (int w = 0; w < eilist::kWhys; ++w)
        if (g_acc.chains[w]) printf("   %s %llu, left out %llu, %s\n", eilist::kWhyNames[w], static_cast<unsigned long long>(g_acc.chains[w]), static_cast<unsigned long long>(left), eiguard::Broken().c_str());
    if (g_objLater == keepS[bObj]) std::swap(g_sv[bObj], g_objLater);
    memcpy(g_sv, keepS, sizeof(g_sv)), memcpy(g_b, keepB, sizeof(g_b));
    ID3D11UnorderedAccessView* none = nullptr;
    rig::g.ctx->CSSetUnorderedAccessViews(3, 1, &none, nullptr);
  }
  // a list is good for one parse only; and a block written to stays unknown, whatever is written next
  Build();
  const bool first = OnFrame1() == kN / 2;
  g_send = false;
  const bool stale = OnFrame1() == 0;
  g_send = true;
  const bool again = OnFrame1() == kN / 2;
  Up(bBlk, 3 * 20, zeros, 20);
  Check(first && stale && again && OnFrame1() == 0 && OnFrame1() == 0, "empty items guard: each chain needs its own list, and a block once written to stays unknown");
  // ... until its new entry and instances were judged
  {
    std::vector<uint32_t> inst(1024, 0xffff);
    auto entry = [](float x, uint32_t n) { return eoracle::Block{{x, 20, -50}, 1, n}; };
    auto after = [&] { return eiguard::Judge(*eiskip::g_list.load()), OnFrame1() != 0; };
    auto blk = [&](float x, uint32_t n) { const eoracle::Block b = entry(x, n); Up(bBlk, 7 * 20, &b, 20); };
    auto type = [&](uint32_t t, uint32_t n = 128) { inst[3] = t, Up(bInst, 7 * 4096, inst.data(), n * 32); };
    Build();
    blk(500, 4), type(50);
    const bool before = OnFrame1() != 0, away = after();
    blk(100, 4);
    const bool open = OnFrame1() != 0, close = after();
    type(49);
    const bool closed = OnFrame1() != 0, harmless = after();
    Check(!before && away && !open && !close && !closed && harmless && eiguard::c_fits == 2 && eiguard::c_fitsNot == 1, "empty items guard: ... until its new content was judged; each write asks again");
    Build();
    blk(500, 4);
    const bool noInst = after();
    Build();
    type(49);
    const bool noEntry = after();
    Build();
    blk(500, 4), type(49, 3);
    const bool few = after();
    Up(bInst, 7 * 4096 + 3 * 32, inst.data() + 24, 32);
    const bool rest = after();
    Up(bInst, 7 * 4096 + 6 * 32, inst.data(), 32);  // the fifth was never seen: what is kept is not whole any more
    const bool gap = after();
    Build();
    blk(500, 0);
    const bool empty = after();
    Up(bBlk, 7 * 20 + 16, inst.data(), 4);
    Check(!noInst && !noEntry && !few && rest && !gap && empty && !after(), "empty items guard: ... whole: the entry and each of its instances, written one after the other");
    Build();
    {  // two blocks in one write
      const eoracle::Block two[2] = {entry(500, 1), entry(500, 1)};
      std::vector<uint32_t> in(2048, 0xffff);
      in[3] = 50, in[1024 + 3] = 50, g_blocks = {3, 6, 7};
      Up(bBlk, 6 * 20, two, 40), Up(bInst, 6 * 4096, in.data(), 8192);
      const bool both = after();
      const eoracle::Block near1 = entry(100, 1);
      Up(bBlk, 6 * 20, &near1, 20);
      Check(both && !after() && eiguard::g_new.size() == 2, "empty items guard: ... each block of a write for itself");
    }
    Build();
    eiguard::g_kept = eiguard::kNewMax - 1, blk(500, 4), type(49);  // room for one: 7 is kept
    const bool kept = after();
    {  // 6 finds no room; 7 behind it is written to as well
      const eoracle::Block two[2] = {entry(500, 1), entry(100, 1)};
      Up(bBlk, 6 * 20, two, 40), Up(bInst, 6 * 4096, inst.data(), 4096), type(50);
    }
    const auto& n6 = eiguard::g_new[6];
    Check(kept && !after() && eiguard::g_kept == eiguard::kNewMax && !n6.w && n6.instW && n6.entry && eiguard::g_new[7].w, "empty items guard: ... with no room for more, the ones kept are still followed");
    // what the lever has taken over goes, once the list in use has judged it; a later write to the entry alone does not bring the old instances back
    Build();
    blk(500, 4), type(49);
    std::unordered_map<uint32_t, eiguard::New> out;
    uint64_t seq = 0;
    const uint64_t id = eiskip::g_list.load()->id;
    const size_t at = eiguard::Marked(0, out, &seq);
    eiguard::Release(at, seq, id, ~0ull);
    const bool waits = eiguard::g_kept == 1;
    const bool judged = after();
    type(49);  // written to again since: this one is not handed out yet
    eiguard::Judge(*eiskip::g_list.load());
    eiguard::Release(at, seq, id, ~0ull);
    const bool newer = eiguard::g_kept == 1;
    out.clear();
    const size_t on = eiguard::Marked(at, out, &seq);
    eiguard::Release(on, seq, id, ~0ull);
    const bool gone = eiguard::g_kept == 0 && out.count(7) && out[7].w && OnFrame1();
    blk(500, 3);
    const bool entryOnly = after();
    type(49, 3);
    Check(waits && judged && newer && gone && !entryOnly && after() && eiguard::g_kept == 1, "empty items guard: contents the lever has taken over make room, and nothing is said of a block by what went");
    blk(500, 4), type(49), eiguard::Begin(kGen + 1);
    Check(eiguard::g_new.empty() && eiguard::g_judged[0].fits.empty(), "empty items guard: ... and new recordings forget it");
  }
  // a chain whose start the hook missed: its calls are DCS's, and so are the later ones of that frame
  Build();
  auto two = [](bool start) {
    g_perCall = kN / 2;
    g_phase = kBlocksRun, g_started = true, g_block = kNoise, g_blockT0 = __rdtsc();
    NextFrame(), Chain(), Terr();
    const uint64_t was = g_acc.skipped + g_acc.late;
    if (start) Chain();
    Terr();
    return g_acc.skipped + g_acc.late - was;
  };
  const uint64_t w1 = two(true), w2 = two(true), w3 = two(false), miss = g_acc.missed, w4 = two(true);
  Check(w1 && w1 == w2 && !w3 && miss == 1 && w4 == w1, "empty items skip: a call before which fewer chains started than usual is DCS's");
  g_perCall = kN;
  // the same, where DCS makes one call less in the chain before: the new chain's block list gives it away; and objects whose dispatch was not seen
  auto unseen = [](auto between) {
    Build();
    g_perCall = kN / 2;
    g_phase = kBlocksRun, g_started = true, g_block = kNoise, g_blockT0 = __rdtsc();
    NextFrame(), Chain(), Terr();
    const uint64_t was = g_acc.skipped + g_acc.late;
    between(), Terr();
    return std::pair(g_acc.skipped + g_acc.late - was, g_acc.missed);
  };
  const auto plain = unseen([] {}), list = unseen([] { Up(bList, 0, g_blocks.data(), 12); }), harmful = unseen([] { UpObjs({3, 50}); }), fine = unseen([] { UpObjs({3, 49}); }),
             judged = unseen([] { UpObjs({3, 50}), Others(); }), replaced = unseen([] { UpObjs({3, 50}), UpObjs({3, 49}); }), replaced2 = unseen([] { UpObjs({3, 50}), UpObjs({3, 49}), Others(); }), refused = unseen([] { g_took = false, UpObjs({3, 3}), g_took = true; }), refused2 = unseen([] { g_took = false, UpObjs({3, 49}), g_took = true, UpObjs({3, 49}); });
  Check(!refused2.first && refused2.second == 1, "empty items skip: ... and so do some DCS did not take, after others came in their place");

  Check(plain.first && !plain.second && !list.first && list.second == 1, "empty items skip: after a new block list nothing is left out until its parser was seen");
  Check(!harmful.first && harmful.second == 1 && fine.first == plain.first && !fine.second && !judged.first && !judged.second && !refused.first && refused.second == 1 && !replaced.first && replaced.second == 1 && !replaced2.first && replaced2.second == 1,
        "empty items skip: objects uploaded without a dispatch that was seen count unless they are harmless");
  g_perCall = kN;
  const auto bare = unseen([] { eiguard::g_objs[0].types.clear(), eiguard::Wrote(g_b[bObjs], 0, nullptr, 0); });
  Check(!bare.first && bare.second == 1, "empty items skip: ... and so does a buffer of objects whose content was never seen");
  const auto next = unseen([] { UpObjs({3, 50}), Others(), Chain(); });
  Check(next.first == plain.first && !next.second, "empty items skip: objects dispatched in one chain say nothing of the next");
  // the measurement's own work inside a watched hook is not the hook's cost
  g_watch = true, g_watchTicks = 0;
  {
    eiskip::Watch w;
    const uint64_t t = __rdtsc();
    while (__rdtsc() - t < 3000000) {
    }
    g_watchOut.fetch_add(__rdtsc() - t);
  }
  const uint64_t own = g_watchOut.load();
  g_watch = false, NextFrame(), Step();
  Check(g_watchTicks.load() < 300000 && g_watchOut.load() > own, "empty items skip: a frame's end and its read-backs are not charged to the hooks");
  // ... and what the Apply hook did not cost there because items were left out is, once
  Build();
  OnFrame1();
  g_acc.t0 = g_acc.t1 = 1, g_acc.watch = 0, g_watchTicks = 0, g_passes0 = eiguard::g_passes.load();
  const uint64_t left1 = g_acc.skipped;
  NextFrame(), Step();
  const uint64_t once = g_acc.watch;
  g_watchTicks = 0, g_passes0 = eiguard::g_passes.load(), NextFrame(), Step();
  Check(left1 == kN / 2 - 1 && once == left1 * 20 && g_acc.watch == once, "empty items skip: the side with items left out pays for the Apply hook they did not run");
  {
    Call in;
    g_call = &in, in.inItem = true;
    const ULONGLONG from = GetTickCount64();
    uint64_t n = 0;
    for (; GetTickCount64() - from < 60; ++n) eiskip::ApplyHook(tholdtest::g_pass, 0, nullptr, 0);
    g_call = nullptr;
    printf("  empty items skip: %.1f ns the Apply hook for an item of two levels (charged: %.0f)\n", 120e6 / static_cast<double>(n), kApplyUs * 1000);
  }
  // constants that came another way than by an update
  Build();
  UpCam();
  eiguard::CbMap(g_bo[bCb10], nullptr, nullptr, nullptr);
  const bool map = !eiguard::g_cb10.ok && eiguard::g_cb11.ok;
  eiguard::CopyCb(nullptr, g_bo[bOther], g_bo[bCb11]);
  const bool cb = !eiguard::g_cb11.ok && g_passed == 2;
  eiguard::Copy(nullptr, g_bo[bOther], g_bo[bOther]), eiguard::CopyPart(nullptr, g_bo[bOther], g_bo[bOther], 1, 2, 3), eiguard::CountTo(g_bo[bOther], g_bo[bOther], 12);
  if (!map || !cb || g_passed != 5 || !eiguard::Broken().empty()) printf("   %d %d %d %s\n", map, cb, g_passed, eiguard::Broken().c_str());
  Check(map && cb && g_passed == 5 && eiguard::Broken().empty(), "empty items guard: a camera mapped or copied by DCS is not known; every call reaches DCS with its arguments");
  // a kernel nobody knows, between the first terrain call of a chain and its second; and behind the frame's last one
  auto writer = [](bool last) {
    Build();
    g_perCall = kN / 2, g_ordsMost = 2;
    g_phase = kBlocksRun, g_started = true, g_block = kNoise, g_blockT0 = __rdtsc();
    NextFrame(), Chain(), Terr();
    if (last) Terr();
    const bool open = ChainOpen() && eolive::ObsWants(Parser());
    const uint64_t was = g_acc.skipped;
    rig::g.ctx->CSSetUnorderedAccessViews(3, 1, &g_mainU, nullptr);
    eolive::GuardOther(rig::g.ctx);
    ID3D11UnorderedAccessView* none = nullptr;
    rig::g.ctx->CSSetUnorderedAccessViews(3, 1, &none, nullptr);
    Terr();
    return std::pair<bool, bool>(open, g_acc.skipped == was);
  };
  const auto kinds = eolive::g_kind;
  const bool oracleOn = eolive::g_on.load();
  eolive::g_on = true, eolive::g_kind[Parser()] = eolive::kOther;
  const auto between = writer(false), behind = writer(true);
  eolive::g_kind = kinds, eolive::g_on = oracleOn;
  Check(between.first && between.second, "empty items guard: a kernel of a known other kind is looked at between a chain's terrain calls too");
  Check(!behind.first && behind.second, "empty items guard: behind the last terrain call nothing is looked at, and one call more is DCS's");
  // a GPU-writable buffer, or a list made without the watch
  Build();
  eiguard::Begin(kGen);
  std::swap(g_sv[bObj], g_sv[bOther]);
  const uint64_t gpu = OnFrame1();
  std::swap(g_sv[bObj], g_sv[bOther]);
  Check(gpu == 0 && g_acc.chains[eilist::kTables] == 1 && eiguard::Broken().find("GPU may write") != std::string::npos, "empty items guard: a table the GPU may write proves nothing");
  Build();
  eiguard::Begin(kGen);
  {
    D3D11_BUFFER_DESC d{64 * 8, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 64};
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView *v = nullptr, *const was = g_sv[bObj];
    const bool made = SUCCEEDED(rig::g.dev->CreateBuffer(&d, nullptr, &b)) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(b, nullptr, &v));
    g_sv[bObj] = v;
    const uint64_t dyn = OnFrame1();
    g_sv[bObj] = was;
    Check(made && !dyn && eiguard::Broken().find("throws away") != std::string::npos, "empty items guard: a table whose every write throws the rest away proves nothing");
    if (v) v->Release();
    if (b) b->Release();
  }
  // between the recordings of two watches, before the second has seen a chain
  Build();
  eiguard::Begin(kGen + 1);
  Up(bBlk, 0, zeros, 20), Up(bObj, 0, zeros, 4), Up(bInst, 0, zeros, 4);
  const uint64_t gapB = eiguard::c_blocks.load(), gapT = eiguard::c_tables.load();
  eiguard::Begin(kGen + 2);
  Up(bBlk, 0, zeros, 20);
  const uint64_t again2 = eiguard::c_blocks.load();
  const uint64_t tables = eiguard::c_tables.load();
  std::swap(g_sv[bObj], g_sv[bLod]);
  Chain(), Others();
  Check(!tables && eiguard::c_tables.load() == 2, "empty items guard: another table than under the watch before counts as rewritten");
  Check(gapB == 2 && gapT == 1 && eiguard::g_before.load() == 3 && again2 == 1 && eiguard::Broken().empty() && std::none_of(std::begin(eiguard::g_old), std::end(eiguard::g_old), [](auto* b) { return b != nullptr; }),
        "empty items guard: a write before the first chain of new recordings is counted too");
  std::swap(g_sv[bObj], g_sv[bLod]);
  Build();
  Others(), UpObjs({3, 49}), g_took = false, UpObjs({3, 49}), g_took = true;
  Check(eiguard::Open() == std::vector<int32_t>{eiguard::kUnknownType, 3, 49}, "empty items guard: for a recording, objects DCS did not take are of an unknown type");
  {
    const int stride = vbsp::g_stride.exchange(0), timing = vbsp::g_timing.exchange(0);
    const bool quiet = g_quiet.exchange(false), none = vbsp::Wanted();
    g_quiet = true;
    Check(!none && vbsp::Wanted(), "empty items skip: the passes are told apart while it is asked for");
    g_quiet = quiet, vbsp::g_stride = stride, vbsp::g_timing = timing;
  }
  // objects known to one watch are known to the next, unless the first had lost sight
  Build();
  UpObjs({3, 49}), Chain(), Others(), eiguard::Begin(kGen + 1), UpObjs({3, 50});
  const std::vector<int32_t> open = eiguard::Open();
  const uint64_t whole = eiguard::g_before.load();
  eiguard::Break("test"), eiguard::Begin(kGen + 2), UpObjs({3, 50});
  Check(!whole && eiguard::g_before.load() == 1, "empty items guard: a watch that broke off counts as a write for the recordings after it");
  Check(open == std::vector<int32_t>{3, 50} && eiguard::g_objs.empty(), "empty items guard: objects uploaded before the first chain of new recordings are not missed");
  Build();
  const_cast<eilist::List*>(eiskip::g_list.load())->gen = 0, eiguard::Begin(0), eiguard::g_live = true, Chain();
  Check(OnFrame1() == 0 && g_acc.chains[eilist::kTables] == 1, "empty items guard: a list recorded without the watch is never used");
  // the objects' lists: more of them than are kept
  Build();
  for (size_t i = 0; i < eiguard::kObjsMax + 8; ++i) {
    D3D11_BUFFER_DESC d{52, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 52};
    ID3D11Buffer* b = nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    if (SUCCEEDED(rig::g.dev->CreateBuffer(&d, nullptr, &b)) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(b, nullptr, &v))) eolive::g_frame = i + 1, Aux1(v);
    if (v) v->Release();
    if (b) b->Release();
  }
  Check(eiguard::g_objs.size() == eiguard::kObjsMax && eiguard::Watched(g_b[bObj]) && !eiguard::Watched(g_b[bObjs]) && !eiguard::Watched(nullptr), "empty items guard: the oldest list of objects is let go, the tables are kept");
  // a watch that broke and then ended counts for the recordings it was for only
  Build();
  eiguard::Break("test"), eiguard::g_live = false;
  eiguard::Begin(kGen + 1);
  const uint64_t dead = eiguard::g_before;
  eiguard::Break("test");
  eiguard::Begin(kGen + 2);
  Check(!dead && eiguard::g_before == 1, "empty items guard: a broken watch counts as a rewrite while it is on");
  // Begin and the end let go of DCS's buffers
  Build();
  eiguard::g_hooked = false, eiguard::Begin(kGen + 1);
  Check(std::none_of(std::begin(eiguard::g_old), std::end(eiguard::g_old), [](auto* b) { return b != nullptr; }) && !eiguard::g_live.load(), "empty items guard: without its hooks it holds none of DCS's buffers");
  auto refs = [](ID3D11Buffer* b) { return b->AddRef(), b->Release(); };
  Build();
  const ULONG held = refs(g_b[bObj]);
  eiguard::Mission();
  const ULONG gone = refs(g_b[bObj]);
  OnFrame1();
  Check(held == gone + 1 && refs(g_b[bObj]) == gone, "empty items guard: after a mission event none of DCS's buffers is held, nor taken again");
  // what one update of a buffer nobody watches costs
  Build();
  const ULONGLONG ms = GetTickCount64();
  uint64_t n = 0;
  for (; GetTickCount64() - ms < 60; ++n) Up(bOther, 0, zeros, 4);
  const double ns = 60e6 / static_cast<double>(n);
  printf("  empty items guard: %.1f ns an update of a buffer that is not watched (charged: %.0f)\n", ns, kPassUs * 1000);
}

// One checked call. The frame before tells how many calls there are.
void CheckOnce(const std::function<void()>& set = {}) {
  Build();
  NextFrame(), g_phase = kBlocksRun, Terr();
  g_phase = kCheck, g_started = true, g_checkRound = 0, g_checkLeft = g_checkMade = g_checkTokens = 0, g_checkFrame = 0, g_ords = 1, g_ord = 1, g_roundNow = 1, g_checkT0 = __rdtsc();
  if (set) set();
  const float zero[4] = {};
  rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
  g_calls.clear();
  NextFrame(), Chain(), Terr();
}
void Twice() {
  CheckOnce();
  const std::vector<uint8_t> px = rig::Read(0);
  bool image = true;
  for (int i = 0; i < kN; ++i) image = image && px[static_cast<size_t>(i) * 4 + 3] == (g_inst[i] ? 0xff : 0);
  const bool ok = !g_dead.load() && g_checkMade == 1 && g_checkLeft == kN / 2 - 1 && g_calls.size() == kN / 2 + 1 + kN && Say1("diff=0 order=0 blind=0 targets=2 size=64x64") &&
                  Say1("moved=0 ") && !Say1("cbytes=0 ") && !Say1("tokens=0 ") && Say1("rows_other=0 targets_blind=0 end_fixed=0");
  Check(ok && image, "empty items skip: the check makes a call twice, finds them equal, and the frame has DCS's image");
  if (!ok)
    for (const std::string& l : g_lines) printf("   %s\n", l.c_str());
  struct Case {
    const char* what;
    const char* said;
    std::function<void()> set;
  };
  const Case cases[] = {
      {"empty items skip: an item left out that draws after all: another image", "another image", [] { g_inst[7] = true; }},
      {"empty items skip: an item left out whose value the next one uses: other constants", "another command, binding or constant",
       [] { g_inside = [](int i) { if (i == 7 || i == 9) tholdtest::g_cbv[3] = static_cast<float>(i); }; }},
      {"empty items skip: an item left out whose texture the next one uses: another binding", "another command, binding or constant",
       [] { g_inside = [](int i) { if (i == 7 || i == 9) tholdtest::g_srv[0] = &tholdtest::g_srv[i == 7 ? 1 : 2]; }; }},
      {"empty items skip: a drawn item with another argument", "another command, binding or constant",
       [] { g_inside = [](int i) { if (i == 6) tholdtest::g_drawArg = g_call->leave ? 1 : 2; }; }},
      {"empty items skip: an item left out whose draw reads another place than it was judged by", "first=the places of an item left out", [] { g_elsewhere = 7; }},
      {"empty items skip: an item left out of whose draws one is not seen", "first=the places of an item left out", [] { g_elsewhere = 100 + 7; }},
      {"empty items skip: an item left out whose draws read its places in another argument buffer", "first=the places of an item left out", [] { g_otherBuf = 7; }},
      {"empty items skip: another number of passes of items that are not seen", "first=another number of passes by items of other classes",
       [] { g_inside = [](int i) { rig::g.ctx->OMSetDepthStencilState(nullptr, static_cast<UINT>(i) + 10); }, g_tail = [] { Unseen(9); if (g_call->leave) Unseen(9); }; }},
      {"empty items skip: another list the second time", "another command, binding or constant",
       [] { g_before = [](int i) { if (i == 0 && !g_call->leave) tslots::ItemHook<1>(g_it[1].mat, g_it[1].item, g_ctxObj, nullptr); }; }},
      {"empty items skip: a pass the check cannot read", "could not read everything", [] { U(tholdtest::g_ps + 0x60, 1); }},
      {"empty items skip: another state at the end", "another state at the end",
       [] {
         g_perCall = kN - 1;  // no late call
         tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) { rig::g.ctx->OMSetDepthStencilState(nullptr, 0), DcsTerr(a, b, c, d), rig::g.ctx->OMSetDepthStencilState(nullptr, g_call->leave ? 1u : 2u); };
       }},
  };
  for (const Case& c : cases) {
    CheckOnce(c.set);
    Check(g_dead.load() && Say1("KILLED") && Say1(c.said), c.what);
    if (!Say1(c.said))
      for (const std::string& l : g_lines) printf("   %s\n", l.c_str());
  }
  // round 20261217-0523: the loop ends on an item of another class; each item leaves its own stencil reference
  CheckOnce([] {
    g_inside = [](int i) { rig::g.ctx->OMSetDepthStencilState(nullptr, static_cast<UINT>(i) + 10); };
    g_tail = [] { Unseen(200); };
  });
  Check(!g_dead.load() && g_checkLeft == kN / 2 && Say1("late=0 ") && Say1("end_fixed=0 end_slots=0 end=- other=1 "), "empty items skip: a call that ends on an item of another class leaves what DCS's leaves");
  if (g_dead.load())
    for (const std::string& l : g_lines) printf("   %s\n", l.c_str());
  CheckOnce([] { g_inside = [](int i) { rig::g.ctx->OMSetDepthStencilState(nullptr, static_cast<UINT>(i) + 10); }; });
  Check(!g_dead.load() && Say1("late=1 ") && Say1("end_fixed=0 "), "empty items skip: ... and so does one that ends on an item left out");
  CheckOnce([] { g_inside = [](int i) { rig::g.ctx->OMSetDepthStencilState(nullptr, static_cast<UINT>(i) + 10); }, P(g_it[38].item + 0xb8, nullptr), g_nothing = 38, g_perCall = kN - 1; });
  Check(!g_dead.load() && Say1("late=1 ") && Say1("diff=0 order=0 ") && Say1("end_fixed=0 "), "empty items skip: ... and one that ends on an item that applies nothing, behind one left out");
  if (g_dead.load())
    for (const std::string& l : g_lines) printf("   %s\n", l.c_str());
  // the other class keeps what the item in front of it set: that item is DCS's
  for (const Behind b : {bUnseen, bRejected}) {
    CheckOnce([b] {
      g_behind = b;
      g_inside = [](int i) { rig::g.ctx->OMSetDepthStencilState(nullptr, static_cast<UINT>(i) + 10), rig::g.ctx->OMSetBlendState(nullptr, nullptr, 0xff00u + static_cast<UINT>(i)); };
      g_tail = [] { eiskip::ApplyHook(g_passOther, 0, nullptr, 0), rig::g.ctx->OMSetDepthStencilState(nullptr, 200); };
    });
    const bool same = !g_dead.load() && Say1("late=0 cut=0 ") && Say1("end=- ");
    Check(b == bUnseen ? same : g_dead.load() && Say1("cut=1 ") && Say1("end=samplemask "), "empty items skip: what an item of another class keeps of the one in front of it is DCS's; if DCS passes over the one between, the check sees it");
  }
  // what differs at the end is named
  {
    End a, b;
    a.slots.assign(64 + 5 * 158, 1), b = a;
    const bool same = EndNames(a, b) == "-";
    b.fixed[13] = 5, b.slots[2] = 0, b.slots[64 + 13] = 0, b.slots[64 + 158 * 4 + 14] = 0, b.slots[64 + 158 * 4 + 157] = 0;
    const std::string n = EndNames(a, b);
    for (auto& s : b.slots) s = 2;
    const std::string m = EndNames(a, b);
    Check(same && n == "topology,vb2,VSb13,PSs0,PSt127" && m.size() < 200 && m.find(",+") != std::string::npos, "empty items skip: the log names what differs at the end");
  }
  // the control: DCS's own call twice
  CheckOnce([] { g_checkRound = -1; });
  Check(!g_dead.load() && !g_checkLeft && !g_checkMade && g_calls.size() == 2 * kN && Say1("control phase=1 round=-1") && !Say1("check phase"), "empty items skip: the control makes DCS's own call twice and counts as no check");
  if (g_dead.load()) printf("   %s\n", g_lines.empty() ? "" : g_lines.back().c_str());
  CheckOnce([] { g_checkRound = -1, Up(bBlk, 3 * 20, g_blocks.data(), 20); });
  Check(!g_dead.load() && g_calls.size() == 2 * kN && Say1("control phase=1 round=-1") && !Say1("not made"), "empty items skip: the control needs no proof");
  // the depth alone differs: an item left out writes the stencil
  CheckOnce([] { g_inside = [](int i) { if (i == 7) rig::g.ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_STENCIL, 1, 9); }; });
  Check(g_dead.load() && Say1("another image"), "empty items skip: the stencil is part of the image");
  // the loop's inputs went on before the late call was made: its constants are not compared, the rest is
  CheckOnce([] {
    tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) { DcsTerr(a, b, c, d), U(g_ctxObj + 0x358, 0x40000000u); };
    g_inside = [](int) { memcpy(&tholdtest::g_cbv[4], g_ctxObj + 0x358, 4); };
  });
  Check(!g_dead.load() && Say1("late=1 cut=0 moved=1"), "empty items skip: a rejected item after the last one left out is no difference");
  // targets nobody can compare
  CheckOnce([] { rig::g.ctx->OMSetRenderTargets(0, nullptr, nullptr); });
  Check(g_dead.load() && Say1("targets") && Say1("cannot be compared: none") && g_calls.size() == kN, "empty items skip: without targets to compare nothing is left out");
  // the proof does not hold for this chain
  CheckOnce([] { g_blocks.push_back(50); });
  Check(!g_dead.load() && g_checkMade == 0 && g_calls.size() == kN && Say1("not made"), "empty items skip: a chain the proof does not cover is not checked, and says so");
  // the whole check: each call of a frame in four frames, then the worker's turn
  Build(), Unchecked();
  g_perCall = kN / 2;
  g_phase = kCheck;
  for (int i = 0; i < 200 && g_phase.load() == kCheck; ++i) NextFrame(), Chain(), Terr(), Chain(), Terr();
  Check(Say1("control phase=1 round=-1 call=0") && Say1("control phase=1 round=-1 call=1") && g_phase.load() == kWaitBlocks && Say1("check done phase=1 calls=2 rounds=4 made=8") && !g_dead.load(), "empty items skip: the check goes over every call of a frame four times");
  Build();
  g_phase = kCheck2;
  g_blocks.push_back(50);
  for (int i = 0; i < 900 && g_phase.load() == kCheck2; ++i) NextFrame(), Chain(), Terr();
  Check(g_phase.load() == kDrain && g_dead.load() && Say1("compared nothing"), "empty items skip: a check that compared nothing is no check");
  // a call is known by its pass, shading and number; the rare one is waited for 30 frames, a cascade that not every frame has is
  auto made = [](const char* part) { return std::count_if(g_lines.begin(), g_lines.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; }); };
  auto call = [](int shading) { Chain(), tslots::TerrHook(g_self, shading, nullptr, 0); };
  Build(), Unchecked();
  g_perCall = kN / 2, g_phase = kCheck;
  int frames = 0;
  for (; frames < 600 && g_phase.load() == kCheck; ++frames) {
    NextFrame();
    if (frames == 5) call(22);          // once, and never again
    if (frames % 5 == 3) call(21);      // not in every frame, and in front: the others' places shift
    call(20), call(20);
  }
  const bool all = g_phase.load() == kWaitBlocks && !g_dead.load() && Say1("check done phase=1 calls=3 rounds=4 made=12");
  Check(all && frames < 400 && made("check phase=1 round=") == 12 && made("nth=1 ") == 5, "empty items skip: each call is checked four times, also one not every frame has; a rare one is not waited for");
  if (!all) printf("   %d frames, phase %d, %s\n", frames, g_phase.load(), g_lines.empty() ? "" : g_lines.back().c_str());
  // ... nor is anything left out in one no check has made, or that has no control
  {
    g_started = true, g_phase = kBlocksRun, g_block = kNoise, g_blockT0 = __rdtsc(), g_calls.clear();
    const uint64_t was = g_acc.skipped;
    NextFrame(), call(22);
    const uint64_t rare = g_acc.skipped - was;
    const size_t drawn = g_calls.size();
    NextFrame(), call(20);
    Check(!rare && drawn == kN / 2 && g_acc.skipped > was && g_acc.unchecked == 1, "empty items skip: in a block nothing is left out in a call that no check compared");
    g_phase = kCheck2, g_started = false, g_lines.clear();
    for (int i = 0; i < 400 && g_phase.load() == kCheck2; ++i) NextFrame(), call(23), call(20), call(20);
    Check(g_phase.load() == kDrain && Say1("check done phase=5 calls=2 rounds=4 made=8") && !Say1("shading=23"), "empty items skip: a call without a control is not checked: a difference there would say nothing");
  }
  // a call whose chain the list may not be used for is asked again: here its block is judged meanwhile
  Build();
  g_phase = kCheck, g_perCall = kN;
  const int pass = g_passIx.exchange(0);
  Unchecked();
  g_blocks.push_back(50);
  for (int i = 0; i < 900 && g_phase.load() == kCheck; ++i) {
    NextFrame(), Chain(), Terr();
    if (i == 100) {
      const eoracle::Block b{};
      Up(bBlk, 50 * 20, &b, 20), eiguard::Judge(*eiskip::g_list.load());
    }
  }
  g_passIx = pass;
  Check(g_phase.load() == kWaitBlocks && !g_dead.load() && Say1("rounds=4 made=4") && !Say1("not made"), "empty items skip: a call the list may not be used for yet is asked again in the same round");
  // round 20261221-1318: DCS starts a cascade's chain inside its first call (shading 15); the chain is the next call's. That call is given up
  // after its tries, as any other whose chain did not hold when it began, and is not counted as compared; the round goes on.
  {
    Build(), Unchecked();
    g_perCall = kN / 2, g_phase = kCheck;
    const int was = g_passIx.exchange(0);
    tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) {
      if (b == 15) Chain();
      DcsTerr(a, b, c, d);
    };
    int frames = 0;
    for (; frames < 900 && g_phase.load() == kCheck && !g_dead.load(); ++frames) NextFrame(), tslots::TerrHook(g_self, 15, nullptr, 0), tslots::TerrHook(g_self, 20, nullptr, 0);
    g_passIx = was;
    bool firstCompared = false;
    for (int i = 0; i < g_nSites; ++i) firstCompared = firstCompared || (g_site[i].shading == 15 && g_site[i].compared);
    const bool ok = g_phase.load() == kWaitBlocks && !g_dead.load() && Say1("shading=15 not made") && Say1("rounds=4 made=4") && !firstCompared;
    Check(ok, "empty items skip: a call inside which DCS starts its chain is given up after its tries and not counted as compared");
    if (!ok) printf("   %d frames, phase %d, dead %d, %s\n", frames, g_phase.load(), g_dead.load() ? 1 : 0, g_lines.empty() ? "" : g_lines.back().c_str());
  }
  // round 20261223-0357: every place for a call is taken, the list is in use, and DCS starts a chain inside a call that got no place: that chain holds
  // when the call returns, and what was counted then read the place that is not there (C0000005 at 0x31).
  {
    Build(), Unchecked();
    g_perCall = kN / 2;
    for (int i = 0; i < kSites; ++i) SiteOf(7, 100 + i, 1);
    const bool full = g_nSites == kSites && !SiteOf(-1, 15, 1);
    tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) {
      if (b == 15) Chain();
      DcsTerr(a, b, c, d);
    };
    g_started = true, g_phase = kBlocksRun, g_block = kNoise, g_blockT0 = __rdtsc(), g_calls.clear();
    NextFrame();
    const uint64_t left = g_acc.skipped, unchecked = g_acc.unchecked;
    g_running = true;
    tslots::TerrHook(g_self, 15, nullptr, 0);
    const bool inside = g_on && g_chainOk;  // as in that round: else this shows nothing
    tslots::TerrHook(g_self, 20, nullptr, 0);
    Check(full && inside && g_calls.size() == kN && g_acc.skipped == left && g_acc.unchecked == unchecked && !g_dead.load(),
          "empty items skip: a call without a place, inside which DCS starts its chain, is DCS's whole");
    g_lines.clear(), g_acc.frames = 1, SayRun();
    Check(Say1(("beyond the table of 64 calls: frames=1 calls=2.00 items=" + std::to_string(kN) + ".0 a frame").c_str()) && !g_beyond.calls && !g_noPlace,
          "empty items skip: the calls beyond the table and their items are told");
  }
  // the time a check may take
  for (int second = 0; second < 2; ++second) {
    Build();
    g_phase = kCheck;
    for (int i = 0; i < 60; ++i) NextFrame(), Chain(), Terr();
    g_clockStands = false;
    g_checkRound = second ? 2 : -1, g_checkT0 = __rdtsc() - static_cast<uint64_t>(16 * g_tscUs * 1e6);
    NextFrame(), Chain(), Terr();
    const bool early = g_dead.load();
    g_checkT0 = __rdtsc() - static_cast<uint64_t>(46 * g_tscUs * 1e6), NextFrame(), Chain(), Terr();
    Check(early == !second && g_dead.load() && Say1("KILLED: the check took too long"), "empty items skip: a control over 15 s and a check over 45 s end it");
  }
}

void Worker() {
  Build();
  tslots::g_obs = nullptr;
  ResetState();
  g_tried = false;
  eiskip::Tick(eiskip::Keys{}, 1e9);
  eiskip::Ask(false);
  Check(!eiskip::Wanted() && !g_quiet.load() && g_phase.load() == kOff && !tslots::Installed() && !tslots::g_obs.load(), "empty items skip: 0, the default, installs nothing");
  eiskip::Keys k;
  k.on = true;
  const std::string a = Start(k, 1e9);
  k.oracle = true;
  const std::string b = Start(k, 1e9);
  k.levers = true;
  const std::string d = Start(k, 1e9);
  k.levers = false, g_dead = true;
  const std::string c = Start(k, 1e9);
  g_dead = false;
  Check(a == "EmptyOracle is off" && b == "the list cannot be read" && d == "EmptySkip or EmptySkip2 is on" && c == "it was ended in this session" && !eiskip::Wanted(), "empty items skip: it says why it does not start");
  eiskip::Ask(true);
  const bool asked = g_quiet.load();
  eiskip::Ask(false);
  Check(asked && !g_quiet.load(), "empty items skip: the recordings pause while it is asked for");
  // the phases the worker moves on
  static int hooks = 0;
  hooks = 0;
  g_checkHooks = []() -> std::string { return ++hooks, ""; };
  g_in = true, g_phase = kWaitBlocks;
  eiskip::Tick(k, 1e9);
  const bool blocks = g_phase.load() == kBlocksRun && !hooks;
  g_phase = kWaitCheck;
  eiskip::Tick(k, 1e9);
  const bool second = g_phase.load() == kCheck2 && hooks == 1;
  g_checkHooks = []() -> std::string { return "taken"; };
  g_phase = kWaitCheck;
  eiskip::Tick(k, 1e9);
  Check(Say1("KILLED: the check could not be hooked: taken") || g_finished, "empty items skip: hooks that are refused are a reason from outside");
  Check(blocks && second && g_dead.load() && g_finished, "empty items skip: the command hooks are in for the checks only; without them it ends");
  // the Apply hook stays for the blocks; taken by another part, nothing is left out any more
  {
    Build();
    static void* three[3];
    for (int i = 0; i < 3; ++i) {
      void* const hook = i ? reinterpret_cast<void*>(&DrawHook) : reinterpret_cast<void*>(&ApplyHook);
      three[i] = thold::g_hookIn[i] = hook, thold::g_hooked[i].slot = &three[i], thold::g_hooked[i].fn = reinterpret_cast<void*>(&tholdtest::FakeApply);
    }
    thold::g_nHooked = 3, g_in = true, g_finished = false, g_phase = kWaitBlocks;
    eiskip::Tick(k, 1e9);
    const bool stays = g_phase.load() == kBlocksRun && !g_dead.load() && three[0] == reinterpret_cast<void*>(&ApplyHook) && three[1] == reinterpret_cast<void*>(&tholdtest::FakeApply) && three[2] == three[1];
    three[0] = three[1];
    eiskip::g_inHook = 1;  // a render call is inside
    eiskip::Tick(k, 1e9);
    Check(g_dead.load() && !g_finished && thold::g_nHooked == 1, "empty items skip: ended while a render call leaves items out: it keeps its hooks to its end");
    eiskip::g_inHook = 0;
    eiskip::Tick(k, 1e9);
    Check(stays && g_dead.load() && g_finished && !thold::g_nHooked, "empty items skip: in the blocks the hook of Apply stays; when another part takes it, it ends");
    for (int i = 0; i < 3; ++i) thold::g_hooked[i] = slotres::Slot{};
    g_finished = false;
  }
  // stopped while a call leaves items out: the item hook stays to the call's end
  {
    Build();
    static bool out;
    out = true;
    const tslots::Observer* const obs = tslots::g_obs.load();
    g_before = [](int i) {
      if (i == 5) std::thread([] { out = Stop(20); }).join();
    };
    OnFrame1();
    g_before = {};
    Check(!out && obs && tslots::g_obs.load() == obs && Called(6) && Called(0), "empty items skip: it is not taken out from under a render call");
    Build();
  }
  // what it rests on is asked each second
  g_dead = g_finished = false, g_lines.clear(), g_phase = kBlocksRun;
  eiskip::Tick(k, 1e9);
  const bool runs = !g_dead.load();
  k.oracle = false;
  eiskip::Tick(k, 1e9);
  const bool off = g_dead.load();
  k.oracle = true, g_dead = g_finished = false, g_phase = kBlocksRun;
  Up(bObj, 0, k.list.data(), 0), eiguard::Direct(g_b[bObj]);
  eiskip::Tick(k, 1e9);
  Check(runs && off && g_dead.load(), "empty items skip: without EmptyOracle, or when the proof does not stand any more, it ends");
  g_phase = kOff;
  const bool late = Go(kCheck, kWaitBlocks);
  Check(!late && g_phase.load() == kOff, "empty items skip: a step after the end does not start it again");
  const bool was = eolive::g_on.exchange(true);
  g_quiet = true;
  const bool idle = rtm::indempty::On();
  g_quiet = false;
  const bool counts = rtm::indempty::On();
  eolive::g_on = was;
  Check(!idle && counts, "empty items skip: the oracle's own part of every draw is off while it measures");
  g_in = true;
  g_checkHooks = &CheckHooks;
  k.on = false;
  eiskip::Tick(k, 1e9);
  Check(!eiskip::Wanted() && g_phase.load() == kOff && !eiskip::g_list.load(), "empty items skip: off leaves nothing behind");
  g_dead = false, g_finished = false, g_tried = false;
}

// Start: only with the list of the recordings this start made last, and while nothing it read has changed.
void Starts() {
  Build();
  tslots::g_obs = nullptr;
  const std::vector<uint32_t> w = File();
  wchar_t tmp[MAX_PATH], path[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp), GetTempFileNameW(tmp, L"eil", 0, path);
  FILE* f = nullptr;
  if (!_wfopen_s(&f, path, L"wb") && f) fwrite(w.data(), 4, w.size(), f), fclose(f);
  eiskip::Keys k;
  k.on = k.oracle = true, k.list = path;
  const auto dispatch = eiskip::g_dispatch;
  auto start = [&] {  // whatever comes after the list's own checks needs DCS's classes
    ResetState();
    const std::string why = Start(k, 1e9);
    if (eiskip::Wanted()) Stop(100);
    return why;
  };
  const std::string fine = start();
  eiguard::Begin(kGen + 1);
  const std::string later = start();
  Build();
  tslots::g_obs = nullptr;
  Up(bObj, 0, w.data(), 64);
  const std::string written = start();
  eiskip::g_dispatch = dispatch;
  DeleteFileW(path);
  Check(fine != later && later == "the list is not of the last recordings of this start" && written == "the proof does not stand any more: the table of objects was written to" && fine != written,
        "empty items skip: it starts only with the list of the last recordings, and while that still stands");
  if (later.find("last recordings") == std::string::npos) printf("   %s | %s | %s\n", fine.c_str(), later.c_str(), written.c_str());
}

void OnDcs() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll"), ms = dcsinstall::LoadBinary(L"metaShader.dll"), dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  if (!etg || !ms || !dx) {
    QvSkip("empty items skip: no DCS install, its classes not looked up\n");
    return;
  }
  const tplan::Env env = eiskip::g_env;
  const std::string why = Classes();
  Check(why.empty(), "empty items skip: DCS's classes and its getter are where this build knows them");
  if (!why.empty()) printf("   %s\n", why.c_str());
  eiskip::g_env = env, eiskip::g_dispatch = nullptr;
  // the guard's slots, in DCS's own dx11backend: found, written, given back
  if (!dcsinstall::LoadBinary(L"NGModel.dll")) return QvSkip("empty items guard: no NGModel.dll\n");
  const std::string in = eiguard::Install();
  const bool all = in.empty() && eiguard::InSlots() && eiguard::g_hooked.load();
  void** const slot = eiguard::g_slots[0].slot;
  std::map<void*, int> per;
  for (int i = 0; i < eiguard::g_nSlots; ++i) ++per[eiguard::g_slots[i].hook];
  const bool each = eiguard::g_nSlots == 11 && per[reinterpret_cast<void*>(&eiguard::Copy)] == 2 && per[reinterpret_cast<void*>(&eiguard::CopyPart)] == 2 && per[reinterpret_cast<void*>(&eiguard::CopyCb)] == 1 &&
                    per[reinterpret_cast<void*>(&eiguard::CountTo)] == 2 && per[reinterpret_cast<void*>(&eiguard::CbMap)] == 1;
  const std::string twice = in.empty() ? eiguard::Install() : "";
  const bool out = in.empty() && eiguard::Uninstall(100) && *slot == reinterpret_cast<void*>(eiguard::g_sbUpdate) && !eiguard::g_hooked.load();
  Check(all && each && twice.empty() && out, "empty items guard: the eleven slots that write a buffer are found in DCS's dx11backend, taken and given back");
  if (!in.empty()) printf("   %s\n", in.c_str());
  {  // a second listener ([D3D] ComputeCull) and the guard each keep the hooks in for themselves
    const auto f = +[](ID3D11Buffer*, bool) {};
    bool ok = slot && eiguard::AlsoStart(f).empty() && eiguard::InSlots() && !eiguard::g_hooked.load() && eiguard::Install().empty();
    ok = ok && eiguard::Uninstall(100) && eiguard::InSlots() && eiguard::Install().empty() && eiguard::AlsoStop(100) && eiguard::InSlots() && eiguard::g_hooked.load();
    ok = ok && eiguard::Uninstall(100) && !eiguard::InSlots() && eiguard::AlsoStart(f).empty() && eiguard::AlsoStop(100) && !eiguard::InSlots();
    Check(ok && *slot == reinterpret_cast<void*>(eiguard::g_sbUpdate), "empty items guard: a second listener keeps the slots taken, and the last to go gives them back");
    ok = slot && ptiming::g_classWant(true).empty() && ptiming::g_classStands() && eiguard::Install().empty() && eiguard::Uninstall(100) && ptiming::g_classStands() && eiguard::AlsoStart(f).empty() && eiguard::AlsoStop(100) &&
         ptiming::g_classStands() && ptiming::g_classWant(false).empty() && !ptiming::g_classStands();
    Check(ok && *slot == reinterpret_cast<void*>(eiguard::g_sbUpdate), "empty items guard: ... and so does the water skip's");
  }
  if (slot) {
    void* const was = *slot;
    DWORD old;
    VirtualProtect(slot, 8, PAGE_READWRITE, &old);
    *slot = reinterpret_cast<void*>(&DcsSb);
    const std::string taken = eiguard::Install();
    *slot = was;
    VirtualProtect(slot, 8, old, &old);
    Check(taken == "another hook is in the buffer classes' slots" && !eiguard::g_in.load(), "empty items guard: a slot somebody else holds is left alone");
  }
}

// [D3D] EmptyItemSkip (empty_item_lever.h): the same hooks fed lists the engine makes; what the lever does that the measurement does not.
uint64_t LvFrame() {
  const uint64_t was = g_acc.skipped + g_acc.late;
  g_asked.clear(), g_calls.clear();
  NextFrame(), Chain(), Terr();
  return g_acc.skipped + g_acc.late - was;
}
const eilist::List* NewList(uint64_t id) {
  auto l = std::make_unique<eilist::List>();
  eilist::Read(File(), *l);
  l->id = id;
  return l.release();
}
void LvBuild() {
  Build();
  g_lever = true, g_leverRt = true, g_checkRounds = kRounds;
  g_paceMs = 1e9;  // frames are counted here, whatever the clock says (late::Pace tests the pace)
  g_leverLogSec = 1000000;  // no line of the log by the clock: it begins the counts anew, and on a loaded PC it fell between two reads of them
  g_typeLearn.assign(eilist::kMaxPlaces / eilist::List::kStep, 0);
  delete g_list.exchange(nullptr);  // the lever begins without a list
  g_phase = kLvWait, g_started = false, g_acc = Acc{};
}
void LvEnd() {
  g_paceMs = kPaceMs, g_leverLogSec = 10;
  g_lever = false, g_leverRt = false, g_learn = false, g_dropReq = false, g_leverMission = false;
  FreeRetired();
}
void Lever() {
  // while recordings are made: nothing left out, the type at each place noted
  LvBuild();
  g_learn = true;
  // ... and the oracle's capture groups their draws into items, as its own slot hook would (the slot is the lever's)
  const bool on = eolive::g_on.exchange(true);
  const DWORD rt = eolive::itemt::g_rtTid;
  const int cur = eolive::g_cur;
  eolive::itemt::g_rtTid = GetCurrentThreadId(), eolive::g_cur = 0, eolive::g_cap[0].state = 1, eolive::g_cap[0].items.clear();
  LvFrame();
  const size_t grouped = eolive::g_cap[0].items.size();
  eolive::g_cap[0].state = 0, eolive::g_cap[0].items.clear(), eolive::g_cur = cur, eolive::itemt::g_rtTid = rt, eolive::g_on = on;
  Check(grouped == kN, "empty items lever: while it records, the oracle's capture sees every item call of the lever's slot");
  bool learnt = g_calls.size() == kN;
  for (int i = 0; i < kN; ++i)
    for (int l = 0; l < 2; ++l) learnt = learnt && g_typeLearn[Place(i, l) / eilist::List::kStep] == static_cast<uint32_t>(i * 2 + l) + 1;
  Check(learnt && !g_acc.skipped && !g_dead.load(), "empty items lever: while it records, every item is DCS's and the type at each place is noted");
  g_learn = false;
  // a list is taken only at a frame's start: the check comes first, then items are left out
  g_next = NewList(5);
  LvFrame();
  const bool took = g_list.load() && g_list.load()->id == 5 && g_adopted.load() == 5 && eiguard::g_listId.load() == 5 && g_phase.load() == kWaitCheck && g_calls.size() == kN;
  Check(took && g_typeAt == g_typeLearn, "empty items lever: a new list is taken at a frame's start, the guard's judgments go with the old one, and nothing is left out before its check");
  Checked();
  g_phase = kLvRun;
  const uint64_t run = LvFrame();
  Check(run == kN / 2 && Called(kN - 1) && !g_dead.load(), "empty items lever: after its check it leaves out what the measurement leaves out");
  {  // [RtMeasure] EmptyItemSkipSplit
    g_splitKey = true, g_split = Split{};
    uint64_t left[2] = {}, wrong = 0;
    for (int f = 0; f < 4 * 32; ++f) {
      const uint64_t n = LvFrame();
      const int dcs = f / 32 % 2;
      left[dcs] += n, wrong += n != (dcs ? 0 : run) || (dcs && g_calls.size() != kN);
    }
    LvFrame();
    const Split s = g_split;
    if (wrong || s.frames[0] != 60 || s.frames[1] != 60) printf("   wrong %llu left %llu/%llu frames %llu/%llu counted %llu/%llu\n", eiskip::U(wrong), eiskip::U(left[0]), eiskip::U(left[1]), eiskip::U(s.frames[1]), eiskip::U(s.frames[0]), eiskip::U(s.left[1]), eiskip::U(s.left[0]));
    Check(!wrong && left[0] == 64 * run && !left[1] && s.frames[0] == 60 && s.frames[1] == 60 && s.left[1] == 60 * (run - 1) && !s.left[0] && s.loop[0] && s.loop[1] && g_site[0].need.v == 1 && !g_dead.load(),
          "empty items lever: split: 32 frames with the items left out, 32 with DCS's whole calls, each counted for its own (one a frame is made late, not left out); the chains before a call are counted in both");
    g_splitKey = false;
    Check(LvFrame() == run && LvFrame() == run && !g_split.dcs, "empty items lever: ... and without the key every frame leaves them out");
    g_split = Split{};
  }
  {  // in flight (notes/empty-items-flight.md) each place carries its own reach from the list camera's path
    auto* l = const_cast<eilist::List*>(g_list.load());
    float& r1 = l->reach[Place(1, 0) / eilist::List::kStep];
    const float was = r1;
    r1 = 5;
    eilist::CamKey k = Key();
    k.lodZero[0] += 10;
    SetCam(k);
    const uint64_t closeBy = LvFrame();
    const bool gated = Called(1) && !Called(3) && closeBy < run && g_acc.why[kPlace] > 0;
    SetCam(Key()), r1 = was;
    const uint64_t back = LvFrame();
    Check(gated && back == run && !Called(1) && !g_dead.load(), "empty items lever: a place is left out only up to its own reach from the list's path");
  }
  // a second list: the first goes aside until no hook is in, the sites are compared again
  g_next = NewList(6);
  const uint64_t beside = LvFrame();
  const bool stays = g_list.load()->id == 5 && g_cand.load() && g_cand.load()->id == 6 && g_adopted.load() == 5 && g_phase.load() == kWaitCheck && g_retired.empty() && beside == run && g_site[0].compared && !g_site[0].next;
  const bool goesOn = LvFrame() == run;
  Checked();
  bool aside;
  {
    std::lock_guard<std::mutex> lock(g_retireMu);
    aside = g_retired.size() == 1 && g_retired[0]->id == 5;
  }
  Check(stays && goesOn && aside && g_list.load()->id == 6 && g_adopted.load() == 6 && !g_cand.load(), "empty items lever: a second list is checked beside the first, which goes on being used; then it takes its place, and the first is put aside");
  FreeRetired();
  Checked();
  g_phase = kLvRun;
  // a place whose type was not seen while recording is DCS's
  g_typeAt[Place(7, 0) / eilist::List::kStep] = 0, g_typeAt[Place(7, 1) / eilist::List::kStep] = 0;
  g_typeAt[Place(9, 0) / eilist::List::kStep] = ~0u;
  LvFrame();
  Check(Called(7) && Called(9) && !Called(11) && g_acc.why[kNumber] >= 2 && !g_dead.load(), "empty items lever: a place not seen while recording, or seen with two types, is DCS's");
  g_typeAt = g_typeLearn;
  // another chain inside a call: nothing more is left out in it
  g_before = [](int i) {
    if (i == 10) Chain();
  };
  LvFrame();
  bool after = true;
  for (int i = 11; i < kN; ++i) after = after && Called(i);
  Check(after && !Called(9) && !g_dead.load(), "empty items lever: a chain that starts inside a call ends what that call leaves out (Codex review 2026-12-21)");
  g_before = {};
  // a list made before the list goes is not taken after it (Codex review of the flight mode)
  {
    g_next = NewList(30);
    g_dropReq = true;
    LvFrame();
    bool aside;
    {
      std::lock_guard<std::mutex> lock(g_retireMu);
      aside = std::any_of(g_retired.begin(), g_retired.end(), [](const eilist::List* x) { return x->id == 30; });
    }
    Check(aside && !g_next.load() && !g_list.load() && g_phase.load() == kLvWait, "empty items lever: when the list goes, one made before that goes too");
    FreeRetired();
    g_next = NewList(31);
    LvFrame();
    Checked();
    g_phase = kLvRun;
  }
  // a mission event: the list goes, the lever stays
  LvFrame();
  eiskip::NoteMission();
  LvFrame();
  Check(!g_dead.load() && !g_list.load() && g_phase.load() == kLvWait && g_calls.size() == kN && !Say1("KILLED") && g_leverMission.exchange(false),
        "empty items lever: a mission event takes its list, not the lever");
  FreeRetired();
  Check(std::all_of(g_typeLearn.begin(), g_typeLearn.end(), [](uint32_t t) { return t == 0; }), "empty items lever: ... and the types are learnt again with the next recordings");
  // an unseen class applied behind an item left out: the end for the session
  g_learn = true;
  LvFrame();
  g_learn = false;
  g_next = NewList(7);
  LvFrame();
  Checked();
  g_phase = kLvRun;
  g_tail = [] { Unseen(9); };
  LvFrame();
  Check(g_dead.load() && Say1("KILLED") && Say1("(cut)"), "empty items lever: cut ends it (the measurement only counts it)");
  g_tail = {};
  // a read fault ends it
  LvBuild();
  g_typeAt = g_typeLearn;
  g_next = NewList(8);
  LvFrame();
  Checked();
  g_phase = kLvRun;
  g_readFault = true;
  LvFrame();
  Check(g_dead.load() && Say1("a read failed"), "empty items lever: a read that faulted ends it");
  // the read-back judges by the buckets the list had when it was copied
  {
    std::vector<uint32_t> w(32, 0);
    w[8 + 7] = 1234;
    Check(!Judge({8}, {1234}, w.data(), w.size()) && Judge({8}, {1235}, w.data(), w.size()) && Judge({8}, {}, w.data(), w.size()),
          "empty items lever: the copies are judged by the buckets of the list they were made with");
  }
  // flight: a list for the way ahead is due when the camera has left 250 m of the list's path (up to there it keeps 97-99 % of its items) (or its origin's slack), at most every 3 s
  {
    LvBuild();
    const eilist::List* l = NewList(40);
    eilever::g_mem = std::make_unique<eolive::LeverRec>();
    eilever::g_lastPath = -1e9;
    auto due = [&](float dx, float ox) {
      eilist::CamKey k = Key();
      k.lodZero[0] += dx - ox, k.origin[0] += ox;
      SetCam(k), Chain();
      return eilever::PathDue(l, 100);
    };
    const bool still = !due(0, 0) && !due(240, 0) && due(260, 0) && due(0, 64);
    eilever::g_newMem = true;
    const bool fresh = due(0, 0);
    eilever::g_newMem = false;
    Check(fresh, "empty items lever: ... and for new recordings at once, though the aircraft stands");
    eilever::g_lastPath = 99;
    const bool soon = !due(260, 0);
    eilever::g_mem.reset();
    const bool none = !due(260, 0);
    SetCam(Key());
    delete l;
    Check(still && soon && none, "empty items lever: in flight a list for the way ahead is due once the camera has left 250 m of the path, at most every 3 s, and only with recordings in memory");
    eilever::g_lastPath = -1e9;
  }
  // flight, slow: the view part is made for a place ahead and made again before the camera leaves it; a list from a fast time goes when the camera is slow
  {
    LvBuild();
    eilist::List* const l = const_cast<eilist::List*>(NewList(40));
    eilever::Keys k;
    k.on = k.flight = k.view = true;
    eilever::g_mem = std::make_unique<eolive::LeverRec>();
    const bool once = eilever::g_checkedOnce, made = eilever::g_madeView, slow = eilever::g_viewSlow;
    const double took = g_checkTook;
    eilever::g_checkedOnce = eilever::g_madeView = true, eilever::g_lastPath = -1e9, g_checkTook = 2.6;
    const auto due = [&](double v, float x) {  // at x, with v m/s
      eilist::CamKey c = Key();
      c.lodZero[0] += x;
      SetCam(c), Chain();
      eilever::g_pos = {{99, {-v, 0, 0}}, {100, {0, 0, 0}}};
      return eilever::SlowDue(k, l, 100);
    };
    const bool line = eilever::ViewAt(0, 0) == 0 && eilever::ViewAt(8, 120) == 60 && eilever::ViewAt(20, 300) == 90 && eilever::ViewAt(22, 330) < 0 && eilever::ViewAt(NAN, 0) < 0;
    // made at 60 m/s: a way of 900 m, no view part
    eilever::g_viewSlow = false;
    l->cams[0].path[0] = 900;
    const bool landed = due(0, 0) && due(8, 0) && !due(60, 0);
    l->cams[0].path[0] = 200;
    const bool taxi = due(8, 0) && due(15, 0) && !due(19, 0) && !due(60, 0);  // 19: slow enough, but not to and fro at the line
    // made at 8 m/s: the masks around a place 60 m ahead
    eilever::g_viewSlow = true;
    l->cams[0].path[0] = 120;
    l->view.places.resize(1), l->view.mask.resize(1), l->view.slack = eilist::kOriginSlack;
    memcpy(l->view.p0.origin, Key().origin, 12), memcpy(l->view.p0.lodZero, Key().lodZero, 12), l->view.p0.lodZero[0] += 60;
    const bool ball = !due(8, 0) && !due(8, 100) && due(8, 130) && !due(0, 155) && due(0, 165) && !due(60, 165);
    l->view = eiview::View{};
    const bool noPart = !due(8, 130);  // one that could not be made is not asked for every 3 s
    l->cams[0].path[0] = 0;
    const bool parked = !due(0, 0);
    eilever::g_lastPath = 99;
    l->cams[0].path[0] = 900;
    const bool often = !due(0, 0);
    Check(line && landed && taxi, "empty items lever: in flight a slow camera gets a view part for a place ahead, also after a fast time, whose list goes once its way is far too long");
    Check(ball && noPart && parked && often, "empty items lever: ... made again before the camera leaves its 100 m, not while it stands, at most every 3 s");
    if (!line || !landed || !taxi || !ball || !noPart || !parked || !often) printf("   %d %d %d %d %d %d %d\n", line, landed, taxi, ball, noPart, parked, often);
    eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, g_checkTook = took;
    eilever::g_checkedOnce = once, eilever::g_madeView = made, eilever::g_viewSlow = slow;
    SetCam(Key());
    delete l;
  }
  // no start while the measurement runs, and its prerequisites refuse it
  LvEnd();
  Build();
  g_in = true;
  Check(StartLever(1e9) == "the measurement EmptyItemsSkip runs", "empty items lever: not while the measurement runs");
  g_in = false;
  {  // no mission is loaded: not there yet, and looked for again soon; the terrain there with other classes is a refusal
    eilever::Keys k;
    k.on = true;
    const auto there = g_terrainThere;
    g_terrainThere = [] { return false; };
    eilever::g_retryAt = 0, eilever::g_saidWait = false;
    const bool yet = StartLever(1e9) == kNotThere;
    const double t = eilever::Now();
    eilever::Tick(k, 1e9);
    const bool soon = eilever::g_saidWait && !eilever::g_started && eilever::g_retryAt - t < 10 && g_phase.load() == kOff;
    g_terrainThere = [] { return true; };
    eilever::g_retryAt = 0, eilever::g_saidWait = false;
    eilever::Tick(k, 1e9);
    Check(yet && soon && !eilever::g_saidWait && !eilever::g_started && eilever::g_retryAt - t >= eilever::kRetrySec - 1, "empty items lever: before DCS has loaded its terrain it is not there yet, not refused, and looked for every 5 s");
    g_terrainThere = there, eilever::g_retryAt = 0;
  }
  eilever::Keys k;
  k.on = true, k.refuse = "[Texture] StreamDedupe is off";
  eilever::Tick(k, 1e9);
  Check(!eilever::g_started && g_phase.load() == kOff, "empty items lever: a missing prerequisite keeps it off");
  // switched off while a render call is inside: nothing is taken out from under it, and it is asked again
  {
    k.refuse.clear(), k.on = false;
    const int hooked = thold::g_nHooked, wait = eilever::g_offWaitMs;
    thold::g_nHooked = 0;
    eilever::g_offWaitMs = 20;
    eilever::g_started = eilever::g_hooks = true;
    g_in = true, g_lever = true;
    g_inHook = 1;
    eilever::Tick(k, 1e9);
    const bool stays = eilever::g_started && eilever::g_hooks && eilever::g_ending && g_in && g_phase.load() == kOff;
    k.on = true;  // on again meanwhile: the end first
    eilever::Tick(k, 1e9);
    const bool still = eilever::g_ending && g_in;
    k.on = false;
    g_inHook = 0;
    eilever::Tick(k, 1e9);
    Check(stays && still && !eilever::g_started && !eilever::g_ending && !g_in, "empty items lever: switched off with a render call inside, its hooks stay until the call is out");
    eilever::g_offWaitMs = wait, thold::g_nHooked = hooked;
  }
  // DCS left the mission and dropped the terrain's module with the slots in it, or loaded it anew: out without a KILLED, and it may come back
  for (const bool anew : {false, true}) {
    const int hooked = thold::g_nHooked;
    const slotres::Slot was = thold::g_hooked[0];
    void* const wasIn = thold::g_hookIn[0];
    auto** page = static_cast<void**>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    int dcs = 0, ours = 0;
    page[0] = &dcs;
    thold::g_nHooked = 1, thold::g_hooked[0] = {}, thold::g_hooked[0].slot = page, thold::g_hooked[0].fn = &dcs, thold::g_hookIn[0] = &ours;
    if (!anew) VirtualFree(page, 0, MEM_RELEASE);
    g_dead = false, g_inHook = 0;
    k.on = true;
    eilever::g_started = g_in = true, g_lever = true, g_phase = kLvRun;
    eilever::Tick(k, 1e9);
    Check(!eilever::g_started && !g_dead.load() && !g_in && !thold::g_nHooked && eilever::g_retryAt > eilever::Now() && eilever::g_retryAt < 1e17,
          anew ? "empty items lever: the terrain's module loaded anew: out, not killed, tried again" : "empty items lever: the terrain's module unloaded: out, not killed, tried again");
    if (anew) VirtualFree(page, 0, MEM_RELEASE);
    eilever::g_retryAt = 0, k.on = false;
    thold::g_nHooked = hooked, thold::g_hooked[0] = was, thold::g_hookIn[0] = wasIn;
  }
  // the oracle: the item slot is the lever's from its first tick; captures only while the lever records
  eiskip::Ask(true, true);
  const bool freeQuiet = g_itemsFree.load() && g_quiet.load();
  g_leverWantsRec = true;
  eiskip::Ask(true, true);
  const bool freeRec = g_itemsFree.load() && !g_quiet.load();
  g_leverWantsRec = false;
  eiskip::Ask(false, false);
  Check(freeQuiet && freeRec && !g_itemsFree.load() && !g_quiet.load(), "empty items lever: the oracle leaves the item slot to it from the first tick, and records only when it asks");
  LvEnd();
}
void Look(float planes[6][4], const double f[3], double roll, double half, const float at[3]) {  // a frustum of 2 * half radians each way, looking along f
  const double l = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), F[3] = {f[0] / l, f[1] / l, f[2] / l};
  const double h0[3] = {std::fabs(F[1]) > 0.9 ? 1.0 : 0.0, std::fabs(F[1]) > 0.9 ? 0.0 : 1.0, 0};
  double R[3] = {F[1] * h0[2] - F[2] * h0[1], F[2] * h0[0] - F[0] * h0[2], F[0] * h0[1] - F[1] * h0[0]};
  const double rl = std::sqrt(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
  for (double& x : R) x /= rl;
  const double Up[3] = {R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0]};
  for (int i = 0; i < 6; ++i) {
    double n[3];
    for (int k = 0; k < 3; ++k) {
      const double a = std::cos(roll) * R[k] + std::sin(roll) * Up[k], b = std::cos(roll) * Up[k] - std::sin(roll) * R[k];
      n[k] = i == 0 ? F[k] : i == 1 ? -F[k] : std::sin(half) * F[k] + std::cos(half) * (i == 2 ? a : i == 3 ? -a : i == 4 ? b : -b);
    }
    double d = i == 0 ? -0.1 : i == 1 ? 60000 : 0;
    for (int k = 0; k < 3; ++k) planes[i][k] = static_cast<float>(n[k]), d -= n[k] * at[k];
    planes[i][3] = static_cast<float>(d);
  }
}
// [D3D] EmptyItemSkipView (notes/empty-items-view.md): the even items are not proven, each has one ball in one direction (g_ball), DCS draws those its
// frustum keeps. Four views a frame, ten items each.
ID3D11UnorderedAccessView* g_argsU = nullptr;
struct Ball {
  double az = 0, r = 30;
} g_ball[kN];
constexpr double kBallFar = 3000;
void ViewCam(double az, const eilist::CamKey& k = Key()) {
  SetCam(k);
  float pl[6][4];
  const double f[3] = {std::cos(az), 0, std::sin(az)};
  Look(pl, f, 0.1, 0.6, k.lodZero);
  memcpy(&g_cb11[448], pl, 96);
  const eilist::CamKey at = Key();  // where the balls are seen from
  for (int i = 0; i < kN; i += 2) {
    const double c[3] = {at.lodZero[0] + kBallFar * std::cos(g_ball[i].az), at.lodZero[1], at.lodZero[2] + kBallFar * std::sin(g_ball[i].az)};
    g_inst[i] = true;
    for (int p = 0; p < 6; ++p) g_inst[i] = g_inst[i] && pl[p][0] * c[0] + pl[p][1] * c[1] + pl[p][2] * c[2] + pl[p][3] >= -g_ball[i].r;
  }
}
void Fill(ID3D11UnorderedAccessView* u) {  // DCS's kernel that fills the arguments
  rig::g.ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
  if (eiskip::ChainOpen()) eolive::GuardOther(rig::g.ctx);
  ID3D11UnorderedAccessView* none = nullptr;
  rig::g.ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
}
const eilist::List* ViewListOf(uint64_t id) {
  auto* l = const_cast<eilist::List*>(NewList(id));
  l->move = 250;
  for (float& r : l->reach) r = r > 0 ? 250.0f : 0.0f;
  eiview::View& v = l->view;
  v.p0 = eoracle::Cam{};
  const eilist::CamKey k = Key();
  memcpy(v.p0.lodZero, k.lodZero, 12), memcpy(v.p0.origin, k.origin, 12);
  v.p0.factor = k.factor, v.p0.rtLights = k.rtLights;
  v.cams = {v.p0}, v.layouts = {1}, v.sunLen = 0.05;
  v.harmless.assign(4, ~0u), v.harmless[48 >> 5] &= ~(1u << (48 & 31));
  v.index.assign(kN * 2, 0);
  for (int i = 0; i < kN; i += 2)
    for (int lod = 0; lod < 2; ++lod) {
      eiview::Mask m;
      const double d[3] = {kBallFar * std::cos(g_ball[i].az), 0, kBallFar * std::sin(g_ball[i].az)};
      eiview::Add(d, eiview::kLen * (g_ball[i].r + eiview::kMove) + eiview::kSigma + 0.1, m);
      v.places.push_back({Place(i, lod), static_cast<uint32_t>(1000 + i * 2 + lod)}), v.mask.push_back(m);
      v.index[Place(i, lod) / 8] = static_cast<uint32_t>(v.places.size());
    }
  return l;
}
void ViewChecked() {
  Checked();
  for (int i = 0; i < g_nSites; ++i) g_site[i].comparedView = true;
}
void View() {
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  if (!g_argsU) Check(SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_argsBuf, &ud, &g_argsU)), "empty items view: a view to fill the arguments through");
  for (int i = 0; i < kN; i += 2) g_ball[i] = Ball{i % 4 ? eiview::kPi : 0.0, 30};
  const auto start = [&] {
    LvBuild();
    g_viewWanted = true;
    g_learn = true, LvFrame(), g_learn = false;
    g_next = ViewListOf(50);
    LvFrame();
    ViewChecked();
    g_phase = kLvRun;
    g_mid = [] { Others(), Fill(g_argsU); };
  };
  const auto look = [&](double az, const eilist::CamKey& k = Key()) {
    ViewCam(az, k), Args();
    return LvFrame();
  };
  start();
  const uint64_t east = look(0);
  bool right = true;
  for (int i = 0; i < kN; ++i) right = right && Called(i) == (i % 4 == 0 || i == kN - 1);  // the last one left out is made after the loop
  const uint64_t shown = g_acc.view, west = look(eiview::kPi);
  for (int i = 0; i < kN; ++i) right = right && Called(i) == (i % 4 == 2 || i == kN - 1);
  if (east != 30 || shown != 10 || west != 30) printf("   %llu %llu %llu\n", eiskip::U(east), eiskip::U(shown), eiskip::U(west));
  Check(east == 30 && shown == 10 && west == 30 && right && !g_dead.load(), "empty items view: an item out of the view is left out, and after a head turn at once the others");
  // everything that takes the view part away takes nothing else
  const auto only = [&](const std::function<void()>& set, const std::function<void()>& back) {
    set();
    ViewCam(0), Args();
    const uint64_t n = LvFrame();
    back();
    const uint64_t again = look(0);
    if (n != kN / 2 || again != 30 || g_dead.load()) printf("   %llu then %llu, dead %d, %s\n", eiskip::U(n), eiskip::U(again), g_dead.load() ? 1 : 0, g_viewNot);
    return n == kN / 2 && again == 30 && !g_dead.load();
  };
  const auto mid = [&](std::function<void()> f) { return only([&] { g_mid = f; }, [] { g_mid = [] { Others(), Fill(g_argsU); }, UpObjs({3, 49}), Others(); }); };
  Check(only([] { g_viewWanted = false; }, [] { g_viewWanted = true; }), "empty items view: switched off, only the distance's items are left out");
  Check(mid([] { Others(); }), "empty items view: ... and while the draws' arguments were not seen filled since the chain began");
  Check(mid([] { Others(), Fill(g_otherU); }), "empty items view: ... or only another buffer was");
  Check(mid([] { Fill(g_argsU), Others(); }), "empty items view: ... or they were filled before the chain's last producer");
  Check(mid([] { UpObjs({3, 48}), Others(), Fill(g_argsU); }), "empty items view: ... or another producer brings a type that could fill a hidden place");
  UpObjs({3, 49}), Others();
  Check(mid([] { Others(), UpObjs({3, 48}), Fill(g_argsU); }), "empty items view: ... also one whose dispatch was not seen");
  UpObjs({3, 49}), Others();
  Check(only([] { for (int i = 0; i < g_nSites; ++i) g_site[i].comparedView = false; }, [] { ViewChecked(); }), "empty items view: ... or in a call whose check had not used the masks");
  {
    eilist::CamKey k = Key();
    k.lodZero[0] += 90;
    const uint64_t in = look(0, k);
    k.lodZero[0] += 30;
    const uint64_t out = look(0, k);
    ViewCam(0), Args();
    const float sun[3] = {1, 1, 0};
    memcpy(&g_cb10[704], sun, 12);
    const uint64_t low = LvFrame();
    const uint64_t home = look(0);
    if (in != 30 || out != kN / 2 || low != kN / 2 || home != 30) printf("   %llu %llu %llu %llu (%s, %s)\n", eiskip::U(in), eiskip::U(out), eiskip::U(low), eiskip::U(home), g_whyNot, g_viewNot);
    Check(in == 30 && out == kN / 2 && low == kN / 2 && home == 30, "empty items view: ... 100 m from the list's camera, or under a lower sun");
    k = Key(), k.ortho = 2;
    look(0, k);
    Check(g_calls.size() == kN && !g_dead.load(), "empty items view: ... and a cascade is no view");
  }
  // blocks written to: judged for the distance and for the view apart
  {
    const auto put = [&](uint32_t type, float x) {
      eoracle::Block b{{}, 0, 1};
      b.pos[0] = 96;
      float w[8] = {x, 0, 0};
      memcpy(&w[3], &type, 4);
      Up(bBlk, 7 * 20, &b, 20), Up(bInst, 7 * 4096, w, 32);
    };
    const uint64_t ok = look(0);
    put(49, 0);  // type 49 fills item 0's bucket, whose ball is in the east; here it stands around the camera
    const uint64_t raw = look(0);
    eiguard::Judge(*g_list.load());
    const uint64_t judged = look(0);
    put(3, 0);  // a type without levels
    eiguard::Judge(*g_list.load());
    const uint64_t fine = look(0);
    if (ok != 30 || raw || judged != kN / 2 || fine != 30) printf("   %llu %llu %llu %llu (%s, %s)\n", eiskip::U(ok), eiskip::U(raw), eiskip::U(judged), eiskip::U(fine), g_whyNot, g_viewNot);
    Check(ok == 30 && !raw && judged == kN / 2 && fine == 30, "empty items view: a rewritten block that keeps the distance's proof but not the masks takes the view part only");
  }
  // the key goes on after the list had its check without the masks: that check is made again, once, and then they are used
  {
    const auto rounds = [] {
      g_checkEvery = 1, g_started = false, g_phase = kCheck;
      for (int i = 0; i < 400 && g_phase.load() == kCheck && !g_dead.load(); ++i) LvFrame();
      return g_phase.load() == kLvToRun && !g_dead.load();
    };
    LvBuild();
    g_viewWanted = false;
    g_learn = true, LvFrame(), g_learn = false;
    g_mid = [] { Others(), Fill(g_argsU); };
    ViewCam(0), Args();
    g_next = ViewListOf(60);
    LvFrame();
    const bool first = rounds();
    g_phase = kLvRun;
    LvFrame();
    const uint64_t before = LvFrame();
    g_viewWanted = true;
    LvFrame();
    const bool asked = g_phase.load() == kWaitCheck && !g_next.load();
    const bool second = rounds();
    g_phase = kLvRun;
    LvFrame();
    const uint64_t after = LvFrame();
    g_viewWanted = false, LvFrame(), g_viewWanted = true, LvFrame();
    const bool once = g_phase.load() == kLvRun;
    if (!first || before != kN / 2 || !asked || !second || after != 30 || !once) printf("   %d %llu %d %d %llu %d, phase %d dead %d (%s, %s)\n", first, eiskip::U(before), asked, second, eiskip::U(after), once, g_phase.load(), g_dead.load() ? 1 : 0, g_whyNot, g_viewNot);
    Check(first && before == kN / 2 && asked && second && after == 30 && once, "empty items view: switched on after the list's check, the check is made again once and the masks are used");
    g_next = ViewListOf(61);
    g_phase = kOff;  // Stop's first line, between the frame's look at the phase and the lever's change of it
    LeverFrame(kLvRun, __rdtsc());
    Check(g_phase.load() == kOff, "empty items lever: a stop in the middle of a frame's start stays a stop");
    LvEnd();
  }
  {
    eiview::Masks m;
    m.cur.All(), m.Mark(-1);
    Check(m.all && m.bucket.empty(), "empty items view: a level without a bucket hides nothing and takes no memory");
  }
  // four views a frame, the head turning fast, balls of all sizes at every edge; every left-out place is read back
  {
    std::mt19937 g(7);
    std::uniform_real_distribution<double> u(0, 1);
    for (int i = 0; i < kN; i += 2) g_ball[i] = Ball{u(g) * 2 * eiview::kPi, i % 8 ? 5 + 100 * u(g) : 1500};
    start();
    g_perCall = 10;
    double az = 0;
    uint64_t left = 0, held = 0, wrong = 0, edge = 0;
    for (int f = 0; f < 400 && !g_dead.load(); ++f) {
      az += (u(g) - 0.5) * 2.5;
      NextFrame();
      for (int v = 0; v < 4; ++v) {
        const double a = f % 2 ? az + v * 0.2 : g_ball[(f / 2 * 2 + v * 10) % kN].az + (v & 1 ? 0.6 : -0.6) + (u(g) - 0.5) * 0.05;  // at an edge of the frustum
        ViewCam(a), Args();
        g_calls.clear();
        const uint64_t was = g_acc.view;
        Chain(), Terr();
        for (int i = v * 10; i < v * 10 + 10; i += 2) wrong += g_inst[i] && !Called(i), held += g_inst[i], edge += g_inst[i] && std::fabs(std::fabs(std::remainder(a - g_ball[i].az, 2 * eiview::kPi)) - 0.6) < 0.05;
        left += g_acc.view - was;
      }
      if (f % 4 == 3) rig::g.ctx->Flush();
    }
    NextFrame(), Chain();
    for (int i = 0; i < 200 && c_read.load() == 0; ++i) gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx), NextFrame(), Chain();
    if (wrong || left <= 1500 || held <= 1000 || edge <= 100 || g_dead.load() || !c_read.load()) printf("   left %llu held %llu edge %llu wrong %llu read %llu dead %d\n", eiskip::U(left), eiskip::U(held), eiskip::U(edge), eiskip::U(wrong), eiskip::U(c_read.load()), g_dead.load() ? 1 : 0), Say1("KILLED");
    Check(!wrong && left > 1500 && held > 1000 && edge > 100 && !g_dead.load() && c_read.load(), "empty items view: four views a frame and a fast head: every item with something in the view is drawn, and the counts read back agree");
    // the read-back sees masks that are wrong
    auto* l = const_cast<eilist::List*>(g_list.load());
    for (auto& m : l->view.mask) m = eiview::Mask{};
    for (int f = 0; f < 200 && !g_dead.load(); ++f) {
      NextFrame();
      ViewCam(g_ball[0].az), Args(), Chain(), Terr();
      gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
    }
    Check(g_dead.load() && Say1("a count other than 0"), "empty items view: masks that are wrong end the lever for the session");
  }
  g_perCall = kN, g_mid = {};
  LvEnd();
  g_viewWanted = false;
  g_argsU->Release(), g_argsU = nullptr;
}
// [D3D] EmptyItemSkipFlight after the flight round 20261222-0325 (notes/empty-items-flight.md, "The first flight"): the birds' producer, recordings nothing
// can be proven from, a check that runs out of time, the list for the way ahead.
ID3D11Buffer *g_birdB[2] = {}, *g_birdCb = nullptr;  // t7 of 24 bytes, t8 of 36; b0
ID3D11ShaderResourceView* g_birdSv[2] = {};
alignas(16) uint8_t g_csPass[0x100], g_csBlock[0x80], g_csDeps[2][0x20], g_csFx[0x60], g_csBytes[96];
const void* g_csFxAt = g_csFx;
bool BirdBufs() {
  bool ok = true;
  for (int i = 0; i < 2; ++i) {
    const UINT stride = i ? eilist::kBirdRoute : eilist::kBirdStride;
    D3D11_BUFFER_DESC d{stride * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
    ok = ok && SUCCEEDED(rig::g.dev->CreateBuffer(&d, nullptr, &g_birdB[i])) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(g_birdB[i], nullptr, &g_birdSv[i]));
  }
  D3D11_BUFFER_DESC d{96, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  return ok && SUCCEEDED(rig::g.dev->CreateBuffer(&d, nullptr, &g_birdCb));
}
void BirdFree() {
  for (int i = 0; i < 2; ++i) {
    if (g_birdSv[i]) g_birdSv[i]->Release();
    if (g_birdB[i]) g_birdB[i]->Release();
    g_birdSv[i] = nullptr, g_birdB[i] = nullptr;
  }
  if (g_birdCb) g_birdCb->Release();
  g_birdCb = nullptr;
}
// DCS applies the birds' pass: its $Globals (b0) stand behind a second dependency from another register.
void BirdApply(int32_t type) {
  memset(g_csPass, 0, sizeof(g_csPass)), memset(g_csBlock, 0, sizeof(g_csBlock)), memset(g_csDeps, 0, sizeof(g_csDeps)), memset(g_csFx, 0, sizeof(g_csFx)), memset(g_csBytes, 0, sizeof(g_csBytes));
  P(g_csPass + 0xd8, g_csBlock), U(g_csBlock + 0x20, 2), P(g_csBlock + 0x28, g_csDeps[0]);
  U(g_csDeps[0], 10), U(g_csDeps[0] + 4, 2), U(g_csDeps[1] + 4, 1), P(g_csDeps[1] + 8, &g_csFxAt);
  P(g_csFx + 0x10, g_birdCb), P(g_csFx + 0x20, g_csBytes), U(g_csFx + 0x28, 96);
  memcpy(g_csBytes + 8, &type, 4);
}
void BirdRun() { eiskip::ApplyHook(g_csPass, 0, nullptr, 0); }
void BirdDispatch(ID3D11ShaderResourceView* route) {
  rig::g.ctx->CSSetConstantBuffers(0, 1, &g_birdCb);
  Produce(eolive::kParseAux, {{3, g_sv[bObj]}, {4, g_sv[bLod]}, {7, g_birdSv[0]}, {8, route}}, 1);
}
void Birds() {
  const struct {
    const char* what;
    std::function<void()> mid;
    bool kept;
  } cases[] = {
      {"of a harmless type, the chain is used", [] { BirdApply(4), BirdRun(), BirdDispatch(g_birdSv[1]); }, true},
      {"two of them, each with its Apply, the same", [] { BirdApply(4), BirdRun(), BirdDispatch(g_birdSv[1]), BirdApply(5), BirdRun(), BirdDispatch(g_birdSv[1]); }, true},
      {"of a type that fills a place called empty: DCS's", [] { BirdApply(50), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"the second of such a type: DCS's", [] { BirdApply(4), BirdRun(), BirdDispatch(g_birdSv[1]), BirdApply(50), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"no type: DCS's", [] { BirdApply(-1), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"a type past the table: DCS's", [] { BirdApply(4000), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"without an Apply seen: DCS's", [] { BirdDispatch(g_birdSv[1]); }, false},
      {"a second dispatch on one Apply: DCS's", [] { BirdApply(4), BirdRun(), BirdDispatch(g_birdSv[1]), BirdDispatch(g_birdSv[1]); }, false},
      {"another Apply before the dispatch: DCS's", [] { BirdApply(4), BirdRun(), eiskip::ApplyHook(g_passOther, 0, nullptr, 0), BirdDispatch(g_birdSv[1]); }, false},
      {"constants still to be uploaded: DCS's", [] { BirdApply(4), g_csFx[0x5c] = 1, BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"constants DCS does not manage: DCS's", [] { BirdApply(4), g_csFx[0x5c] = 0x80, BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"another buffer bound than the one applied: DCS's", [] { BirdApply(4), P(g_csFx + 0x10, g_b[bCb10]), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"a pass that cannot be read: DCS's", [] { BirdApply(4), P(g_csPass + 0xd8, reinterpret_cast<void*>(16)), BirdRun(), BirdDispatch(g_birdSv[1]); }, false},
      {"24 bytes with another t8: a shape nobody has read, DCS's", [] { BirdApply(4), BirdRun(), BirdDispatch(g_sv[bBlk]); }, false},
  };
  for (const auto& c : cases) {
    Build();
    g_mid = c.mid;
    const uint64_t left = OnFrame1();
    Check(left == (c.kept ? static_cast<uint64_t>(kN / 2) : 0) && !g_dead.load(), (std::string("empty items guard: birds ") + c.what).c_str());
  }
  // the Apply of the frame before says nothing of this frame's dispatch
  Build();
  g_mid = {};
  OnFrame1();
  BirdApply(4), BirdRun();
  g_mid = [] { BirdDispatch(g_birdSv[1]); };
  Check(!OnFrame1() && !g_dead.load(), "empty items guard: birds with the Apply of an earlier frame: DCS's");
  g_mid = {};
}
// Recordings as the oracle makes them, of the items of this file: the types at even items stand in the ground details' list, so every level of an odd item
// is proven, as in File(). Chain 1 has another zoom, and a producer of a shape nobody has read.
std::unique_ptr<eolive::LeverRec> Recorded(bool second, bool first = true) {
  auto rec = std::make_unique<eolive::LeverRec>();
  std::vector<eoracle::Obj> ob(100);
  std::vector<eoracle::Lod> ls(100);
  for (int i = 0; i < 100; ++i) ob[i] = {}, ls[i] = {}, ob[i].lodCount = 1, ob[i].lodStart = i, ob[i].lightIndex = -1, ls[i].mask = -1, ls[i].iFragment = 1000 + i;
  std::vector<eoracle::Block> bl(64);
  for (int b : {3, 7, 32}) bl[b].count = 1;  // one instance of type 0, an even item's
  const eoracle::SubObj none{};
  auto tab = [&](const char* n, const void* p, size_t b) { rec->s.tab[n].assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + b); };
  tab("3", ob.data(), 6400), tab("4", ls.data(), 4800), tab("8", bl.data(), 1280), tab("5", &none, sizeof(none));
  rec->s.pool[1].assign(8, 0);
  rec->watch = kGen;
  for (int k = 0; k < 2; ++k) {
    if (!(k ? second : first)) continue;
    auto c = std::make_unique<eitems::Chain>();
    c->name = "c" + std::to_string(k), c->chain = k, c->layout = 1;
    eilist::CamKey key = Key();
    if (k) key.factor = 4;
    memcpy(c->cam.origin, key.origin, 12), memcpy(c->cam.lodZero, key.lodZero, 12), c->cam.rtLights = key.rtLights, c->cam.factor = key.factor, c->cam.ortho = key.ortho, c->cam.orthoDist = key.orthoDist;
    c->meta = {{"t3", "3"}, {"t4", "4"}, {"t8", "8"}, {"sub", "5"}, {"foreign", "0"}, {"watch", std::to_string(kGen)}};
    for (uint32_t b : {3u, 7u, 32u}) c->near3.push_back({b, 1});
    c->t9 = {3, 7, 32};
    eitems::Aux a;
    a.x = 1, a.stride = 32, a.cb0.assign(64, 0), a.list.assign(kN * 32, 0), a.cb0[48] = kN;
    for (int i = 0, n = 0; i < kN; i += 2)
      for (int l = 0; l < 2; ++l) a.list[n++ * 32 + 24] = static_cast<uint8_t>(i * 2 + l);
    c->aux.push_back(a);
    if (k) a.stride = 20, a.x = 2, c->aux.push_back(a);
    for (int i = 0; i < kN; ++i)
      for (int l = 0; l < 2; ++l) c->draws.push_back({0, 0, static_cast<uint32_t>(1000 + i * 2 + l), Place(i, l) * 4});
    rec->ch.push_back(std::move(c));
  }
  return rec;
}
eilist::CamKey OtherZoom() {
  eilist::CamKey k = Key();
  k.factor = 4;
  return k;
}
void LearnTypes() {
  g_learn = true, LvFrame(), g_learn = false;
}
void Unprovable() {
  LvBuild();
  UpObjs({0});  // an even item's type
  LearnTypes();
  auto rec = Recorded(true);
  eitems::Made m;
  auto l = std::make_unique<eilist::List>();
  const std::string why = eitems::MakeList(rec->s, rec->ch, m, 250);
  const bool made = why.empty() && !eitems::ListOf(m, *l);
  if (!made) printf("   %s\n", why.c_str());
  Check(made && m.used == 1 && l->cams.size() == 1 && l->proven == kN && m.left.find("c1: a producer of a shape nobody has read (producers 32x1 20x2)") == 0,
        "empty items lever: a recording nothing can be proven from is left out and named, the list stands on the others");
  if (!made) return LvEnd();
  l->id = 60, g_next = l.release();
  LvFrame(), Checked(), g_phase = kLvRun;
  const uint64_t kept = LvFrame();
  SetCam(OtherZoom());
  const uint64_t out = LvFrame();
  const bool zoom = !strcmp(g_whyNot, "zoom") && g_calls.size() == kN;
  SetCam(Key());
  g_mid = [] { Aux1(g_sv[bOther], 2); };
  const uint64_t shape = LvFrame();
  const bool all = g_calls.size() == kN;
  g_mid = {};
  const uint64_t back = LvFrame();
  Check(kept == kN / 2 && !out && zoom && !shape && all && back == kN / 2 && !g_dead.load(),
        "empty items lever: ... nothing is left out in its chain, nor in one of a camera the list knows with the producer the proof could not read");
  if (kept != kN / 2 || out || shape || back != kN / 2) printf("   %llu %llu %llu %llu (%s)\n", eiskip::U(kept), eiskip::U(out), eiskip::U(shape), eiskip::U(back), g_whyNot);
  LvEnd();
}
void OutOfTime() {
  auto start = [](int phase) {
    LvBuild();
    g_perCall = kN / 2;
    UpObjs({3, 49});
    LearnTypes();
    g_next = NewList(70);
    LvFrame();
    Unchecked();
    g_phase = phase, g_started = false;
  };
  auto run = [](int most, bool twice = true) {
    int n = 0;
    for (; n < most && (g_phase.load() == kCheck || g_phase.load() == kCheck2) && !g_dead.load(); ++n) {
      const float zero[4] = {};
      rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
      NextFrame(), Chain(), Terr();
      if (twice) Chain(), Terr();
    }
    return n;
  };
  for (const bool control : {true, false}) {
    start(kCheck);
    run(control ? 5 : 60);
    const bool at = control == (g_checkRound < 0);
    g_next = NewList(71);
    g_clockStands = false;
    g_checkT0 = __rdtsc() - static_cast<uint64_t>((control ? 16 : 46) * g_tscUs * 1e6);
    g_calls.clear(), NextFrame(), Chain(), Terr();
    const uint64_t left = LvFrame() + LvFrame();
    Check(at && !g_dead.load() && !Say1("KILLED") && Say1("check given up after") && !g_list.load() && !g_next.load() && g_phase.load() == kLvWait && !left && g_gaveUp.exchange(false) &&
              std::none_of(g_site, g_site + g_nSites, [](const Site& s) { return s.compared; }),
          control ? "empty items lever: a control that runs out of time takes the list, not the lever, and nothing is left out"
                  : "empty items lever: a check that runs out of time takes the list, not the lever, and nothing is left out");
  }
  // a list dropped while the worker puts the check's hooks in: the render thread read the phase before the worker's step. No check goes on without a list
  for (const int now : {kCheck, kCheck2, kLvRun, kOff}) {
    start(kCheck);
    g_phase = now, g_dropReq = true;
    LeverFrame(kWaitCheck, __rdtsc());
    const int after = g_phase.load();
    bool calm = after == (now == kOff ? kOff : kLvWait) && !g_list.load() && !g_cand.load() && !g_checkThis;
    if (calm && now != kOff)  // else the frames below would read a list that is not there
      for (int n = 0; n < 60; ++n) calm = calm && !LvFrame() && !g_checkThis;
    Check(calm && !g_dead.load(), "empty items lever: a list dropped beside the worker's step to the check leaves no check behind, and a stop stays one");
  }
  // a difference is still the end, whatever the clock says
  start(kCheck);
  run(40);
  g_inst[1] = true;  // an item the list calls empty draws a pixel
  run(100);
  Check(g_dead.load() && Say1("KILLED: the check: another image") && !Say1("given up"), "empty items lever: a difference in the check still ends it for the session");
  if (!g_dead.load() || !Say1("another image")) printf("   phase %d, round %d, dead %d, %s\n", g_phase.load(), g_checkRound, g_dead.load() ? 1 : 0, g_lines.empty() ? "" : g_lines.back().c_str());
  g_inst[1] = false;
  // round 20261222-0325: every chain refused. The calls are asked side by side, not one after the other, and the check is through without a comparison.
  const int pass = g_passIx.exchange(0);
  start(kCheck);
  g_perCall = kN / 4;
  g_blocks.push_back(50);
  int frames = 0;
  for (; frames < 900 && g_phase.load() == kCheck && !g_dead.load(); ++frames) {
    NextFrame();
    for (int i = 0; i < 12; ++i) Chain(), Terr();
  }
  int compared = 0, sites = g_nSites;
  for (int i = 0; i < g_nSites; ++i) compared += g_site[i].compared;
  const bool through = g_phase.load() == kLvToRun && !g_dead.load() && !g_checkFull.load();
  Checked();
  for (int i = 0; i < g_nSites; ++i) g_site[i].compared = false;
  g_phase = kLvRun;
  const uint64_t left = LvFrame();
  Check(through && sites == 12 && !compared && frames < 30 + 12 * 7 + 10 * 7 + 60 && !left,
        "empty items lever: refused calls are waited for side by side; a check that compared nothing leaves nothing out and is no first check");
  if (!through || frames >= 244) printf("   %d frames, phase %d, sites %d, compared %d\n", frames, g_phase.load(), sites, compared);
  g_passIx = pass;
  // one that compared in every round is
  start(kCheck);
  run(400);
  Check(g_phase.load() == kLvToRun && g_checkFull.load() && !g_dead.load(), "empty items lever: a check that compared calls in all four rounds is a first check");
  LvEnd();
}
// DCS streams while a check runs (round 20261222-1052: one view of one of 925 items was another one in the second making, and the lever ended after 6 s).
int g_making = 0;             // of the render call that runs, from 0
int g_callNow = 0;            // of the frame
std::function<void()> g_mk;   // before each making
bool LeavesOut() { return g_call && g_call->leave; }
void Moving() {
  ID3D11Texture2D* tx[3] = {};
  ID3D11ShaderResourceView* sv[3] = {};
  bool ok = true;
  for (int i = 0; i < 3; ++i) {
    const D3D11_TEXTURE2D_DESC d{64u << 2 * i, 64u << 2 * i, 7u + 2 * i, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ok = ok && SUCCEEDED(rig::g.dev->CreateTexture2D(&d, nullptr, &tx[i])) && SUCCEEDED(rig::g.dev->CreateShaderResourceView(tx[i], nullptr, &sv[i]));
  }
  Check(ok, "empty items lever: textures for the test");
  if (!ok) return;
  int now = 0;           // which of the three item 6 (25 in the second call) has
  float word = 0;        // a constant of it
  bool fault = false;    // the lever's: with an item left out before it, item 8 is drawn with another constant
  auto start = [&](int phase = kCheck) {
    LvBuild();
    UpObjs({3, 49}), LearnTypes();
    g_perCall = kN / 2;
    g_next = NewList(90);
    LvFrame();
    if (phase == kCheck) Unchecked();
    g_phase = phase, g_started = false;
    now = 0, word = 0, fault = false, g_mk = {}, g_making = -1;
    g_inside = [&](int i) {
      ID3D11ShaderResourceView* v = sv[i % 20 == 6 ? now : 0];
      tholdtest::g_srv[0] = v, rig::g.ctx->PSSetShaderResources(3, 1, &v);
      tholdtest::g_cbv[3] = i % 20 == 6 ? word : 0, tholdtest::g_cbv[5] = fault && i == 8 && LeavesOut() ? 1.0f : 0.0f;
    };
    tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) {
      ++g_making;
      if (g_mk) g_mk();
      DcsTerr(a, b, c, d);
    };
  };
  auto frame = [&] {
    const uint64_t was = g_acc.skipped + g_acc.late;
    const float zero[4] = {};
    rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
    NextFrame();
    for (g_callNow = 0; g_callNow < 2; ++g_callNow) g_making = -1, Chain(), Terr();
    return g_acc.skipped + g_acc.late - was;
  };
  auto run = [&](int most = 1200) {
    for (int n = 0; n < most && (g_phase.load() == kCheck || g_phase.load() == kCheck2) && !g_dead.load(); ++n) frame();
    return g_phase.load() == kLvToRun && !g_dead.load();
  };
  auto used = [&] {  // items left out in a frame of the run
    g_phase = kLvRun, g_mk = {}, g_acc = Acc{};
    return frame();
  };
  auto lines = [](const char* part) { return static_cast<int>(std::count_if(g_lines.begin(), g_lines.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; })); };
  auto show = [&](bool good) {
    if (good) return;
    printf("   phase %d round %d dead %d\n", g_phase.load(), g_checkRound, g_dead.load() ? 1 : 0);
    for (size_t i = g_lines.size() > 14 ? g_lines.size() - 14 : 0; i < g_lines.size(); ++i) printf("   %s\n", g_lines[i].c_str());
  };
  auto verdict = [&](bool good, const char* what) { Check(good, what), show(good); };
  start();
  bool good = run() && !lines("not judged");
  const uint64_t whole = used();
  verdict(good && whole >= 18, "empty items lever: the stand-in with textures passes its check when nothing streams");
  // a finished load taken over between the makings: once, wherever it falls, and it is asked again
  for (int at = 1; at <= 4; ++at) {
    start();
    uint64_t in = 0;  // the frame of it
    g_mk = [&] {
      if (g_checkRound != 2 || g_callNow) return;
      if (g_making == 1 && !in) now = (now + 1) % 3, in = g_frame;
      else if (g_making == at && in == g_frame) now = 2;
    };
    good = run() && lines("not judged phase=1 round=2 call=0") == 1 && Say1("srv.PS.t3") && Say1("64x64 mips=7") && Say1("256x256 mips=9") && Say1("rounds=4 made=8 ") && Say1("not_judged=1 calls_not_used=0");
    good = used() == whole && good;
    verdict(good, at == 1 ? "empty items lever: a texture DCS's streaming exchanges between the two makings is no verdict: the call is asked again, and passes" : "empty items lever: ... wherever in the makings a second one falls");
  }
  {  // again and again, for 12 tries
    start();
    int n = 0;
    g_mk = [&] { if (g_checkRound == 0 && g_callNow == 0 && g_making == 1 && n < 12) now = (now + 1) % 3, ++n; };
    good = run() && lines("not judged phase=1 round=0 call=0") == 12 && Say1("not_judged=12 calls_not_used=0");
    verdict(used() == whole && good, "empty items lever: ... 12 times one after the other as well");
  }
  {  // always: the bound
    start();
    g_mk = [&] { if (g_checkRound >= 0 && g_callNow == 0) now = (now + 1) % 3; };
    good = run() && lines("not judged phase=1 round=0 call=0") == 16 && lines("is not used with this list") == 1 && Say1("made=4 ") && Say1("calls_not_used=1") && lines("check phase=1 round=0 call=0 ") == 0;
    const uint64_t rest = used();
    verdict(good && rest && rest < whole && g_acc.unchecked == 1, "empty items lever: a call for which DCS never stands still is given up after 16 tries, does not count as compared, and is DCS's; the other one is used");
  }
  {  // a constant
    start();
    bool done = false;
    g_mk = [&] { if (!done && g_checkRound == 1 && g_making == 1) word = 5, done = true; };
    good = run() && lines("not judged phase=1 round=1") == 1 && Say1("at=constants.VS.b0[3] in order: left_out 00000000; dcs 40a00000; dcs 40a00000; left_out 40a00000; dcs 40a00000");
    verdict(used() == whole && good, "empty items lever: a constant DCS changes between the makings is no verdict, and the log has it from each making");
  }
  // the control
  {
    start();
    bool done = false;
    g_mk = [&] { if (!done && g_checkRound < 0 && g_making == 1) now = (now + 1) % 3, done = true; };
    good = run() && lines("not judged phase=1 round=-1") == 1 && !Say1("KILLED") && Say1("made=8 ");
    verdict(used() == whole && good, "empty items lever: DCS's own call made twice that differs once is made twice again");
    start();
    g_mk = [&] { if (g_checkRound < 0 && g_callNow == 0) now = (now + 1) % 3; };
    good = run() && lines("not judged phase=1 round=-1") == 16 && !Say1("KILLED") && Say1("made=4 ") && Say1("calls_not_used=1");
    const uint64_t rest = used();
    g_next = NewList(91), LvFrame(), g_perCall = kN / 2;
    g_checkRounds = 1, g_phase = kCheck2, g_started = false, g_lines.clear(), g_mk = {};
    good = run() && good && Say1("check done phase=5 calls=2 rounds=1 made=2 ");
    verdict(rest && rest < whole && used() == whole && good, "empty items lever: a control that always differs takes its call out of this list, not the lever; the next list asks it again, with DCS's own two calls beside it");
  }
  // the lever's own fault
  {
    start(), fault = true;
    run();
    verdict(g_dead.load() && Say1("KILLED: the check: another command, binding or constant") && lines("check phase=1") == 1 && !lines("not judged"), "empty items lever: a fault of the lever ends it at the first check");
    start(), fault = true;
    bool done = false;
    g_mk = [&] { if (!done && g_checkRound == 0 && g_making == 3) now = (now + 1) % 3, done = true; };
    run();
    verdict(g_dead.load() && Say1("KILLED: the check: another command, binding or constant") && lines("not judged") == 2 && lines("check phase=1") >= 1, "empty items lever: ... and when a texture was exchanged beside it, with the next making");
    start(), fault = true;
    done = false;
    g_mk = [&] { if (!done && g_checkRound == 0 && g_making == 1) now = (now + 1) % 3, done = true; };
    run();
    verdict(g_dead.load() && Say1("KILLED: the check: another command, binding or constant") && !lines("not judged"), "empty items lever: ... at once when DCS's own two calls around it are equal");
    start(), fault = true;
    g_mk = [&] { if (g_checkRound >= 0 && g_callNow == 0) now = (now + 1) % 3; };
    good = run();
    const uint64_t rest = used();
    verdict(good && rest && rest < whole && Say1("is not used with this list"), "empty items lever: ... and where DCS never stands still it stays out of the picture: nothing is left out there");
    // an item called empty that draws: another image, with a texture exchanged in the same makings
    start();
    done = false;
    g_mk = [&] { if (!done && g_checkRound == 0 && g_making == 1) now = (now + 1) % 3, done = true; };
    g_inst[1] = true;
    run();
    g_inst[1] = false;
    verdict(g_dead.load() && Say1("KILLED: the check: another image"), "empty items lever: ... another image as well");
  }
  // targets that cannot be compared: a call the list is not used in
  {
    start();
    g_mk = {};
    for (int n = 0; n < 1200 && g_phase.load() == kCheck && !g_dead.load(); ++n) {
      NextFrame();
      rig::g.ctx->OMSetRenderTargets(0, nullptr, nullptr), g_callNow = 0, Chain(), Terr();
      rig::g.ctx->OMSetRenderTargets(1, &rig::g.rtv[0], g_dsv), g_callNow = 1, Chain(), Terr();
    }
    good = g_phase.load() == kLvToRun && !g_dead.load() && Say1("its targets cannot be compared") && Say1("made=4 ");
    const uint64_t rest = used();
    verdict(good && rest && rest < whole, "empty items lever: a call whose targets cannot be compared is DCS's; the lever stays");
  }
  // DCS passes over the item that was read as drawn for certain, because it was unloaded in between
  for (const bool byDcs : {true, false}) {
    start();
    run();
    g_phase = kLvRun, g_mk = {}, g_acc = Acc{};
    static bool unload;
    unload = byDcs;
    g_tail = [] {
      if (g_callNow) return;
      if (unload) g_itSeen[0xa0] = 0;
      Unseen(9);
    };
    frame();
    const bool cut = g_acc.cut == 1;
    g_tail = {}, g_acc = Acc{};
    const uint64_t rest = frame();
    verdict(cut && (byDcs ? !g_dead.load() && Say1("cut by DCS") && rest && rest < whole : g_dead.load() && Say1("(cut)")),
            byDcs ? "empty items lever: an item unloaded between its reading and DCS's test takes its call out for the session, not the lever" : "empty items lever: ... and one that DCS passes over without that is the end, as before");
  }
  // the measurement ends when the bound is reached
  LvEnd();
  CheckOnce([] { g_checkRound = -1, g_inside = [](int i) { if (i == 6) tholdtest::g_drawArg = g_calls.size(); }; });
  const bool alive = !g_dead.load() && Say1("not judged phase=1 round=-1");
  for (int i = 0; i < 600 && !g_dead.load(); ++i) g_calls.clear(), NextFrame(), Chain(), Terr();
  verdict(alive && g_dead.load() && lines("not judged phase=1 round=-1") == 16 && Say1("KILLED: the check cannot judge") && !Say1("KILLED: the check: "), "empty items skip: a control that differs every time ends the measurement without a verdict");
  LvEnd();
  ID3D11ShaderResourceView* none = nullptr;
  rig::g.ctx->PSSetShaderResources(3, 1, &none);
  for (int i = 0; i < 3; ++i) sv[i]->Release(), tx[i]->Release();
  g_mk = {}, g_inside = {}, tslots::g_terrOrig = &DcsTerr;
}
// A read-back that does not come: the state in which five of the flight's tests failed together under load. The chain holds, no list helps, and the log says why.
void LostBack() {
  static int still;
  for (const bool comes : {true, false}) {
    LvBuild();
    UpObjs({3, 49}), LearnTypes();
    g_next = NewList(95);
    LvFrame(), Checked(), g_phase = kLvRun;
    still = 0;
    g_mapBack = [](ID3D11DeviceContext*, ID3D11Buffer*, D3D11_MAPPED_SUBRESOURCE*) -> HRESULT { return ++still, DXGI_ERROR_WAS_STILL_DRAWING; };
    const auto used = [] { return std::any_of(std::begin(g_back), std::end(g_back), [](const Back& b) { return b.used; }); };
    int n = 0;
    for (; n < 64 && !used(); ++n) LvFrame();
    const bool copied = used();
    for (n = 0; n < kLostFrames - 1; ++n) LvFrame();
    const bool lives = !g_dead.load();
    LvFrame();
    if (comes) {
      LvBuild();  // the copies go with the state; the next ones come at once
      UpObjs({3, 49}), LearnTypes(), g_next = NewList(96), LvFrame(), Checked(), g_phase = kLvRun, g_mapBack = &MapBack;
      uint64_t left = 0;
      for (n = 0; n < 2 * kLostFrames; ++n) left += LvFrame();
      Check(copied && !g_dead.load() && left == 2 * kLostFrames * (kN / 2) && c_read.load() > 10 && !c_lost.load(), "empty items lever: with the GPU a few frames behind every read-back comes, and nothing ends");
      continue;
    }
    const uint64_t left = LvFrame();
    const bool holds = !strcmp(g_whyNot, "ok");
    g_next = NewList(97), LvFrame();
    Check(copied && lives && g_dead.load() && !left && holds && !LvFrame() && Say1("KILLED: a read-back was lost: the GPU had not made it after 240 frames"),
          "empty items lever: a read-back that is not there after 240 frames ends it, no list after that is used, and the log says so");
  }
  g_mapBack = &MapBack;
  LvEnd();
}
void WayAhead() {
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::Keys k;
  k.on = k.flight = true;
  const auto at = [](double t, double x) {
    eilever::Pos p{t, {}};
    for (int i = 0; i < 3; ++i) p.p[i] = static_cast<double>(Key().origin[i]) + Key().lodZero[i];
    p.p[0] += x;
    return p;
  };
  const uint32_t count = eolive::g_countWatch;
  eolive::g_countWatch = 0;  // as when the recordings have ended
  eilever::g_mem = Recorded(true);
  eilever::g_pos.clear();
  const bool early = eilever::Along(k, 100);
  const bool soon = !early && !g_next.load() && eilever::g_mem && eilever::PathDue(nullptr, 101);
  eilever::g_pos = {at(100, -250), at(101, 0)};
  const bool made = eilever::Along(k, 101);
  const eilist::List* l = g_next.load();
  Check(soon && made && l && l->gen == kGen && l->cams.size() == 1 && l->cams[0].path[0] == 3750 && l->cams[0].slack == eilist::kOriginSlack && l->proven == kN,
        "empty items lever: in flight the first list is for the way ahead, once the speed is known, without the recording nothing is proven from");
  LvFrame(), Checked(), g_phase = kLvRun;
  eilist::CamKey later = Key();
  later.origin[0] += 1984, later.lodZero[0] += 500;  // 10 s on, DCS has moved the origin
  const uint64_t here = LvFrame();
  SetCam(later);
  const uint64_t there = LvFrame();
  later.factor = 4, SetCam(later);
  const uint64_t zoom = LvFrame();
  SetCam(Key());
  Check(here == kN / 2 && there == kN / 2 && !zoom && !g_dead.load(), "empty items lever: ... it holds there under the origin of then, and its chain without a proof stays DCS's");
  if (here != kN / 2 || there != kN / 2) printf("   %llu %llu %llu (%s)\n", eiskip::U(here), eiskip::U(there), eiskip::U(zoom), g_whyNot);
  g_dropReq = true, LvFrame();
  FreeRetired();
  // recordings of another watch, and such that prove nothing at all: no list, they go, and others are made soon
  Chain();
  eilever::g_mem = Recorded(true), eilever::g_mem->watch = kGen + 2;
  eilever::g_backoff = eilever::kFlightBackoff;
  const bool other = !eilever::Along(k, 200) && !eilever::g_mem && !g_next.load() && eilever::g_nextRecAt == 210;
  eilever::g_mem = Recorded(true, false);
  const bool none = !eilever::Along(k, 300) && !eilever::g_mem && !g_next.load() && eilever::g_nextRecAt == 320;
  for (int i = 0; i < 6; ++i) eilever::Later(k, 400);
  Check(other && none && eilever::g_nextRecAt == 460, "empty items lever: ... recordings without a list go, and new ones are made after 10 s, at most 60 s, not after 5 minutes");
  eolive::g_countWatch = count;
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, eilever::g_nextRecAt = 0, eilever::g_backoff = eilever::kBackoff, eilever::g_notYet.clear();
  LvEnd();
}
// DCS's writes of a streamed block: its entry, then n instances of one type.
eoracle::Block At(float x, float z, uint32_t n) { return {{x, 20, z}, 1, n}; }
std::vector<uint32_t> Insts(uint32_t type) {
  std::vector<uint32_t> w(1024, 0xffff);
  for (int i = 0; i < 128; ++i) w[i * 8 + 3] = type;
  return w;
}
void Stream(uint32_t b, const eoracle::Block& blk, uint32_t type, uint32_t send) {
  const std::vector<uint32_t> w = Insts(type);
  Up(bBlk, b * 20, &blk, 20), Up(bInst, b * 4096, w.data(), send * 32);
}
// Recordings with types whose level is chosen near by: type t < 80 with t % 4 == 2 (the first draw of an item that is proven) within reach of its level, which far(t) sets
std::unique_ptr<eolive::LeverRec> Flying(const std::function<float(int)>& far) {
  auto rec = Recorded(false);
  auto* ob = reinterpret_cast<eoracle::Obj*>(rec->s.tab["3"].data());
  auto* ls = reinterpret_cast<eoracle::Lod*>(rec->s.tab["4"].data());
  for (int t = 2; t < 2 * kN; t += 4) ob[t].lodsMaxFar = ls[t].d[3] = far(t);
  return rec;
}
constexpr uint64_t kHalf = kN / 2;
// An aircraft at 250 m/s: DCS streams blocks in all the time, and lists them at once.
void Streams() {
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::Keys k;
  k.on = k.flight = true;
  const uint32_t count = eolive::g_countWatch;
  const int last = eolive::g_chainsLast;
  eolive::g_countWatch = 0;
  eilever::g_mem = Flying([](int) { return 100.0f; });
  const auto fly = [&](double t) {
    eilever::Pos a{t - 1, {}}, b{t, {}};
    for (int i = 0; i < 3; ++i) a.p[i] = b.p[i] = static_cast<double>(Key().origin[i]) + Key().lodZero[i];
    a.p[0] -= 250;
    eilever::g_pos = {a, b};
    return eilever::Along(k, t);
  };
  const auto adopt = [] { LvFrame(), Checked(), g_phase = kLvRun, g_started = false; };
  const auto off = [](float z) {  // beside the way
    eilist::CamKey c = Key();
    c.lodZero[2] += z;
    SetCam(c);
    const uint64_t n = LvFrame();
    SetCam(Key());
    return n;
  };
  const bool made = fly(100);
  adopt();
  const uint64_t clear = LvFrame();
  Stream(40, At(2000, 650, 4), 2, 4), g_blocks.push_back(40);  // 700 m beside the way: item 1 is not drawn within 500 m of it, but could be within 1000
  const uint64_t fresh = LvFrame();
  eiguard::Judge(*g_list.load());
  const uint64_t far0 = off(0), far520 = off(520), far480 = off(480);
  Check(made && clear == kHalf && !fresh && far0 == kHalf && !g_dead.load(), "empty items lever: a block streamed in beside the way of a fast aircraft leaves its chain usable once it is judged");
  Stream(41, At(2500, -50, 4), 6, 4), g_blocks.push_back(41);  // on the way: item 3 is drawn there
  eiguard::Judge(*g_list.load());
  const uint64_t on = off(0);
  Check(on == kHalf - 1 && Called(3) && !g_dead.load(), "empty items lever: ... and one on the way itself costs only the items it can fill");
  if (!made || clear != kHalf || far0 != kHalf || on != kHalf - 1) printf("   made %d, %llu %llu %llu %llu (%s)\n", made ? 1 : 0, eiskip::U(clear), eiskip::U(fresh), eiskip::U(far0), eiskip::U(on), g_whyNot);
  // 60 s of it: a block a frame, most of them far away, each listed in the frame it comes
  uint64_t frames = 0, used = 0;
  for (int f = 0; f < 600; ++f) {
    const uint32_t b = 8 + f % 24;
    Stream(b, At(f % 7 ? 9000.0f + f : 1500.0f + f, f % 7 ? 5000.0f : 900.0f, 128), static_cast<uint32_t>(f % 20) * 4 + 2, 128);
    if (f < 24) g_blocks.push_back(b);
    if (f % 100 == 50) fly(200 + f), adopt();
    eiguard::Judge(*g_list.load());
    ++frames, used += LvFrame() >= kHalf - 1;
  }
  Check(used == frames && !g_dead.load(), "empty items lever: a block streamed in with every frame of a minute's flight, and items are left out in each of them");
  if (used != frames) printf("   %llu of %llu frames (%s) %s\n", eiskip::U(used), eiskip::U(frames), g_whyNot, g_dead.load() && !g_lines.empty() ? g_lines.back().c_str() : "");
  {  // the render thread's price of a streamed block (entry and 128 instances), the list maker holding the old content or not
    const std::vector<uint32_t> w = Insts(2);
    const eoracle::Block e = At(9000, 5000, 128);
    std::unordered_map<uint32_t, eiguard::New> held;
    double us[2] = {};
    for (int h = 0; h < 2; ++h) {
      LARGE_INTEGER a, b, f;
      QueryPerformanceFrequency(&f), QueryPerformanceCounter(&a);
      for (int i = 0; i < 2400; ++i) Up(bBlk, (8 + i % 24) * 20, &e, 20), Up(bInst, (8 + i % 24) * 4096, w.data(), 4096);
      QueryPerformanceCounter(&b);
      us[h] = static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / f.QuadPart / 2400;
      eiguard::Marked(0, held);
    }
    printf("  empty items guard: %.2f us a streamed block on the render thread, %.2f with a list in the making\n", us[0], us[1]);
    eiguard::Judge(*g_list.load());
  }
  Check(far520 == kHalf - 1 && far480 == kHalf, "empty items lever: ... its item is left out no farther from the way than it is still proven for");
  if (far520 != kHalf - 1 || far480 != kHalf) printf("   %llu at 520 m, %llu at 480 m\n", eiskip::U(far520), eiskip::U(far480));
  // the next list knows them without a judgment; one written to again after it was made is not
  g_blocks = {3, 7, 32, 40, 41, 8};
  Stream(8, At(9000, 5000, 4), 2, 4);
  const bool second = fly(1000);
  adopt();
  const uint64_t known = LvFrame();
  const bool third = fly(1010);
  Stream(8, At(2500, -50, 4), 10, 4);
  adopt();
  const uint64_t since = LvFrame();
  eiguard::Judge(*g_list.load());
  const uint64_t judged = LvFrame();
  Check(second && known == kHalf - 1 && third && !since && judged == kHalf - 2 && !g_dead.load(),
        "empty items lever: a list along the way knows the blocks DCS wrote before it was made; one written to after that is asked again");
  if (known != kHalf - 1 || since || judged != kHalf - 2) printf("   %llu %llu %llu (%s)\n", eiskip::U(known), eiskip::U(since), eiskip::U(judged), g_whyNot);
  // only the entry of a recorded block: the next list puts it to the instances the recording had
  const eoracle::Block same = At(0, 0, 1);
  Up(bBlk, 3 * 20, &same, 20), eiguard::Judge(*g_list.load());
  const uint64_t half = LvFrame();
  fly(1020), adopt();
  const uint64_t whole = LvFrame();
  Check(!half && whole == kHalf - 2, "empty items lever: of a block of which DCS wrote one half anew the list takes the other from the recordings");
  // one whose instances were not all seen: DCS's, until every chain was recorded once more beside the list
  eolive::g_chainsLast = 1;
  Stream(50, At(9000, 5000, 4), 2, 3), g_blocks.push_back(50);
  fly(1030), adopt();
  c_runFrames = c_chainsZoom = c_chainsBlock = c_chainsOther = 0, eilever::g_moreNext = -1e9, eilever::g_refusedSince = -1;
  uint64_t none = 0;
  for (int i = 0; i < 4; ++i) none += LvFrame() + off(0);
  c_runFrames = c_chainsBlock.load() / 2;  // two chains a frame
  eilever::MoreAsked(1040);
  const bool waits = !eilever::g_more;
  LvFrame(), LvFrame(), c_runFrames = 1;
  eilever::MoreAsked(1041.5);
  const bool asked = eilever::g_more && g_list.load() && !g_dropReq.load() && eolive::g_countWatch == kGen && eolive::g_moreReq.load() && !eolive::LeverBegun() && g_leverWantsRec.load();
  Stream(10, At(9000, 5000, 4), 2, 4);
  eolive::g_moreReq = false, eolive::g_moreMark = eiguard::MarksNow();  // as the next frame does
  {
    auto more = Flying([](int) { return 100.0f; });
    auto* bl = reinterpret_cast<eoracle::Block*>(more->s.tab["8"].data());
    for (uint32_t b : {40u, 41u, 8u, 50u}) bl[b] = b == 50 ? At(9000, 5000, 4) : b == 40 ? At(2000, 650, 4) : At(2500, -50, 4), more->ch[0]->near3.push_back({b, b});
    for (uint32_t b : {40u, 41u, 8u, 50u}) more->s.pool[b] = Insts(b == 41 ? 6 : b == 8 ? 10 : 2);
    more->ch[0]->draws.resize(10);  // drawn with items left out
    eolive::g_leverRec = std::move(*more), eolive::g_countDone[0] = 1;
  }
  eilever::MoreTick(1042);
  const bool took = !eilever::g_more && eilever::g_mem && eilever::g_mem->news.count(50) && !eilever::g_mem->news[50].instW && eilever::g_mem->news.count(8) && eilever::g_mem->places.size() == 2 * kN && !eolive::g_countOn.load() && !g_leverWantsRec.load();
  fly(1043), adopt();
  const uint64_t healed = LvFrame();
  Check(!none && waits && asked && took && healed == kHalf - 2 && !g_dead.load(),
        "empty items lever: chains refused for a block nobody knows whole are recorded once more beside the list, and the next list knows it and every place");
  if (none || !waits || !asked || !took || healed != kHalf - 2) printf("   %llu %d %d %d %llu (%s)\n", eiskip::U(none), waits, asked, took, eiskip::U(healed), g_whyNot);
  // the judge's own thread
  eilever::JudgeStart();
  Stream(11, At(9000, 5000, 4), 2, 4), g_blocks.push_back(11);
  int ms = 0;
  uint64_t by = 0;
  for (; ms < 30000 && !(by = LvFrame()); ++ms) Sleep(1);
  eilever::JudgeStop();
  Check(by == kHalf - 2 && !eilever::g_judgeThread, "empty items lever: a thread of its own judges a new block at once");
  Check(!g_dead.load() && !Say1("KILLED"), "empty items lever: the judge's thread told to stop (the lever off, F10, a restart) is no fault: the lever goes on");
  printf("  empty items lever: the judge took %d ms at most\n", ms + 1);
  // a fault in it: outside the guard's lock (a block's contents), inside it (what the list in use has judged), and the worker's own under both locks
  for (int way = 0; way < 3; ++way) {
    const uint32_t b = 12 + static_cast<uint32_t>(way);
    g_dead = false, g_phase = kLvRun, eiguard::g_live = eiguard::g_hooked = true, eiguard::g_brokeOff = false, g_lines.clear();
    g_blocks.pop_back();
    const uint64_t before = LvFrame() + LvFrame();
    Stream(b, At(9000, 5000, 4), 2, 4), g_blocks.push_back(b);
    eiguard::New& x = eiguard::g_new[b];
    const auto words = x.w;
    auto& fits = eiguard::Mine(g_list.load()->id)->fits;
    uint8_t was[sizeof(std::vector<uint32_t>)];
    memcpy(was, static_cast<const void*>(&fits), sizeof(was));
    if (way == 0) x.w = std::shared_ptr<std::vector<uint32_t>>(std::shared_ptr<void>(), reinterpret_cast<std::vector<uint32_t>*>(0x10));
    if (way == 1) {
      const uintptr_t bad[2] = {0x10, 0x100000};
      memcpy(static_cast<void*>(&fits), bad, sizeof(bad));
    }
    DWORD code = 0;
    if (way < 2) {
      eilever::JudgeStart();
      WaitForSingleObject(eilever::g_judgeThread, 5000), GetExitCodeThread(eilever::g_judgeThread, &code);
      eilever::JudgeStop();
    } else {
      eilever::g_started = true;
      const HANDLE t = CreateThread(nullptr, 0, [](void*) -> DWORD {
        return qvexit::Run([](void*) -> DWORD {
          __try {
            [] {
              const eilever::JudgeLock a;
              const eiguard::OwnLock c;
              RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
            }();
          } __finally {
            eilever::WorkerDied();  // as worker.inc OnPayloadThreadFault, on the thread that died
          }
          return 0;
        }, nullptr);
      }, nullptr, 0, nullptr);
      WaitForSingleObject(t, 5000), GetExitCodeThread(t, &code), CloseHandle(t);
      eilever::g_started = false;
    }
    memcpy(static_cast<void*>(&fits), was, sizeof(was)), x.w = words;
    const bool guard = TryAcquireSRWLockExclusive(&eiguard::g_lock), mu = guard && eilever::g_judgeMu.try_lock();  // free, or the next frame would hang
    if (mu) eilever::g_judgeMu.unlock();
    if (guard) ReleaseSRWLockExclusive(&eiguard::g_lock);
    const bool fit = b >> 5 < fits.size() && fits[b >> 5] >> (b & 31) & 1;
    const uint64_t after = guard && mu ? LvFrame() + LvFrame() : 1;
    const bool good = before == 2 * (kHalf - 2) && code == qvexit::kFaultExit && g_dead.load() && guard && mu && !fit && !after && (way == 2 || Say1("KILLED: the thread that judges DCS's new blocks died"));
    Check(good, way == 0   ? "empty items lever: a fault in the judge's thread ends the lever, not DCS: its locks are free, and the block it had in hand does not fit"
                : way == 1 ? "empty items lever: ... under the guard's lock as well"
                           : "empty items lever: when the engine's worker dies the lever is off, and its locks are free");
    if (!good) printf("   before %llu code %lx dead %d locks %d %d fit %d after %llu\n", eiskip::U(before), code, g_dead.load() ? 1 : 0, guard, mu, fit, eiskip::U(after));
    if (!guard || !mu) break;
  }
  eolive::g_countWatch = count, eolive::g_chainsLast = last;
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, eilever::g_nextRecAt = 0, eilever::g_backoff = eilever::kBackoff, eilever::g_notYet.clear();
  LvEnd();
}
// 120 km at 250 m/s: DCS moves its origin 60 times and writes 34,000 blocks, more than the guard has room for (round 20261222-1504: from the 24,577th on no new
// list was good for anything); the recordings are made again on the way, three times without the zoom that is flown with.
void LongWay() {
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::Keys k;
  k.on = k.flight = true;
  const uint32_t count = eolive::g_countWatch;
  const int last = eolive::g_chainsLast;
  eolive::g_countWatch = 0, eolive::g_chainsLast = 1;
  eilever::g_mem = Flying([](int) { return 100.0f; });
  const auto where = [](double x) {
    eilist::CamKey c = Key();
    const float o = static_cast<float>(std::floor(x / 1984) * 1984);
    c.origin[0] += o, c.lodZero[0] += static_cast<float>(x - o);
    return c;
  };
  const auto fly = [&](double t, double x) {
    SetCam(where(x)), Chain();
    eilever::Pos a{t - 1, {}}, b{t, {}};
    for (int i = 0; i < 3; ++i) a.p[i] = b.p[i] = static_cast<double>(where(x).origin[i]) + where(x).lodZero[i];
    a.p[0] -= 250;
    eilever::g_pos = {a, b};
    return eilever::Along(k, t);
  };
  const auto adopt = [] { LvFrame(), Checked(), g_phase = kLvRun, g_started = false; };
  const auto judge = [] { while (eiguard::Judge(*g_list.load())) {} };
  const auto far1 = [&](double x) { return At(static_cast<float>(x) + 1500, 5000, 1); };
  uint32_t next = 1000;
  const std::vector<uint32_t> inst = Insts(2);
  const auto behind = [&](double x) {  // blocks no chain lists yet, through the guard's own books
    const eiguard::Lock lock;
    for (int i = 0; i < 850; ++i, ++next) {
      const eoracle::Block e = far1(x);
      eiguard::KeepNew(true, next * 20ull, reinterpret_cast<const uint8_t*>(&e), 20, 20), eiguard::g_marks.push_back(next);
      eiguard::KeepNew(false, next * 4096ull, reinterpret_cast<const uint8_t*>(inst.data()), 32, 4096), eiguard::g_marks.push_back(next);
    }
  };
  const auto again = [&](double t, double x, bool zoomGone) {  // recorded once more beside the list, as MoreAsked would
    eilever::g_more = true, eilever::g_moreT0 = t, eolive::LeverMore(kGen);
    eolive::g_moreReq = false, eolive::g_moreMark = eiguard::MarksNow();
    auto more = Flying([](int) { return 100.0f; });
    if (zoomGone) more->ch[0]->cam.factor = 9;
    auto* bl = reinterpret_cast<eoracle::Block*>(more->s.tab["8"].data());
    for (const auto& e : eiguard::g_new)
      if (e.first < 64) bl[e.first] = e.second.blk;
    if (zoomGone) more->ch[0]->near3 = {{3, 1}, {7, 1}}, more->ch[0]->t9 = {3, 7};  // the third is past the bound of the nearest ones
    eolive::g_leverRec = std::move(*more), eolive::g_countDone[0] = 1;
    eilever::MoreTick(t + 1);
  };
  bool lists = fly(1000, 0);
  adopt();
  uint64_t frames = 0, used = 0, firstBad = 0;
  constexpr int kLegs = 40;
  double x = 0;
  for (int leg = 0; leg < kLegs && !g_dead.load(); ++leg) {
    const double t = 1010 + leg * 12;
    behind(x);
    const uint32_t b = 8 + leg + (leg >= 24);  // one never written to before, listed at once
    Stream(b, far1(x), 2, 1), g_blocks.push_back(b);
    judge();
    for (int i = 0; i < 4; ++i, x += 750) {
      SetCam(where(x));
      const bool ok = LvFrame() == kHalf;
      ++frames, used += ok;
      if (!ok && !firstBad) firstBad = static_cast<uint64_t>(leg) + 1, printf("   leg %d at %.0f km: %s\n", leg, x / 1000, g_whyNot);
    }
    if (leg == 12 || leg == 27) again(t, x, true);
    if (leg == 20) again(t, x, false);
    if (leg == 33) again(t, x, true), eolive::g_leverRec = {}, eilever::g_mem->ch[0]->t9.push_back(9), eilever::g_mem->ch[0]->near3.pop_back();  // and one nothing can be proven from
    lists = fly(t + 5, x) && lists;
    adopt();
  }
  Check(lists && used == frames && frames == kLegs * 4 && x == 120000 && next - 1000 > eiguard::kNewMax && !g_dead.load(),
        "empty items lever: 120 km of flight, 60 origins, 34,000 blocks written to and recordings without the zoom in between: items are left out in every frame");
  if (used != frames || !lists) printf("   %llu of %llu frames, first in leg %llu\n", eiskip::U(used), eiskip::U(frames), eiskip::U(firstBad));
  // what went from the guard is still told apart from what DCS writes now
  SetCam(where(x));
  const uint32_t b = 8 + kLegs;
  const eoracle::Block close = At(static_cast<float>(x) + 1500, -50, 1);
  Up(bBlk, b * 20, &close, 20), judge();
  const uint64_t half = LvFrame();
  const bool made = fly(2000, x);
  adopt();
  const uint64_t both = LvFrame();
  std::vector<uint32_t> w = Insts(6);
  Up(bInst, b * 4096 + 32, w.data(), 32);  // not from its beginning: what it holds is not known
  judge();
  const bool made2 = fly(2010, x);
  adopt();
  const uint64_t part = LvFrame();
  Up(bInst, b * 4096, w.data(), 32), judge();
  const uint64_t whole = LvFrame();
  Check(!half && made && both == kHalf - 1 && Called(3) && made2 && !part && whole == kHalf - 1 && !g_dead.load(),
        "empty items lever: ... of a block whose contents went from the guard, a new entry is put to them by the next list, and never to instances written since");
  if (half || both != kHalf - 1 || part || whole != kHalf - 1) printf("   %llu %llu %llu %llu (%s)\n", eiskip::U(half), eiskip::U(both), eiskip::U(part), eiskip::U(whole), g_whyNot);
  // a new list whose own chains are refused is reason enough, whatever the one in use is refused for
  c_runFrames = 90, c_chainsZoom = c_chainsBlock = c_chainsOther = 0, eilever::g_moreNext = -1e9, eilever::g_refusedSince = -1;
  eilever::g_more = false;
  eilever::MoreAsked(3000);
  const bool calm = !eilever::g_more;
  c_runFrames = 90, c_sideFrames = 40, c_sideBlock = 40, g_sideDone = 2;
  eilever::MoreAsked(3001);
  Check(calm && eilever::g_more && g_list.load() && !g_dropReq.load(), "empty items lever: a new list that no call could be compared with, for what the recordings do not have, has every chain recorded again at once");
  eilever::EndRecording();
  // the way ahead grows with the time a check takes
  g_checkTook = 9;
  fly(3010, x);
  const eilist::List* const l = g_next.load();
  const bool far24 = l && std::abs(l->cams[0].path[0] - 250 * 24.5f) < 1;
  g_checkTook = 0;
  Check(far24, "empty items lever: a check that takes 9 s has a way ahead of 24 s to be through in");
  SetCam(Key());
  eolive::g_countWatch = count, eolive::g_chainsLast = last;
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, eilever::g_nextRecAt = 0, eilever::g_backoff = eilever::kBackoff, eilever::g_notYet.clear(), eilever::g_moreNext = -1e9, eilever::g_refusedSince = -1;
  LvEnd();
}
// A lasting turn, replayed as the lever sees it: the place once a second. Where does it rest, and how often does it change its mind?
struct Turned {
  int changes = 0;
  double first = -1, last = -1, rested = 0;  // seconds: the first rest, the last way back, the time at rest
};
struct TurnLeg {
  double sec, deg, speed;  // deg/s about the vertical; m/s
  double jump = 0;         // metres the camera is put aside from here on
};
Turned TurnsOn(const std::vector<TurnLeg>& legs) {
  Turned r;
  eiway::Turning turning;
  std::vector<eiway::Pos> pos;
  double t = 0, x = 3000, z = -700, head = 0.4, aside = 0;
  for (const TurnLeg& l : legs) {
    aside += l.jump;
    for (int i = 0; i < static_cast<int>(l.sec * 50 + 0.5); ++i) {
      const double w = l.deg / 57.29577951308232;
      head += w * 0.01, x += l.speed * 0.02 * std::cos(head), z += l.speed * 0.02 * std::sin(head), head += w * 0.01, t += 0.02;
      if (std::fmod(t + 1e-6, 1.0) > 0.0199) continue;
      pos.push_back({t, {x + aside, 300, z}});
      while (t - pos.front().t > 4.5) pos.erase(pos.begin());
      const bool was = turning.rests, now = turning.Step(t, eiway::Across(pos));
      r.changes += was != now, r.rested += now;
      if (now && !was && r.first < 0) r.first = t;
      if (was && !now) r.last = t;
    }
  }
  return r;
}
void Turns() {
  // what must stay as it is: the lever never rests
  const std::vector<TurnLeg> stays[] = {{{300, 0, 0}},                                                                // parked
                                        {{60, 0, 12}, {5, 18, 8}, {60, 0, 12}, {9, -20, 9}, {60, 0, 14}, {3, 30, 18}, {60, 0, 0}},  // taxi
                                        {{20, 0, 70}, {60, 0, 160}, {300, 0, 250}},                                   // take-off, straight
                                        {{60, 0, 250}, {200, 2, 250}, {60, 0, 250}},                                  // a gentle turn, 19 degrees of bank a list outlasts
                                        {{60, 0, 250}, {7, 6, 250}, {60, 0, 250}, {5, -9, 250}, {60, 0, 250}},        // short turns
                                        {{60, 0, 30}, {120, 16, 30}, {60, 0, 30}},                                    // a helicopter's circle inside the list's reach
                                        {{60, 0, 250}, {30, 0, 250, 40000}, {60, 0, 250, -39000}}};                   // F2, F1
  bool none = true;
  for (const auto& l : stays) none = none && !TurnsOn(l).changes;
  Check(none, "empty items lever: parked, on the taxiway, straight on, in a gentle or a short turn it never rests for a turn, nor for a jump of the camera");
  const Turned low = TurnsOn({{30, 0, 250}, {600, 6, 250}});  // rounds 20261223-1815, 20261224-0521 and -1237
  Check(low.changes == 1 && low.first >= 38 && low.first <= 44 && low.rested > 585, "empty items lever: in the flown circle (6 deg/s, 250 m/s) it rests within 14 s, and stays at rest");
  const Turned back = TurnsOn({{30, 0, 250}, {60, 6, 250}, {60, 0, 250}}), other = TurnsOn({{30, 0, 250}, {40, 6, 250}, {40, -6, 250}, {40, 0, 250}});
  Check(back.changes == 2 && back.last >= 93 && back.last <= 99 && other.changes == 2 && other.last >= 113 && other.last <= 119, "empty items lever: ... back within 9 s when the way is straight again, and not for a turn the other way");
  std::vector<TurnLeg> weave = {{30, 0, 250}}, legs = {{30, 0, 250}};
  for (int i = 0; i < 20; ++i) weave.push_back({8, i % 2 ? -7.0 : 7.0, 250}), legs.push_back({16, i % 2 ? -7.0 : 7.0, 250}), legs.push_back({9, 0, 250});
  const Turned a = TurnsOn(weave), c = TurnsOn(legs);
  printf("  empty items lever: at rest in the flown circle after %.0f s, back %.0f s after a turn; weaving for 160 s %d changes, 20 turns of 16 s with 9 s between them %d\n", low.first - 30, back.last - 90, a.changes, c.changes);
  Check(a.changes <= 2 && c.changes <= 6, "empty items lever: ... weaving, and one turn after another, do not make it go to and fro");
  const Turned view = TurnsOn({{30, 0, 250}, {40, 6, 250}, {20, 6, 250, 50000}, {40, 6, 250, -50000}});
  Check(view.changes == 1, "empty items lever: ... nor does another view during the turn");

  // Fast flight: rests at the line for 3 s, back well below it for 5 s, never to and fro at the line, and an unknown speed changes nothing.
  const auto cruise = [](std::initializer_list<std::pair<int, double>> legs) {
    eiway::Cruise q;
    std::string at;
    int t = 0;
    for (const auto& [n, x] : legs)
      for (int i = 0; i < n; ++i, ++t)
        if (const bool was = q.rests; q.Step(t, x < 0 ? -1 : x * eiway::kFastMps) != was) at += (at.empty() ? "" : " ") + std::to_string(t);
    return at;
  };
  Check(cruise({{60, 0}, {60, 0.99}}).empty() && cruise({{10, 0.5}, {30, 1.1}, {30, 0.7}}) == "13 45" && cruise({{10, 0.5}, {30, 1.1}, {60, 0.9}}) == "13" && cruise({{10, 0.5}, {30, 1.1}, {30, -1}}) == "13" &&
            cruise({{10, 0.5}, {2, 1.1}, {10, 0.5}, {2, 1.1}, {10, 0.5}}).empty(),
        "empty items lever: in fast flight it rests after 3 s, is back after 5 s below 0.8 of that speed, and does not go to and fro");
  std::vector<eiway::Pos> line;
  for (int i = 0; i < 5; ++i) line.push_back({100.0 + i, {80.0 * i, 300, 0}});
  const double known = eiway::SpeedNow(line);
  line.back().p[0] += 40000;
  Check(std::fabs(known - 80) < 1 && eiway::SpeedNow(line) < 0 && eiway::SpeedNow({}) < 0, "empty items lever: ... the speed is the camera's over the ground, and a jump to another view is none");

  // The rest itself: every hook out, as with the key at 0, and a start of its own after it.
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::Keys k;
  k.on = k.flight = true;
  const uint32_t count = eolive::g_countWatch;
  eolive::g_countWatch = 0;
  const int hooked = thold::g_nHooked;
  eilever::g_mem = Flying([](int) { return 100.0f; });
  g_next = NewList(60), LvFrame(), Checked(), g_phase = kLvRun, g_started = false;
  const bool works = LvFrame() == kHalf;
  const auto fly = [&](std::vector<eilever::Pos>& pos, double from, int n, double deg) {  // n places, one a second, 250 m/s
    pos.clear();
    double x = 0, z = 0, head = 0;
    for (int i = 0; i < n; ++i) head += deg / 57.3, x += 250 * std::cos(head), z += 250 * std::sin(head), pos.push_back({from + i, {x, 300, z}});
  };
  const auto put = [](const eilever::Pos& p) { leftcam::Put(p.p); };
  const auto out = [] {
    return g_phase.load() == kOff && !g_in && !g_lever.load() && !g_list.load() && !g_next.load() && !g_cand.load() && !g_watch.load() && !eiguard::g_in.load() && !eiguard::g_live.load() && !eilever::g_mem && !eilever::g_judgeThread && !eilever::g_rec &&
           !eilever::g_more && !eolive::g_countOn.load() && !g_leverWantsRec.load() && !thold::g_nHooked && !eilever::g_started;
  };
  thold::g_nHooked = 0;
  leftcam::g_want = true;
  fly(eilever::g_pos, 5000, 5, 6), put(eilever::g_pos.back());
  eilever::g_started = g_in = true, g_roundsGood = 4, g_checkTook = 7.5, eilever::g_restWait = 60;
  eilever::g_turning.rests = true;
  eilever::TurnRest(5005, 26);
  const bool rests = eilever::AtRest() && out() && !g_dead.load();
  const uint64_t dcs = LvFrame() + LvFrame();
  Check(works && rests && !dcs, "empty items lever: at rest in a turn every hook is out and nothing is kept, as with the key at 0; each call is DCS's own");
  // the culling hook's camera: on in the turn, then straight
  std::vector<eilever::Pos> way;
  fly(way, 5006, 60, 6);
  bool on = true;
  for (const auto& p : way) put(p), eilever::TurnTick(k, p.t), on = on && eilever::AtRest();
  // straight on as fast as before: too fast for a gain, it stays at rest; slower: back
  bool fast = true;
  eilever::Pos end = way.back();
  for (int i = 1; i <= 20; ++i) {
    const double h = 60 * 6 / 57.3;
    eilever::Pos p = way.back();
    p.t += i, p.p[0] += 250 * i * std::cos(h), p.p[2] += 250 * i * std::sin(h);
    put(p), eilever::TurnTick(k, p.t), fast = fast && eilever::AtRest(), end = p;
  }
  const double slow = 0.5 * eiway::kFastMps;
  int straight = 0;
  for (; straight < 30 && eilever::AtRest(); ++straight) {
    eilever::Pos p = end;
    const double h = 60 * 6 / 57.3;
    p.t += straight + 1, p.p[0] += slow * (straight + 1) * std::cos(h), p.p[2] += slow * (straight + 1) * std::sin(h);
    put(p), eilever::TurnTick(k, p.t);
  }
  Check(on && fast && straight >= 4 && straight <= 14 && eilever::g_turnFrom && eilever::g_turnRounds == 4 && eilever::g_turnTook == 7.5 && eilever::g_turnWait == 60 && eilever::g_retryAt == 0,
        "empty items lever: ... it follows the camera of the culling hook, and goes on where it was when the way is straight and slow; straight and fast it stays at rest");
  {  // the first check of the start after it: the calls' own control again, then the one round that is missing
    const auto hooks = g_checkHooks;
    g_checkHooks = [] { return std::string(); };
    g_lever = g_leverRt = true, eilever::g_checkedOnce = false, g_roundsGood = eilever::g_turnRounds, g_phase = kWaitCheck;
    const bool goes = eilever::Phases(k) && g_phase.load() == kCheck && g_checkRounds == 1;
    g_checkHooks = hooks, g_checkRounds = kRounds, eilever::g_hooks = false, g_lever = g_leverRt = false, g_phase = kOff;
    Check(goes, "empty items lever: ... its first check then has one round, after the control, not four");
  }
  // switched off at rest, and the flight mode off at rest
  eilever::g_turnOut = true;
  k.on = false, eilever::Tick(k, 1e9);
  const bool off = !eilever::AtRest() && !leftcam::g_want.load() && !eilever::g_turnFrom;
  k.on = true, k.flight = false, eilever::g_turnOut = true, eilever::TurnTick(k, 5100);
  const bool noFlight = !eilever::AtRest();
  Check(off && noFlight, "empty items lever: ... switched off at rest it is off, and without the flight mode it is back");
  // no camera any more (the mission left): the lever's own start finds out
  k.flight = true, leftcam::g_ms = GetTickCount64() - 10000;
  eilever::g_turnOut = true, eilever::g_turnT0 = 5200;
  eilever::TurnTick(k, 5202);
  const bool holds = eilever::AtRest();
  eilever::TurnTick(k, 5204);
  Check(holds && !eilever::AtRest(), "empty items lever: ... and back when the culling hook sees no camera for 3 s");
  eilever::g_turnFrom = false, eilever::g_turning = {}, eilever::g_retryAt = 0, eilever::g_restWait = eilever::kQuietSec, thold::g_nHooked = hooked;
  LvEnd();
  // no Quad Views: the quiet with the guard's own camera, until it is straight
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::g_mem = Flying([](int) { return 100.0f; });
  g_next = NewList(61), LvFrame(), Checked(), g_phase = kLvRun, g_started = false;
  leftcam::g_ms = 0;
  fly(eilever::g_pos, 6000, 5, 6);
  eilever::g_restWait = eilever::kQuietSec, eilever::g_resting = false;
  eilever::TurnRest(6005, 26);
  eiguard::Begin(eiguard::g_req.load());
  const uint64_t left = LvFrame() + LvFrame();
  const bool quiet = !left && !eilever::AtRest() && eilever::g_resting && eilever::g_restTurn && !eilever::g_mem && !g_list.load();
  eilever::Wake(6100, "straight again");
  Check(quiet && !eilever::g_resting && !eilever::g_restTurn && eilever::g_restWait == eilever::kQuietSec, "empty items lever: without Quad Views it is quiet in a turn, and the pause is no longer the next time");
  eiguard::g_lightReq = false, eiguard::Begin(kGen);
  eolive::g_countWatch = count;
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_pay = eilever::Account{};
  LvEnd();
}
// What is left out does not pay: no list, no recordings, no check, the guard follows the camera only; and back.
void Account() {
  LvBuild();
  UpObjs({0});
  LearnTypes();
  eilever::Keys k;
  k.on = k.flight = true;
  const uint32_t count = eolive::g_countWatch;
  eolive::g_countWatch = 0;
  eilever::g_mem = Flying([](int) { return 100.0f; });
  g_next = NewList(50), LvFrame(), Checked(), g_phase = kLvRun;
  eilever::g_pay = eilever::Account{}, eilever::g_restWait = eilever::kQuietSec;
  const auto window = [&](double t, uint64_t left, uint64_t lists, double sec) {  // 900 frames, the watch 0.12 ms a frame, 30 ms a list
    eilever::g_pay = eilever::Account{}, eilever::Pays(k, t);
    c_payFrames = 900, c_payLeft = 900 * left, c_payWatch = static_cast<uint64_t>(900 * 120 * g_tscUs), c_payCheck = static_cast<uint64_t>(lists * 30000 * g_tscUs), c_payLists = lists;
    return eilever::Pays(k, t + sec);
  };
  const bool pays = window(100, 1400, 3, 25), early = window(200, 100, 3, 10), few = window(300, 100, 1, 25), stands = window(400, 162, 0, 61), poor = window(500, 162, 3, 25), none = window(600, 0, 0, 61);
  k.split = true;
  const bool half = window(700, 400, 3, 25);
  k.split = false;
  Check(pays && early && few && !stands && !poor && !none && half, "empty items lever: the account: 1,400 items a frame pay, 162 do not, and nothing is said before 3 lists or a minute");
  const auto stand = [&](double t, double up, double x, double speed) {
    eilever::Pos a{t - 1, {}}, b{t, {}};
    a.p[0] = x, b.p[0] = x + speed, a.p[1] = b.p[1] = up;
    eilever::g_pos = {a, b};
  };
  stand(1000, 100, 0, 200);
  eilever::Rest(1000);
  eiguard::Begin(eiguard::g_req.load());  // as the next frame does (empty_live.h FrameStep)
  const uint64_t dcs = LvFrame() + LvFrame();
  eoracle::Cam c;
  Stream(9, At(9000, 5000, 4), 2, 4);
  const bool quiet = !dcs && !g_list.load() && g_phase.load() == kLvWait && !eilever::g_mem && eilever::g_resting && !eolive::g_countOn.load() && !g_leverWantsRec.load() && eiguard::g_new.empty() && eiguard::g_marks.empty() && eiguard::CamNow(c) &&
                     !memcmp(c.lodZero, Key().lodZero, 12) && eiguard::Broken().empty();
  Check(quiet && !g_dead.load(), "empty items lever: quiet: no list, no recordings, nothing kept of DCS's blocks, and the camera is still known");
  using eilever::Woken;
  stand(1020, 5000, 0, 200);
  const bool tooSoon = Woken(1020).empty();
  stand(1031, 300, 9000, 230);
  const bool same = Woken(1031).empty() && Woken(1119).empty();
  const bool late = !Woken(1121).empty();
  stand(1031, 700, 0, 200);
  const bool height = !Woken(1031).empty();
  stand(1031, 100, 21000, 200);
  const bool place = !Woken(1031).empty();
  stand(1031, 100, 0, 100);
  const bool speed = !Woken(1031).empty();
  Check(tooSoon && same && late && height && place && speed, "empty items lever: ... it comes back after 30 s when height, place or speed are others, else after 2 minutes");
  stand(1031, 100, 0, 200);
  for (int i = 0; i < 5; ++i) {  // the same height, place and speed, but in a turn of 6 deg/s
    const double w = 0.10472, t = i - 4;
    if (!i) eilever::g_pos.clear();
    eilever::Pos p{1031 + t, {200 + 200 / w * std::sin(w * t), 100, 200 / w * (1 - std::cos(w * t))}};
    eilever::g_pos.push_back(p);
  }
  const std::string turn = Woken(1031);
  Check(turn.find("another turn") == 0 && Woken(1020).empty(), "empty items lever: ... and when it turns where it flew straight on, or the other way round");
  // lists that hold for no call: quiet after three, also before a first check was through; not while the one in use pays
  {
    const eilist::List* const l = NewList(51);
    const auto asks = [&](int none, const eilist::List* inUse, uint64_t left) {
      g_heldNone = none;
      eilever::g_pay = eilever::Account{}, eilever::Pays(k, 2000);
      c_payFrames = 300, c_payLeft = 300 * left, c_payWatch = static_cast<uint64_t>(300 * 230 * g_tscUs), c_payCheck = static_cast<uint64_t>(80000 * g_tscUs), c_payLists = 1;
      return eilever::HoldsNowhere(k, inUse, 2010);
    };
    const bool two = asks(2, nullptr, 0), three = asks(3, nullptr, 0), idle = asks(3, l, 0), paying = asks(3, l, 2400);
    g_heldNone = 3, eilever::g_mem.reset();
    eilever::Rest(2010);
    const bool anew = !g_heldNone.load() && eilever::g_resting;
    Check(!two && three && idle && !paying && anew, "empty items lever: quiet as well when three lists one after another held for no call, unless the one in use pays");
    delete l;
  }
  double wait[5];
  for (double& w : wait) w = eilever::g_restWait, eilever::g_resting = true, eilever::Wake(1200, "test");
  const bool longer = wait[0] == 30 && wait[1] == 60 && wait[2] == 120 && wait[3] == 240 && wait[4] == 240 && !eilever::g_resting;
  window(1300, 1400, 3, 25);
  Check(longer && eilever::g_restWait == 30, "empty items lever: ... each time later, up to 4 minutes, until it pays again");
  // the first strips of a check
  g_running = false, g_checkT0 = __rdtsc();
  const bool gentle = StripNow() == eiimg::kStripBytes;
  g_checkT0 = __rdtsc() - static_cast<uint64_t>((kGentleSec + 1) * g_tscUs * 1e6);
  const bool hurry = StripNow() == 2 * eiimg::kStripBytes;
  g_leverRt = false, g_checkT0 = __rdtsc();
  const bool measured = StripNow() == 2 * eiimg::kStripBytes;
  g_leverRt = true;
  Check(gentle && hurry && measured, "empty items lever: a first check reads back as little a frame as the later ones for 10 s, then twice that");
  eiguard::g_lightReq = false, eiguard::Begin(kGen);
  eolive::g_countWatch = count;
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_pay = eilever::Account{}, eilever::g_restWait = eilever::kQuietSec;
  LvEnd();
}
// A place given back for a new block (eilist::Lower) keeps the reach it has in a list made anew with that block: neither more nor less.
void LowerIsAnew() {
  uint32_t seed = 7;
  const auto rnd = [&](uint32_t n) { return (seed = seed * 1664525u + 1013904223u) >> 8, (seed >> 8) % n; };
  int same = 0, lowered = 0;
  const int kTry = 200;
  for (int i = 0; i < kTry; ++i) {
    auto rec = Flying([&](int t) { return 20.0f + static_cast<float>(t * 5); });
    eitems::Path p;
    memcpy(p.origin, Key().origin, 12), memcpy(p.lodZero, Key().lodZero, 12);
    p.seg[0] = rnd(4000), p.seg[2] = rnd(1000), p.tiers = eilever::kTiers;
    std::unordered_map<uint32_t, eitems::NewBlock> news;
    p.news = &news;
    eitems::Made a, b;
    eilist::List la, lb;
    const bool before = eitems::MakeList(rec->s, rec->ch, a, 250, &p).empty() && !eitems::ListOf(a, la); la.tiers.assign(eilever::kTiers.begin(), eilever::kTiers.end());
    for (int n = 1 + rnd(3), j = 0; j < n; ++j) {
      eitems::NewBlock x;
      x.blk = At(static_cast<float>(rnd(6000)) - 1000, static_cast<float>(rnd(3000)) - 1500, 1 + rnd(128));
      auto w = Insts(0);
      for (int q = 0; q < 128; ++q) w[q * 8 + 3] = rnd(20) * 4 + 2;
      x.w = std::make_shared<const std::vector<uint32_t>>(w), x.entry = x.entryW = x.instW = true, x.ver = x.instVer = 100 + j;
      news[40 + j] = x;
      eilist::Lower(la, x.blk, w.data(), w.size());
    }
    const bool after = eitems::MakeList(rec->s, rec->ch, b, 250, &p).empty() && !eitems::ListOf(b, lb);
    lb.reach.resize(la.reach.size(), 0.0f);
    same += before && after && la.reach == lb.reach;
    for (size_t q = 0; q < la.reach.size(); ++q) lowered += la.reach[q] < 1000 && la.reach[q] > 0;
  }
  Check(same == kTry && lowered > kTry, "empty items list: a block that takes places down leaves each the reach a list made anew with it has");
  if (same != kTry) printf("   %d of %d the same, %d taken down part of the way\n", same, kTry, lowered);
}
// The cascades' word for the realtime lights is whatever stood in DCS's memory: 0 in one frame, a58fe768 in the next.
void DarkWord() {
  for (const uint32_t word : {0u, 0xa58fe768u}) {
    auto rec = Flying([](int) { return 100.0f; });
    reinterpret_cast<eoracle::Obj*>(rec->s.tab["3"].data())[2].lightIndex = 0;  // a light: the parser passes over it unless the word is 0
    auto* bl = reinterpret_cast<eoracle::Block*>(rec->s.tab["8"].data());
    bl[5] = At(100, -50, 4), rec->ch[0]->near3.push_back({5, 5}), rec->s.pool[5] = Insts(2);
    rec->ch[0]->cam.ortho = 2, rec->ch[0]->cam.rtLights = word;
    eitems::Made m;
    eilist::List l;
    const bool made = eitems::MakeList(rec->s, rec->ch, m, 250).empty() && !eitems::ListOf(m, l);
    int ok = 0;
    for (const uint32_t now : {0u, 7u, 0xa58fe768u}) {
      eilist::CamKey c = Key();
      c.ortho = 2, c.rtLights = now;
      const uint32_t list[1] = {3};
      ok += made && eilist::Usable(l, c, 1, list, 1, std::vector<uint32_t>(4, 0), {}) == eilist::kOk;
    }
    Check(ok == 3 && !l.Proven(Place(1, 0)) && l.Proven(Place(3, 0)),
          word ? "empty items list: a cascade recorded with garbage in its lights' word holds for every such word, and for none" : "empty items list: ... and one recorded with a 0 there");
    if (ok != 3) printf("   %d of 3\n", ok);
  }
}
// [Water] SkipHiddenWater=3 beside the lever, as in the default keys: in each frame a predicated block in which DCS writes the camera's constants, its replay,
// and the upload capture in the table. The lever leaves out what it leaves out without the block (flight 20261223-0322: nothing at all).
void BesideWater() {
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  if (!g_argsU) Check(SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_argsBuf, &ud, &g_argsU)), "empty items beside water: a view to fill the arguments through");
  for (int i = 0; i < kN; i += 2) g_ball[i] = Ball{i % 4 ? eiview::kPi : 0.0, 30};
  LvBuild();
  g_viewWanted = true;
  g_learn = true, LvFrame(), g_learn = false;
  g_next = ViewListOf(50);
  LvFrame();
  ViewChecked();
  g_phase = kLvRun;
  ID3D11DeviceContext* const ctxWas = w1::g_ctx;
  bool (*const standsWas)() = ptiming::g_classStands;
  const auto cbWas = eiguard::g_cbUpdate;
  w1::g_ctx = rig::g.ctx, ptiming::g_classStands = [] { return true; };
  static ID3D11Predicate* never;
  never = nullptr;
  const D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
  if (SUCCEEDED(rig::g.dev->CreatePredicate(&q, &never))) rig::g.ctx->Begin(never), rig::g.ctx->End(never);
  eiguard::g_cbUpdate = [](void* self, const void* data, int32_t size) {
    ID3D11Buffer* const b = eiguard::At(self, eiguard::kCbBuf);
    D3D11_BUFFER_DESC d{};
    b->GetDesc(&d);
    std::vector<uint8_t> v(d.ByteWidth);
    memcpy(v.data(), data, (std::min<size_t>)(v.size(), size));
    rig::g.ctx->UpdateSubresource(b, 0, nullptr, v.data(), 0, 0);
    return true;
  };
  static UploadCapture* cap;
  static int blocks;
  UploadCapture capture(rig::g.ctx);
  cap = &capture, blocks = 0;
  asubg::g_obsUpload = [](ID3D11DeviceContext*, ID3D11Resource* r, const D3D11_BOX* b, const void* p) { eiguard::Direct(r, b, p); };
  const auto water = [] {
    cap->Arm();
    if (!never || !w1::BeginUnpred(never)) return;
    UpCam(), rig::g.ctx->Flush(), UpCam();
    w1::EndUnpred();
    ++blocks;
  };
  const auto look = [&](bool with) {
    g_mid = [with, water] {
      if (with) water();
      Others(), Fill(g_argsU);
      if (with) water();
    };
    ViewCam(0), Args();
    return LvFrame();
  };
  const uint64_t again = eiguard::c_again.load();
  uint64_t least = ~0ull;
  const uint64_t without = look(false);
  for (int i = 0; i < 20; ++i) least = (std::min)(least, look(true));
  const bool ok = without == 30 && least == without && blocks == 40 && !g_dead.load() && eiguard::Broken().empty() && eiguard::c_again.load() >= again + 80 && !eiguard::c_againOther.load();
  Check(ok, "empty items beside water: with the water skip's blocks and their replays in each frame the lever leaves out as much as without them");
  if (!ok) printf("   without %llu, least with %llu, blocks %d, again %llu, guard: %s\n", eiskip::U(without), eiskip::U(least), blocks, eiskip::U(eiguard::c_again.load() - again), eiguard::Broken().c_str());
  // bytes that are not the known ones: the camera is not known until DCS writes it again, and then it is
  const uint64_t other = eiguard::c_againOther.load();
  g_mid = [] {
    eiguard::Block(ptiming::kBlockBegin), UpCam(), eiguard::Block(ptiming::kBlockAgain);
    std::vector<uint8_t> v(65536, 1);
    eiguard::Direct(g_b[bCb10], nullptr, v.data());
    eiguard::Block(ptiming::kBlockEnd), Others(), Fill(g_argsU);
  };
  ViewCam(0), Args();
  const uint64_t odd = LvFrame(), then = look(true);
  Check(odd == 0 && then == without && eiguard::c_againOther.load() == other + 1 && eiguard::Broken().empty(), "empty items beside water: a replay with other bytes than DCS's last: that chain is DCS's, the next one the lever's again");
  // an upload may have been lost: the same
  g_mid = [] { eiguard::Block(ptiming::kBlockBegin), UpCam(), eiguard::Block(ptiming::kBlockAgainLost), eiguard::Block(ptiming::kBlockEnd), Others(), Fill(g_argsU); };
  ViewCam(0), Args();
  const uint64_t lost = LvFrame(), after = look(true);
  Check(lost == 0 && after == without && eiguard::Broken().empty(), "empty items beside water: a block that may have lost an upload: that chain is DCS's, the next one the lever's again");
  if (odd || then != without || lost || after != without) printf("   other bytes %llu then %llu, lost %llu then %llu, guard: %s\n", eiskip::U(odd), eiskip::U(then), eiskip::U(lost), eiskip::U(after), eiguard::Broken().c_str());
  // a write from elsewhere ends it still, and is named: outside a replay, and in one when the block did not write that buffer
  capture.Arm();
  std::vector<uint8_t> zero(65536);
  rig::g.ctx->UpdateSubresource(g_b[bCb10], 0, nullptr, zero.data(), 0, 0);
  const std::string named = eiguard::Broken();
  Check(named.find("buffer classes: the camera constants b10 (") != named.npos && named.find("called from ") != named.npos && named.find(".exe+0x") != named.npos && !look(false),
        "empty items beside water: a write from elsewhere still ends the guard, with the buffer, its size and the caller in the line");
  printf("   %s\n", named.c_str());
  LvBuild();
  eiguard::Block(ptiming::kBlockBegin), UpCam(), eiguard::Block(ptiming::kBlockAgain), eiguard::Direct(g_b[bObj], nullptr, zero.data()), eiguard::Block(ptiming::kBlockEnd);
  const bool table = !eiguard::Broken().empty();
  LvBuild();
  eiguard::Block(ptiming::kBlockBegin), Up(bBlk, 3 * 20, zero.data(), 20), eiguard::Block(ptiming::kBlockAgainLost), eiguard::Block(ptiming::kBlockEnd);
  Check(table && !eiguard::Broken().empty(), "empty items beside water: ... also inside a replay when the block had not written it; and a terrain block that may have been lost ends it");
  eiguard::g_cbUpdate = cbWas, ptiming::g_classStands = standsWas, w1::g_ctx = ctxWas, g_mid = {}, g_viewWanted = false;
  if (never) never->Release(), never = nullptr;
  LvEnd();
}
// The view part at the speeds of taxi, hover and a slow approach: lists as the worker makes them (Along, PathDue, SlowDue: once a second, each in use after a
// check of 2.6 s), 10 frames a second, turns all the time, a head that never rests. The truth is the kernel's own test of each frame's camera (EvalRec): an
// item with something to draw has to be drawn, and the masks are used only within their 100 m.
void SlowView() {
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  if (!g_argsU) Check(SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_argsBuf, &ud, &g_argsU)), "empty items view: a view to fill the arguments through");
  const uint32_t count = eolive::g_countWatch;
  const bool once = eilever::g_checkedOnce, made = eilever::g_madeView, slow = eilever::g_viewSlow;
  std::mt19937 g(23);
  std::uniform_real_distribution<double> u(0, 1);
  std::vector<uint32_t> inst;
  std::vector<eoracle::Rec> recs;
  std::vector<eoracle::Obj> ob;
  std::vector<eoracle::Lod> ls;
  const eoracle::Block whole{{}, 0, kN / 2};
  struct Out {
    uint64_t frames = 0, view = 0, wrong = 0, held = 0, left = 0, lists = 0;  // frames after the first list; those with the view part in use; items wrongly left out, items with something to draw
    double far1 = 0;                                                            // the farthest the masks were used from their place
    double back = -1;                                                           // s after tStop until the view part is in use
    uint64_t gone = 0;                                                          // frames without it from then on
  };
  const auto fly = [&](const std::function<double(double)>& speed, double turn, double secs, double tStop, bool plant) {
    LvBuild();
    g_viewWanted = true, g_mid = [] { Others(), Fill(g_argsU); };
    UpObjs({98, 98}), LearnTypes();  // a type without a place, over both that Build has there
    eolive::g_countWatch = 0;
    // the world: one instance for each even item, half of them of types drawn up to 1,300 m, the others from anywhere
    auto rec = Recorded(false);
    auto* o = reinterpret_cast<eoracle::Obj*>(rec->s.tab["3"].data());
    auto* l0 = reinterpret_cast<eoracle::Lod*>(rec->s.tab["4"].data());
    auto* bl = reinterpret_cast<eoracle::Block*>(rec->s.tab["8"].data());
    inst.assign(kN / 2 * 8, 0);
    for (int i = 0; i < kN; i += 2) {
      const int t = i * 2;
      o[t].bs[3] = static_cast<float>(5 + 40 * u(g)), o[t].lodsMaxFar = l0[t].d[3] = i % 4 ? 600.0f : 1e6f;
      const double az = u(g) * 2 * eiview::kPi, d = 150 + 4000 * u(g) * u(g);
      const float p[3] = {static_cast<float>(196 + d * std::cos(az)), static_cast<float>(40 * u(g)), static_cast<float>(-50 + d * std::sin(az))};
      memcpy(&inst[i / 2 * 8], p, 12), inst[i / 2 * 8 + 3] = static_cast<uint32_t>(t);
    }
    rec->s.pool[1] = inst, bl[3] = whole;
    for (auto& c : rec->ch)
      for (auto& a : c->aux)
        for (size_t at = 24; at < a.list.size(); at += 32) a.list[at] = 99;  // ground details nothing here is made of
    ob.assign(o, o + 100), ls.assign(l0, l0 + 100);
    eoracle::BuildBlockW(eoracle::kPacked, inst.data(), whole, recs);
    eoracle::Tables tb;
    tb.obj = ob.data(), tb.nObj = ob.size(), tb.lod = ls.data(), tb.nLod = ls.size();
    eilever::Keys k;
    k.on = k.flight = k.view = true;
    eilever::g_mem = std::move(rec), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, eilever::g_newMem = true, eilever::g_viewSlow = false;
    eilever::g_checkedOnce = true, g_checkTook = 2.6;
    const eilist::List* held = nullptr;
    double heldAt = 0, x = 0, z = 0, head = u(g) * 6, look = 0, tick = 0;
    Out r;
    for (int f = 0; f < secs * 10 && !g_dead.load(); ++f) {
      const double t = f * 0.1, v = speed(t);
      head += turn * std::sin(t * 0.21) * 0.1, x += v * 0.1 * std::cos(head), z += v * 0.1 * std::sin(head);
      look += (u(g) - 0.5) * 1.5;
      eilist::CamKey c = Key();
      const float ox = static_cast<float>(std::floor(x / 64) * 64), oz = static_cast<float>(std::floor(z / 64) * 64);  // DCS moves the origin in steps
      c.origin[0] += ox, c.lodZero[0] += static_cast<float>(x - ox), c.origin[2] += oz, c.lodZero[2] += static_cast<float>(z - oz);
      SetCam(c);
      float pl[6][4];
      const double dir[3] = {std::cos(look), 0.2 * std::sin(t), std::sin(look)};
      Look(pl, dir, 0.1, 0.6, c.lodZero);
      memcpy(&g_cb11[448], pl, 96);
      eoracle::Cam cam;
      eoracle::Result can;
      eoracle::CamFrom(g_cb10.data(), g_cb10.size(), g_cb11.data(), g_cb11.size(), cam);
      for (const eoracle::Rec& e : recs) eoracle::EvalRec(tb, cam, whole, e, can);
      for (int i = 0; i < kN; ++i) g_inst[i] = !(i & 1) && can.Possible(static_cast<uint32_t>(1000 + i * 2));
      Args();
      if (held && t >= heldAt) {
        g_next = const_cast<eilist::List*>(std::exchange(held, nullptr));
        LvFrame(), ViewChecked(), g_phase = kLvRun, g_started = false, ++r.lists;
        if (plant && g_list.load()) const_cast<eilist::List*>(g_list.load())->view.p0.lodZero[0] += 800, plant = false, x += 800;  // masks of a place 800 m off
      }
      const uint64_t was = g_acc.view, on = g_acc.viewOn;
      const uint64_t n = LvFrame();
      if (const eilist::List* const l = g_list.load(); l && r.lists) {
        ++r.frames, r.left += n;
        for (int i = 0; i < kN; ++i) r.wrong += g_inst[i] && !Called(i), r.held += g_inst[i];
        const bool in = g_acc.viewOn > on;
        r.view += in;
        if (in || g_acc.view > was) {
          double d2 = 0;
          for (int i = 0; i < 3; ++i) d2 += std::pow(static_cast<double>(c.origin[i]) + c.lodZero[i] - l->view.p0.origin[i] - l->view.p0.lodZero[i], 2);
          r.far1 = (std::max)(r.far1, std::sqrt(d2));
        }
        if (tStop > 0 && t >= tStop) {
          if (in && r.back < 0) r.back = t - tStop;
          r.gone += !in && r.back >= 0;
        }
      }
      if (t >= tick) {  // the worker
        tick += 1;
        eilever::Track(1000 + t);
        const eilist::List* const inUse = g_list.load();
        if (!held && (eilever::PathDue(inUse, 1000 + t) || eilever::SlowDue(k, inUse, 1000 + t)) && eilever::Along(k, 1000 + t)) held = g_next.exchange(nullptr), heldAt = t + 2.6;
      }
      if (f % 4 == 3) rig::g.ctx->Flush();
    }
    delete held;
    return r;
  };
  uint64_t wrong = 0, heldAll = 0, dead = 0;
  double far1 = 0, least = 1, at20 = 0, few = kN;
  for (const double v : {5.0, 10.0, 15.0, 20.0, 25.0, 30.0}) {
    Out s;
    for (const double turn : {0.0, 0.1, 0.3}) {  // straight; 6 and 17 degrees a second
      const Out r = fly([v](double) { return v; }, turn, 60, 0, false);
      dead += g_dead.load(), wrong += r.wrong, heldAll += r.held, far1 = (std::max)(far1, r.far1);
      const double part = r.frames ? static_cast<double>(r.view) / static_cast<double>(r.frames) : 0;
      if (v <= 15) least = (std::min)(least, part);
      if (v <= 20 && r.frames) few = (std::min)(few, static_cast<double>(r.left) / static_cast<double>(r.frames));
      if (v == 20 && turn == 0) at20 = part;
      printf("  empty items view, %2.0f m/s, turns of %.0f degrees/s: in use in %.0f %% of %llu frames, %llu lists, %.1f of %d items left out a frame, at most %.0f m from its place\n", v, turn * 180 / eiview::kPi,
             100 * part, eiskip::U(r.frames), eiskip::U(r.lists), r.frames ? static_cast<double>(r.left) / static_cast<double>(r.frames) : 0.0, kN, r.far1);
    }
  }
  if (wrong || dead) printf("   wrong %llu, dead %llu\n", eiskip::U(wrong), eiskip::U(dead));
  Check(!wrong && !dead && heldAll > 5000 && few > 28, "empty items view: 5 to 30 m/s with turns: every item DCS's kernel has something for is drawn");
  Check(far1 > 60 && far1 <= eiview::kMove, "empty items view: ... and the masks are used within the 100 m they hold for, never outside");
  Check(least > 0.8 && at20 > 0.5, "empty items view: ... up to 15 m/s in more than 80 % of the frames, at 20 m/s in more than half");
  // a fast time, then the camera stands: the view part comes back, and stays
  const Out stop = fly([](double t) { return t < 30 ? 120.0 : 0.0; }, 0.1, 60, 30, false);
  if (stop.wrong || g_dead.load() || stop.back < 0 || stop.back > 9 || stop.gone) printf("   wrong %llu dead %d back %.1f s, gone %llu, %llu lists\n", eiskip::U(stop.wrong), g_dead.load() ? 1 : 0, stop.back, eiskip::U(stop.gone), eiskip::U(stop.lists));
  Check(!stop.wrong && !g_dead.load() && stop.back >= 0 && stop.back <= 9 && !stop.gone, "empty items view: after 120 m/s the camera stops: the view part is back within 9 s, and stays");
  // planted: masks of a place 800 m off, used as if they were of here
  const Out off = fly([](double) { return 0.0; }, 0, 30, 0, true);
  Check(off.wrong || g_dead.load(), "empty items view: ... planted: masks used outside their 100 m leave out what is drawn, and this test sees it");
  eilever::g_mem.reset(), eilever::g_pos.clear(), eilever::g_lastPath = -1e9, eilever::g_newMem = false, g_checkTook = 0, eolive::g_countWatch = count;
  eilever::g_checkedOnce = once, eilever::g_madeView = made, eilever::g_viewSlow = slow;
  g_mid = {}, SetCam(Key());
  LvEnd();
  g_viewWanted = false;
  g_argsU->Release(), g_argsU = nullptr;
}
void FlightRound() {
  const bool ok = BirdBufs();
  Check(ok, "empty items guard: the birds' buffers for the test");
  if (ok) Birds();
  Unprovable(), OutOfTime(), Moving(), LostBack(), WayAhead(), Streams(), LongWay(), Turns(), Account(), LowerIsAnew(), DarkWord();
  BirdFree();
}

void Late();  // empty_item_late_test.h
void Ride();  // terrain_hold_ride_test.h
void Vert(bool joint = false);  // empty_item_vert_test.h; joint: empty_item_joint_test.h alone
void Cascade();  // empty_item_cascade_test.h
void Run(bool cascade = false, bool joint = false) {  // cascade, joint: that part alone
  if (!cascade && !joint) ListTest();
  Check(rig::Create(), "empty items skip: WARP device for the test");
  if (!rig::g.ok) {
    rig::Destroy();
    return;
  }
  P(rig::g_renderer.data() + 0x30, rig::g.ctx);
  D3D11_BUFFER_DESC bd{kN * 64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
  bd.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS;  // a kernel fills it (View)
  D3D11_TEXTURE2D_DESC td{};
  td.Width = rig::kW, td.Height = rig::kH, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R32G8X24_TYPELESS, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
  vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  const bool ok = SUCCEEDED(rig::g.dev->CreateBuffer(&bd, nullptr, &g_argsBuf)) && SUCCEEDED(rig::g.dev->CreateTexture2D(&td, nullptr, &g_dsTex)) &&
                  SUCCEEDED(rig::g.dev->CreateDepthStencilView(g_dsTex, &vd, &g_dsv));
  Check(ok, "empty items skip: targets for the test");
  const auto top = ptiming::g_topTid.load();
  const auto terr = tslots::g_terrOrig;
  const tslots::MatFn mat[2] = {tslots::g_matOrig[0], tslots::g_matOrig[1]};
  const bool dedupe = g_hookFlags.texDedupe.load(), attached = texbind::g_attached.load();
  const auto vt = thold::g_env;
  ptiming::g_topTid = GetCurrentThreadId();
  const bool made = MakeBufs();
  Check(made, "empty items guard: buffers for the test");
  const auto varOf = eolive::fastp::g_varOf;
  if (ok && made && !cascade && !joint) Items(), Chains(), Guard(), Ends(), Twice(), Worker(), Starts(), Lever(), FlightRound(), Late(), View(), BesideWater(), SlowView(), Ride(), Vert();
  if (ok && made && !joint) Cascade();
  if (ok && made && joint) Vert(true);
  g_phase = kOff, g_dead = false, g_watch = false, g_quiet = false;
  tslots::g_obs = nullptr;
  ResetState();
  eiguard::Begin(0), eiguard::g_hooked = false, eiguard::g_gen = 0;
  eolive::fastp::g_varOf = varOf;
  FreeBufs();
  for (ID3D11Query*& q : g_ends)
    if (q) q->Release(), q = nullptr;
  tslots::g_terrOrig = terr, tslots::g_matOrig[0] = mat[0], tslots::g_matOrig[1] = mat[1];
  ptiming::g_topTid = top;
  g_hookFlags.texDedupe = dedupe, texbind::g_attached = attached;
  thold::ResetAll(), thold::g_on = false, thold::g_env = vt;
  OnDcs();
  for (IUnknown* u : {static_cast<IUnknown*>(g_argsBuf), static_cast<IUnknown*>(g_dsTex), static_cast<IUnknown*>(g_dsv)})
    if (u) u->Release();
  g_argsBuf = nullptr, g_dsTex = nullptr, g_dsv = nullptr;
  rig::Destroy();
}

}  // namespace eiskiptest
