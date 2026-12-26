// Compute cull of the distant trees, the lever ([D3D] TreeCull=2, default 0, live). Design, rule and expected gain:
// notes/tree-cull.md. On top of tree_cull_observe.h (which draws can be culled) and bb_pack.h (the packed draw).
//
// At a big packed batch of trees in a periphery G-buffer view a compute shader reads what is bound for that draw and writes a
// shorter list: trees that cover no sample, or lie behind the depth already drawn, are left out, the rest keep their order. The
// packed draw then runs with our list and our arguments; DCS's are put back right after it. The image is the same bit for bit.
//
//   Cut       before the draw: everything read at the draw, four dispatches, the compute stage and the targets as they were, our
//             lists where its vertex shader reads DCS's.
//   DrawPost  after it: DCS's lists back, then the packed draw with the second arguments. They are empty unless the shader found
//             something bound that it does not expect; then ours were empty instead.
//   check     [D3D] TreeCullCheck=N: every N-th frame one batch is also drawn into copies of the targets, culled, while DCS's
//             targets get the packed draw as ever; a shader compares every bit of targets, depth and stencil. Every other pair of
//             checks draws the packed draw into both (the control). An occlusion query open around that batch counts it twice.
//   pairs     a pixel shader and input layout not met before in this mission: its batches stay packed until kPairChecks of them were
//             compared like that, trees dropped and no bit different (a pixel shader that writes depth would differ).
//   latch     a differing bit, a fault or a failed creation: off for the session, the packing goes on.
//   gate      TreeCull=2 works only while the GPU has more to do than the render thread (Gate); 3: always, for measuring.
#pragma once

#include "fnv.h"
#include "tree_cull_hlsl.h"

namespace tcull {

// ---------------------------------------------------------------------------
// Pure
// ---------------------------------------------------------------------------
// By the second: GPU minus render thread, ms a frame. On at 0.5 + gain + price, off under 0.25. The lever itself takes gain + price
// (0.35 at most) off that gap, so it never turns itself off. Two levers have one each ([D3D] ComputeCull): Settle.
struct Gate {
  static constexpr double kOn = 0.5 + 0.30 + 0.05, kOff = 0.25;
  static constexpr int kWindow = 5, kDwell = 10;
  bool on = false;
  double gap[kWindow] = {}, mean = 0;
  int n = 0, since = kDwell, unknown = 0;
  // What its own lever took off the gap when it last came in and when it last went out (the last mean within the dwell). The smaller of the two counts:
  // a load that changed in the same seconds is in one of them only. A lever that takes most of the room between kOn and kOff, or more, as on a slower
  // card, would shut its own gate and open it again every 11 s: it goes when the gap without it is under 0.75.
  double before = 0, took[2] = {};
  bool known = false;
  double ShutAt() const { return kOff - (std::max)(0.0, (std::min)(took[0], took[1]) - 0.5); }
  // True: it switched. NaN: not known this second.
  bool Step(double g) {
    ++since;
    if (!std::isfinite(g)) {  // not known for long: shut
      if (!on || ++unknown < kDwell) return false;
      on = known = false, since = n = unknown = 0;
      return true;
    }
    unknown = 0;
    gap[n++ % kWindow] = g;
    if (n < kWindow) return false;
    mean = 0;
    for (const double x : gap) mean += x / kWindow;
    if (known && since <= kDwell) took[on] = (std::max)(0.0, on ? before - mean : mean - before);
    const bool want = mean >= (on ? ShutAt() : kOn);
    if (want == on || since <= kDwell) return false;
    on = want, before = mean, known = true, since = 0, n = 0;
    return true;
  }
  // Another lever that takes its gain off the same gap has just switched: what was read so far is of before. Without this both opened in the
  // same second, together closed the gap, shut, and so on for as long as the load stayed.
  void Settle() { since = 0, n = 0, known = false; }
};

// The tree vertex shaders that are culled, by the hash of their code: those of speedtree5.1.fx (DCS 2.9.33; the same five in 2.9.34's shipped map caches of 2026-12-17) with which the culled
// draw was compared with the packed one on the GPU, every target bit for bit (2026-12-17). Three techniques; two of them are in the
// cache as vs_4_1 and as vs_5_0 with the same instructions. They use the instance number only to look up the list and to compare it
// with the list's count. Which one draws is the packing's choice (bb_pack.h EndRound), and the cull asks for that one's. Any other: not culled.
constexpr uint64_t kVs47[] = {  // records at t4, the count at t7
    0xd5575920a720ecf4ull,                         // FinalColor_Technique_EnableMotionVectorsStatic
    0xc4160441786e0688ull, 0x0068150f348815beull,  // FinalColor_Technique
    0x661a3a17acaa3affull, 0x037d761cda9a905eull,  // ... of the second variant of the file
};
// Those of speedtree4.1.fx (Caucasus; Nevada and the Persian Gulf; 2.9.34's shipped map caches), compared on WARP only, and seen at a
// draw only with [D3D] BillboardSmallMeshes: no 4.1 tree has the ten-vertex mesh.
struct Vs41 {
  uint64_t code;
  int counts, kin;
};
constexpr Vs41 kVs41[] = {  // records at t2; kin: CardKin
    {0x23a5d3d09f807d70ull, 5, 1}, {0x39b8f88d8755d569ull, 5, 1}, {0x4a7a4b3d81083ea8ull, 5, 1},  // Caucasus
    {0x2b3b763bee2f143dull, 5, 1}, {0x756058b7c056ca55ull, 5, 1}, {0x7fcf5d08321d8657ull, 5, 1},  // Nevada, Persian Gulf
    {0x4d49a0ce5d7f6603ull, 6, 2}, {0x3b8647bc579cf28full, 6, 2},                                  // with the last frame's records at t5
    {0xe2ccdb652fcf3d1full, 6, 3}, {0x401049e840f2cc4dull, 6, 3},
    {0xafe3f096d331b467ull, 5, 4}, {0x714001b7ee58473cull, 5, 4},
};
// Shaders that move every vertex of a card (types 4 and 5) alike, bit for bit, whatever they do with other meshes: the packing may take
// one for another on a card mesh (bb_pack.h EndRound). 0: none known. tree_cull_test.h compares them on WARP.
int CardKin(uint64_t code) {
  for (const Vs41& v : kVs41)
    if (v.code == code) return v.kin;
  return 0;
}
std::atomic<uint64_t> g_testVs{0};  // tests: one more, with these slots
VsSlots g_testSlots{4, 7};
uint64_t VsCode(const uint8_t* blob, size_t n) {
  uint32_t off = 0, size = 0;
  if (!bbpk::FindChunk(blob, n, bbpk::FourCC('S', 'H', 'E', 'X'), &off, &size) && !bbpk::FindChunk(blob, n, bbpk::FourCC('S', 'H', 'D', 'R'), &off, &size)) return 0;
  return qvfnv::Fnv64(blob + off, size);
}
VsSlots SlotsOfVs(uint64_t h) {
  const auto in = [h](const auto& list) { return std::find(std::begin(list), std::end(list), h) != std::end(list); };
  for (const Vs41& v : kVs41)
    if (v.code == h) return VsSlots{2, v.counts, true};
  return !h ? VsSlots{} : h == g_testVs.load() ? g_testSlots : in(kVs47) ? VsSlots{4, 7} : VsSlots{};
}
VsSlots VsKnown(const uint8_t* blob, size_t n) { return SlotsOfVs(VsCode(blob, n)); }

// The bounds of a mesh's two cards.
struct Box {
  float card[4] = {0, 1e9f, -1e9f, 1};  // standing card: largest reach sideways, lowest, highest point; 1: the fade scales every axis
  float flat[4] = {0, 0, 1e9f, -1e9f};  // flat card: half size x, z, lowest, highest
  float pivot[4] = {};                  // x: the pivot's largest offset
  float shape[4] = {};                  // x: the indices of a packed instance
};
bool BoxOfMesh(const uint8_t* v, float* out, unsigned nVtx, unsigned nIdx) {
  if (!CardsKnown(v, nVtx)) return false;
  Box b;
  int kinds = 0;
  for (unsigned k = 0; k < nVtx; ++k) {
    float f[18];
    uint32_t op;
    memcpy(f, v + k * 72, sizeof(f));
    memcpy(&op, v + k * 72 + 24, 4);
    if ((op & 7) != 7) b.card[3] = 0;
    if (f[13] == 4.0f) {
      b.card[0] = std::max({b.card[0], std::hypot(f[0], f[1]), std::hypot(f[9], f[11])});
      b.card[1] = std::min(b.card[1], f[2]), b.card[2] = std::max(b.card[2], f[2]), kinds |= 1;
    } else {
      b.flat[0] = std::max(b.flat[0], std::fabs(f[0])), b.flat[1] = std::max(b.flat[1], std::fabs(f[2]));
      b.flat[2] = std::min(b.flat[2], f[1]), b.flat[3] = std::max(b.flat[3], f[1]);
      b.pivot[0] = std::max({b.pivot[0], std::fabs(f[9]), std::fabs(f[11])}), kinds |= 2;
    }
  }
  // The shader joins the bounds of both cards. A mesh of one card (vb_spread.h kSmallShapes): the other is a point at the root.
  if (nVtx <= 6 && kinds == 1) b.flat[2] = b.flat[3] = 0, kinds = 3;
  if (nVtx <= 6 && kinds == 2) b.card[1] = b.card[2] = 0, kinds = 3;
  b.shape[0] = static_cast<float>(nIdx * 16);
  static_assert(sizeof(Box) == 16 * sizeof(float));
  memcpy(out, &b, sizeof(b));
  return kinds == 3;
}

// ---------------------------------------------------------------------------
// Objects (worker: StartLever, ReleaseLever; render thread: the rest)
// ---------------------------------------------------------------------------
constexpr UINT kBuckets = 65536;      // our offset and count list (DCS's has about 19,500)
constexpr UINT kMinTrees = 1u << 19;  // room of our list; it grows with the batches
constexpr UINT kSlotConst = 16;       // constants of one entry of the slot table (the smallest range that can be bound)
enum { kArgs, kTree, kScan, kScatter, kCutCs };
std::atomic<bool> g_ready{false}, g_ready41{false};
std::atomic<const char*> g_latch{nullptr};  // why it is off for the session
std::atomic<int> g_checkEvery{0};           // [D3D] TreeCullCheck
int g_plant = 0;                            // tests: 1 = shaders that drop trees which can be seen
int g_tripAt = 0;                           // tests: a fault planted at that place
void Trip(int at) {
  if (g_tripAt == at) *static_cast<volatile int*>(nullptr) = 0;
}
struct Gpu {
  ID3D11Device* d = nullptr;  // compared only
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11ComputeShader *cs[2][kCutCs] = {}, *cmpF = nullptr, *cmpU = nullptr;
  ID3D11Buffer *off = nullptr, *cnt = nullptr, *args = nullptr, *disp = nullptr, *stats = nullptr, *statSt = nullptr, *slots = nullptr;
  ID3D11Buffer *id = nullptr, *mask = nullptr, *pre = nullptr, *bad = nullptr, *badSt = nullptr;
  ID3D11UnorderedAccessView *uId = nullptr, *uOff = nullptr, *uCnt = nullptr, *uArgs = nullptr, *uMask = nullptr, *uPre = nullptr;
  ID3D11UnorderedAccessView *uDisp = nullptr, *uStats = nullptr, *uBad[3] = {};  // targets (and all), depth, stencil
  ID3D11ShaderResourceView *sId = nullptr, *sOff = nullptr, *sCnt = nullptr, *sDisp = nullptr, *sPacked = nullptr;
  UINT room = 0;
} g_gpu;
struct MeshCb {
  const void* vb = nullptr;  // compared only; bb_pack.h holds it until the reset that clears these too
  ID3D11Buffer* cb = nullptr;
};
std::vector<MeshCb> g_boxes;
struct DepthView {
  const void* tex = nullptr;  // held by the view
  ID3D11ShaderResourceView* v = nullptr;
} g_depth[4];
int g_depthNext = 0;

// What was bound where we bind something; the flags say which of it is not back yet. One draw at a time.
struct Saved {
  bool targets = false, stage = false, lists = false;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* ci[256] = {};
  UINT nci = 0;
  ID3D11ShaderResourceView* srv[7] = {};
  ID3D11UnorderedAccessView* uav[8] = {};
  ID3D11Buffer* cb[5] = {};
  UINT first[5] = {}, num[5] = {};
  ID3D11ShaderResourceView* vs[4] = {};  // DCS's records, ids, offsets and counts, held from Cut to DrawPost
  VsSlots at;                            // where they are bound
  ID3D11ComputeShader* boundCs = nullptr;  // chain_fast.h's note of it; compared only
} g_was;
bool g_cut = false;  // DrawPost has work to do
bool g_second = false;  // the batch's second draw (the packed one, if the shaders refused) is still owed

struct Twin {  // a copy of one of DCS's targets
  ID3D11Texture2D* t = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ShaderResourceView *mine = nullptr, *mineSt = nullptr, *dcs = nullptr, *dcsSt = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
  bool used = false;
};
struct CheckNow {
  bool want = false, drawn = false, waiting = false, control = false;
  int view = 0, at = 0, seen = 0, missed = 0;
  int pair = -1, drawnView = 0;  // whose proof this check is (g_pairs), -1: TreeCullCheck's own
  UINT off = 0;                  // the packed draw's arguments
  uint64_t n = 0, frame = 0;
  Twin w[9];  // 8 targets, the depth
} g_ck;
// Pixel shader and input layout of the batches: nothing at a draw says what their code is, so each pair proves itself.
struct Pair {
  ID3D11PixelShader* ps = nullptr;  // both held: an address is not used again
  ID3D11InputLayout* il = nullptr;
  int cand = -1;  // the vertex shader the packing draws with (its place in the packing's list)
  int good = 0, tries = 0;
  bool off = false;  // could not be proven: packed until the mission's reset
};
constexpr int kPairs = 16, kPairChecks = 2, kPairTries = 64;
int g_pairNeed = kPairChecks;  // tests: 0 = no proof wanted
Pair g_pairs[kPairs];
int g_pairN = 0;
uint64_t g_pairSeen = 0;    // batches of unproven pairs in this frame
uint64_t g_pairFrame = 0;   // the last frame with one
bool g_pairFull = false;    // said
std::atomic<int> g_pairsProven{0}, g_pairsGiven{0};  // for the status line: proven; given up
std::atomic<bool> g_unableSaid{false};  // why the check cannot compare, once a session
uint32_t g_statLast[4] = {};
bool g_statHave = false, g_statAsked = false;
uint64_t g_statFrame = 0;

void Latch(const char* why) {
  const char* none = nullptr;
  if (g_latch.compare_exchange_strong(none, why)) vbsp::Note("tree cull: OFF for this session, the packed trees go on: %s", why);
}

// The targets through d3d11's own entry: fixation_depth.h notes DCS's binds in its hook, and ours are none.
void SetTargets(Ctx* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
  if (fixdepth::g_omSlot >= 0 && fixdepth::g_omOrig && (*reinterpret_cast<void***>(c))[fixdepth::g_omSlot] == reinterpret_cast<void*>(&fixdepth::OmHook))
    fixdepth::OmPast(c, n, r, d);
  else
    c->OMSetRenderTargets(n, r, d);
}
template <class T, size_t N>
void Move(T* (&to)[N], T* (&from)[N]) {
  for (size_t i = 0; i < N; ++i) to[i] = from[i], from[i] = nullptr;
}
void TakeTargets(Ctx* c) {
  if (g_seen.dsv)
    Move(g_was.rtv, g_seen.rtv), g_was.dsv = g_seen.dsv, g_seen.dsv = nullptr;
  else
    c->OMGetRenderTargets(8, g_was.rtv, &g_was.dsv);
  g_was.targets = true;
  SetTargets(c, 0, nullptr, nullptr);
}
void TargetsBack(Ctx* c) {
  if (!g_was.targets) return;
  SetTargets(c, 8, g_was.rtv, g_was.dsv);
  g_was.targets = false;
  for (auto*& x : g_was.rtv) Rel(x);
  Rel(g_was.dsv);
}
void TakeStage(Ctx* c) {
  Saved& w = g_was;
  w.nci = 256;
  w.boundCs = chainfast::g_curCs;
  c->CSGetShader(&w.cs, w.ci, &w.nci);
  c->CSGetShaderResources(8, 7, w.srv);
  c->CSGetUnorderedAccessViews(0, 8, w.uav);
  g_gpu.c1->CSGetConstantBuffers1(0, 5, w.cb, w.first, w.num);
  w.stage = true;
}
void StageBack(Ctx* c) {
  Saved& w = g_was;
  if (!w.stage) return;
  static const UINT keep[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};  // append buffers keep their counters
  c->CSSetUnorderedAccessViews(0, 8, w.uav, keep);
  c->CSSetShaderResources(8, 7, w.srv);
  g_gpu.c1->CSSetConstantBuffers1(0, 5, w.cb, w.first, w.num);
  c->CSSetShader(w.cs, w.nci ? w.ci : nullptr, w.nci);
  chainfast::g_curCs = w.boundCs;  // its hook has noted our binds as DCS's
  w.stage = false;
  for (auto*& x : w.srv) Rel(x);
  for (auto*& x : w.uav) Rel(x);
  for (auto*& x : w.cb) Rel(x);
  for (UINT i = 0; i < w.nci; ++i) Rel(w.ci[i]);
  Rel(w.cs);
}
void SetLists(Ctx* c, VsSlots at, ID3D11ShaderResourceView* const* v) {  // ids, offsets, counts
  const bool row = at.counts == at.records + 3;
  c->VSSetShaderResources(at.records + 1, row ? 3 : 2, v);
  if (!row) c->VSSetShaderResources(at.counts, 1, v + 2);
}
void OurLists(Ctx* c) {
  ID3D11ShaderResourceView* o[3] = {g_gpu.sId, g_gpu.sOff, g_gpu.sCnt};
  g_was.lists = true;
  SetLists(c, g_was.at, o);
}
void ListsBack(Ctx* c) {
  if (!g_was.lists) return;
  SetLists(c, g_was.at, g_was.vs + 1);
  g_was.lists = false;
}
// Everything of DCS's back, whatever was under way.
void PutBack(Ctx* c) {
  StageBack(c), TargetsBack(c), ListsBack(c);
  for (auto*& x : g_was.vs) Rel(x);
  g_cut = false;
}
// What a fault left behind: references taken before anything of ours was set.
void LetGo() {
  Saved& w = g_was;
  for (auto*& x : w.rtv) Rel(x);
  for (auto*& x : w.srv) Rel(x);
  for (auto*& x : w.uav) Rel(x);
  for (auto*& x : w.cb) Rel(x);
  for (auto*& x : w.ci) Rel(x);
  Rel(w.dsv), Rel(w.cs);
}

bool MakeBuf(ID3D11Device* d, UINT bytes, UINT bind, UINT misc, UINT stride, ID3D11Buffer** b, const void* data = nullptr, D3D11_USAGE u = D3D11_USAGE_DEFAULT) {
  const D3D11_BUFFER_DESC bd{bytes, u, bind, u == D3D11_USAGE_STAGING ? static_cast<UINT>(D3D11_CPU_ACCESS_READ) : 0u, misc, stride};
  const D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
  return SUCCEEDED(d->CreateBuffer(&bd, data ? &sd : nullptr, b));
}
// f: R32_UINT elements, R32_TYPELESS raw, UNKNOWN structured.
bool ViewU(ID3D11Device* d, ID3D11Buffer* b, DXGI_FORMAT f, UINT n, ID3D11UnorderedAccessView** v, UINT first = 0) {
  D3D11_UNORDERED_ACCESS_VIEW_DESC x{};
  x.Format = f, x.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, x.Buffer.FirstElement = first, x.Buffer.NumElements = n;
  x.Buffer.Flags = f == DXGI_FORMAT_R32_TYPELESS ? static_cast<UINT>(D3D11_BUFFER_UAV_FLAG_RAW) : 0u;
  return SUCCEEDED(d->CreateUnorderedAccessView(b, &x, v));
}
bool ViewS(ID3D11Device* d, ID3D11Buffer* b, DXGI_FORMAT f, UINT n, ID3D11ShaderResourceView** v) {
  D3D11_SHADER_RESOURCE_VIEW_DESC x{};
  x.Format = f, x.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX, x.BufferEx.NumElements = n;
  x.BufferEx.Flags = f == DXGI_FORMAT_R32_TYPELESS ? static_cast<UINT>(D3D11_BUFFEREX_SRV_FLAG_RAW) : 0u;
  return SUCCEEDED(d->CreateShaderResourceView(b, &x, v));
}
// Room in our list for a batch that had so many trees when last read back (one that outgrew it is refused by the shader).
bool Room(ID3D11Device* d, uint32_t trees) {
  Gpu& g = g_gpu;
  const uint64_t need = static_cast<uint64_t>(trees) + trees / 4;
  if (need <= g.room) return true;
  uint64_t n = kMinTrees;
  while (n < need) n *= 2;
  if (n > 1u << 23) return false;  // a dispatch has at most 65,535 groups of 256
  const UINT r = static_cast<UINT>(n), grp = r / 256;
  Rel(g.sId), Rel(g.uId), Rel(g.uMask), Rel(g.uPre), Rel(g.id), Rel(g.mask), Rel(g.pre);
  g.room = 0;
  const UINT uav = D3D11_BIND_UNORDERED_ACCESS, st = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
  if (!MakeBuf(d, r * 4, uav | D3D11_BIND_SHADER_RESOURCE, 0, 0, &g.id) || !ViewU(d, g.id, DXGI_FORMAT_R32_UINT, r, &g.uId) || !ViewS(d, g.id, DXGI_FORMAT_R32_UINT, r, &g.sId) ||
      !MakeBuf(d, grp * 32, uav, st, 4, &g.mask) || !ViewU(d, g.mask, DXGI_FORMAT_UNKNOWN, grp * 8, &g.uMask) ||
      !MakeBuf(d, grp * 4, uav, st, 4, &g.pre) || !ViewU(d, g.pre, DXGI_FORMAT_UNKNOWN, grp, &g.uPre))
    return Latch("its list could not be created"), false;
  g.room = r;
  return true;
}
ID3D11Buffer* BoxFor(ID3D11Device* d, const void* vb) {
  for (const MeshCb& b : g_boxes)
    if (b.vb == vb) return b.cb;
  const float* v = bbpk::MeshBox(vb);
  if (!v) return nullptr;
  MeshCb b;
  b.vb = vb;
  if (!MakeBuf(d, sizeof(Box), D3D11_BIND_CONSTANT_BUFFER, 0, 0, &b.cb, v, D3D11_USAGE_IMMUTABLE)) return Latch("a constant buffer could not be created"), nullptr;
  g_boxes.push_back(b);
  return b.cb;
}
// The pass's depth as the shader reads it, in place (StateOfDraw has judged the texture).
ID3D11ShaderResourceView* DepthFor(ID3D11Device* d) {
  for (const DepthView& e : g_depth)
    if (e.v && e.tex == g_p.tex) return e.v;
  D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
  g_p.dsv->GetDesc(&vd);
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.Format = vd.Format == DXGI_FORMAT_D32_FLOAT ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sd.Texture2D.MipLevels = 1;
  ID3D11Resource* t = nullptr;
  g_p.dsv->GetResource(&t);
  DepthView& e = g_depth[g_depthNext++ % 4];
  Rel(e.v);
  e.tex = nullptr;
  if (SUCCEEDED(d->CreateShaderResourceView(t, &sd, &e.v))) e.tex = g_p.tex;
  else e.v = nullptr, Latch("DCS's depth could not be read");
  Rel(t);
  return e.v;
}

// The four dispatches, on what DCS has bound at this draw. The targets must be off; the compute stage is as before afterwards.
void Dispatches(Ctx* c, ID3D11Buffer* box, ID3D11ShaderResourceView* depth, UINT slot) {
  Gpu& g = g_gpu;
  ID3D11ComputeShader* const* const cs = g.cs[g_was.at.st4];
  TakeStage(c);
  ID3D11Buffer* b[5] = {};
  UINT f[5] = {}, n[5] = {};
  if (g_seen.cb[0]) {
    for (int k = 0; k < 3; ++k) b[k] = g_seen.cb[k], f[k] = g_seen.first[k], n[k] = g_seen.num[k], g_seen.cb[k] = nullptr;
  } else {
    g.c1->VSGetConstantBuffers1(0, 1, b, f, n);
    g.c1->VSGetConstantBuffers1(10, 2, b + 1, f + 1, n + 1);
  }
  b[3] = box, n[3] = 16;
  b[4] = g.slots, f[4] = slot * kSlotConst, n[4] = kSlotConst;
  ID3D11ShaderResourceView* s[7] = {g_was.vs[0], g_was.vs[1], g_was.vs[2], g_was.vs[3], depth, nullptr, g.sPacked};
  ID3D11UnorderedAccessView* u[8] = {g.uId, g.uOff, g.uCnt, g.uArgs, g.uMask, g.uPre, g.uDisp, g.uStats};
  c->CSSetShaderResources(8, 7, s);
  c->CSSetUnorderedAccessViews(0, 8, u, nullptr);
  g.c1->CSSetConstantBuffers1(0, 5, b, f, n);
  for (int k = 0; k < 3; ++k) Rel(b[k]);  // the stage holds them
  c->CSSetShader(cs[kArgs], nullptr, 0);
  Trip(1);
  c->Dispatch(1, 1, 1);
  ID3D11UnorderedAccessView* none = nullptr;
  c->CSSetUnorderedAccessViews(6, 1, &none, nullptr);
  c->CSSetShaderResources(13, 1, &g.sDisp);
  c->CSSetShader(cs[kTree], nullptr, 0);
  c->DispatchIndirect(g.disp, 0);
  c->CSSetShader(cs[kScan], nullptr, 0);
  c->Dispatch(1, 1, 1);
  c->CSSetShader(cs[kScatter], nullptr, 0);
  c->DispatchIndirect(g.disp, 0);
  StageBack(c);
}

// --- the identity check -----------------------------------------------------
void FreeTwin(Twin& w) {
  Rel(w.rtv), Rel(w.dsv), Rel(w.mine), Rel(w.mineSt), Rel(w.dcs), Rel(w.dcsSt), Rel(w.t);
  w = Twin{};
}
bool ViewOf(ID3D11Device* d, ID3D11Texture2D* t, DXGI_FORMAT f, ID3D11ShaderResourceView** v, UINT mip = 0, UINT slice = 0) {
  D3D11_SHADER_RESOURCE_VIEW_DESC x{};
  x.Format = f, x.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
  x.Texture2DArray = {mip, 1, slice, 1};
  return SUCCEEDED(d->CreateShaderResourceView(t, &x, v));
}
// 0 float, 1 uint, -1 sint (no target of DCS's G-buffer has that: not compared)
int Kind(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R32G32B32A32_UINT: case DXGI_FORMAT_R32G32B32_UINT: case DXGI_FORMAT_R16G16B16A16_UINT: case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R10G10B10A2_UINT: case DXGI_FORMAT_R8G8B8A8_UINT: case DXGI_FORMAT_R16G16_UINT: case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_R8G8_UINT: case DXGI_FORMAT_R16_UINT: case DXGI_FORMAT_R8_UINT: return 1;
    case DXGI_FORMAT_R32G32B32A32_SINT: case DXGI_FORMAT_R32G32B32_SINT: case DXGI_FORMAT_R16G16B16A16_SINT: case DXGI_FORMAT_R32G32_SINT:
    case DXGI_FORMAT_R8G8B8A8_SINT: case DXGI_FORMAT_R16G16_SINT: case DXGI_FORMAT_R32_SINT: case DXGI_FORMAT_R8G8_SINT:
    case DXGI_FORMAT_R16_SINT: case DXGI_FORMAT_R8_SINT: return -1;
    default: return 0;
  }
}
// One of DCS's targets (at: its slot, 8 the depth) copied as it is now, with the views the draw and the comparison need. DCS's
// G-buffer targets are slices of one array texture; the copy is a plain texture of that slice's size.
// into: another cull's copies (compute_cull_lever.h, who: its name for the line).
bool MakeTwin(Ctx* c, ID3D11Device* d, int at, ID3D11RenderTargetView* r, ID3D11DepthStencilView* z, Twin* into = nullptr, const char* who = "tree cull") {
  Twin& w = into ? *into : g_ck.w[at];
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  D3D11_DEPTH_STENCIL_VIEW_DESC zd{};
  if (r) r->GetDesc(&rd);
  if (z) z->GetDesc(&zd);
  const DXGI_FORMAT f = r ? rd.Format : zd.Format;
  const UINT dim = r ? static_cast<UINT>(rd.ViewDimension) : static_cast<UINT>(zd.ViewDimension);
  UINT mip = 0, slice = 0;
  bool ok = Kind(f) >= 0;
  if (r && rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = rd.Texture2D.MipSlice;
  else if (r && rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && rd.Texture2DArray.ArraySize == 1) mip = rd.Texture2DArray.MipSlice, slice = rd.Texture2DArray.FirstArraySlice;
  else if (!r && zd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D) mip = zd.Texture2D.MipSlice;
  else ok = false;
  ID3D11Resource* o = nullptr;
  ID3D11Texture2D* t = nullptr;
  r ? r->GetResource(&o) : z->GetResource(&o);
  o->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t));
  Rel(o);
  D3D11_TEXTURE2D_DESC td{};
  if (t) t->GetDesc(&td);
  const D3D11_TEXTURE2D_DESC was = td;
  ok = ok && t && td.SampleDesc.Count == 1 && (td.BindFlags & D3D11_BIND_SHADER_RESOURCE);
  td.Width = std::max(1u, td.Width >> mip), td.Height = std::max(1u, td.Height >> mip), td.MipLevels = td.ArraySize = 1;
  const bool plainDepth = f == DXGI_FORMAT_D32_FLOAT;
  const DXGI_FORMAT read = r ? f : plainDepth ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  if (ok && (!w.t || w.td.Width != td.Width || w.td.Height != td.Height || w.td.Format != td.Format || w.f != f)) {
    FreeTwin(w);
    D3D11_TEXTURE2D_DESC nd = td;
    nd.Usage = D3D11_USAGE_DEFAULT, nd.CPUAccessFlags = nd.MiscFlags = 0;
    nd.BindFlags = (r ? D3D11_BIND_RENDER_TARGET : D3D11_BIND_DEPTH_STENCIL) | D3D11_BIND_SHADER_RESOURCE;
    D3D11_RENDER_TARGET_VIEW_DESC nr{};
    nr.Format = f, nr.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    D3D11_DEPTH_STENCIL_VIEW_DESC nz{};
    nz.Format = f, nz.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ok = SUCCEEDED(d->CreateTexture2D(&nd, nullptr, &w.t)) && ViewOf(d, w.t, read, &w.mine) &&
         (r ? SUCCEEDED(d->CreateRenderTargetView(w.t, &nr, &w.rtv)) : SUCCEEDED(d->CreateDepthStencilView(w.t, &nz, &w.dsv))) &&
         (r || plainDepth || ViewOf(d, w.t, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, &w.mineSt));
    if (ok) w.td = td, w.f = f;
    else FreeTwin(w);
  }
  ok = ok && ViewOf(d, t, read, &w.dcs, mip, slice) && (!w.mineSt || ViewOf(d, t, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, &w.dcsSt, mip, slice));
  if (ok) c->CopySubresourceRegion(w.t, 0, 0, 0, 0, t, D3D11CalcSubresource(mip, slice, was.MipLevels), nullptr);
  else if (!g_unableSaid.exchange(true))
    vbsp::Note("%s: identity check not possible: target %d (8 = depth): view dimension %u, format %d, mip %u, slice %u; texture %ux%u, format %d, %u mips, %u slices, %u samples, bind 0x%x", who, at, dim,
               static_cast<int>(f), mip, slice, was.Width, was.Height, static_cast<int>(was.Format), was.MipLevels, was.ArraySize, was.SampleDesc.Count, was.BindFlags);
  Rel(t);
  return w.used = ok;
}
void EndCheck() {
  for (Twin& w : g_ck.w) Rel(w.dcs), Rel(w.dcsSt), w.used = false;
  g_ck.drawn = g_ck.want = false;
}
// This batch is the one to check: DCS's targets copied, the draw made into the copies, culled or (the control) as it is. The hook's
// own draw then goes to DCS's targets as it is. False: not possible here.
bool CheckDraw(Ctx* c, ID3D11Device* d, ID3D11Buffer* box, ID3D11ShaderResourceView* depth, ID3D11Buffer* args, UINT off) {
  CheckNow& k = g_ck;
  k.control = k.pair < 0 && ((k.n >> 1) & 1);
  k.drawnView = g_p.view, k.off = off;
  TakeTargets(c);
  bool ok = MakeTwin(c, d, 8, nullptr, g_was.dsv);
  for (int i = 0; i < 8 && ok; ++i)
    if (g_was.rtv[i]) ok = MakeTwin(c, d, i, g_was.rtv[i], nullptr);
  if (!ok) {
    ++g_acc.unable;
    TargetsBack(c), EndCheck();
    return false;
  }
  c->Flush();  // notes/tree-cull.md: the driver may serve a copy's old contents to the first read after it
  if (!k.control) Dispatches(c, box, depth, off / 20);
  ID3D11RenderTargetView* r[8];
  for (int i = 0; i < 8; ++i) r[i] = k.w[i].used ? k.w[i].rtv : nullptr;
  SetTargets(c, 8, r, k.w[8].dsv);
  if (k.control) {
    c->DrawIndexedInstancedIndirect(args, off);
  } else {
    OurLists(c);
    c->DrawIndexedInstancedIndirect(g_gpu.args, 0);
    ListsBack(c);
    c->DrawIndexedInstancedIndirect(g_gpu.disp, 16);
  }
  TargetsBack(c);
  k.want = false, k.drawn = true;
  return true;
}
// After the hook's own draw: each pair compared.
void CheckCompare(Ctx* c) {
  CheckNow& k = g_ck;
  Gpu& g = g_gpu;
  TakeTargets(c);
  TakeStage(c);
  Trip(4);
  const UINT zero[4] = {};
  c->ClearUnorderedAccessViewUint(g.uBad[0], zero);
  ID3D11Buffer* none[5] = {};
  c->CSSetConstantBuffers(0, 5, none);
  const auto one = [&](ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, bool u, int at, const D3D11_TEXTURE2D_DESC& td) {
    ID3D11ShaderResourceView* s[7] = {a, b};
    ID3D11UnorderedAccessView* v[8] = {g.uBad[at]};
    c->CSSetShaderResources(8, 7, s);
    c->CSSetUnorderedAccessViews(0, 8, v, nullptr);
    c->CSSetShader(u ? g.cmpU : g.cmpF, nullptr, 0);
    c->Dispatch((td.Width + 7) / 8, (td.Height + 7) / 8, 1);
  };
  for (int i = 0; i < 8; ++i)
    if (k.w[i].used) one(k.w[i].dcs, k.w[i].mine, Kind(k.w[i].f) == 1, 0, k.w[i].td);
  one(k.w[8].dcs, k.w[8].mine, false, 1, k.w[8].td);
  if (k.w[8].mineSt) one(k.w[8].dcsSt, k.w[8].mineSt, true, 2, k.w[8].td);
  StageBack(c);
  TargetsBack(c);
  c->CopySubresourceRegion(g.badSt, 0, 0, 0, 0, g.bad, 0, nullptr);
  const auto also = [&](ID3D11Buffer* b, UINT from, UINT to) {
    const D3D11_BOX x{from, 0, 0, from + 4, 1, 1};
    c->CopySubresourceRegion(g.badSt, 0, to, 0, 0, b, 0, &x);
  };
  // trees of the second draw (over 0: the shaders refused the batch), of ours, of the packed draw
  also(g.disp, 20, 16), also(g.args, 4, 20), also(bbpk::g_argsOut, k.off + 4, 24);
  k.waiting = true, k.frame = g_seq;
  EndCheck();
}
// A pair's check came back without a differing bit. It says something only if trees were left out, and some drawn.
void PairRead(Pair& p, uint32_t second, uint32_t ours, uint32_t packed) {
  if (!second && ours && ours < packed && ++p.good == g_pairNeed)
    vbsp::Note("tree cull: pixel shader and input layout %d: %d culled batches equal to the packed ones, culled from now on", static_cast<int>(&p - g_pairs) + 1, p.good), ++g_pairsProven;
  else if (p.good < g_pairNeed && p.tries >= kPairTries)
    p.off = true, ++g_pairsGiven, vbsp::Note("tree cull: pixel shader and input layout %d: not proven in %d tries, its batches stay packed", static_cast<int>(&p - g_pairs) + 1, p.tries);
}
void ReadCheck(Ctx* c) {
  CheckNow& k = g_ck;
  D3D11_MAPPED_SUBRESOURCE m{};
  const HRESULT h = c->Map(g_gpu.badSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
  if (h == DXGI_ERROR_WAS_STILL_DRAWING && g_seq < k.frame + 600) return;
  k.waiting = false;
  const int pair = k.pair;
  k.pair = -1;
  if (FAILED(h)) return (void)++g_acc.unable;
  uint32_t b[7];
  memcpy(b, m.pData, sizeof(b));
  c->Unmap(g_gpu.badSt, 0);
  ++(k.control ? g_acc.controls : g_acc.checks)[k.drawnView];
  if (b[0] || b[1] || b[2]) {
    ++(k.control ? g_acc.controlBad : g_acc.checkBad);
    vbsp::Note("tree cull: identity check%s, view %d: %u samples of the targets, %u of the depth, %u of the stencil DIFFER", k.control ? " (control, the packed draw twice)" : "", k.drawnView, b[0],
               b[1], b[2]);
    if (!k.control) Latch("a culled batch drew another image than the packed one");
  } else if (pair >= 0) {
    PairRead(g_pairs[pair], b[4], b[5], b[6]);
  }
  if (pair >= 0) return;
  ++k.n;
  k.view = static_cast<int>(k.n & 1), k.at = static_cast<int>(k.n >> 2) % 4;
}

// --- the shaders' own counters ------------------------------------------------
constexpr uint64_t kStatEvery = 61;  // not a multiple of the timed frames' step: its cost is in some of them
void ReadStats(Ctx* c) {
  Gpu& g = g_gpu;
  if (g_statAsked) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (g_seq < g_statFrame + 3) return;
    const HRESULT h = c->Map(g.statSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (h == DXGI_ERROR_WAS_STILL_DRAWING) return;
    g_statAsked = false;
    if (FAILED(h)) return;
    uint32_t v[4];
    memcpy(v, m.pData, sizeof(v));
    c->Unmap(g.statSt, 0);
    for (int i = 0; i < 4 && g_statHave; ++i) g_acc.gpu[i] += v[i] - g_statLast[i];  // they wrap
    memcpy(g_statLast, v, sizeof(v));
    g_statHave = true;
  } else if (g_seq >= g_statFrame + kStatEvery || g_seq < g_statFrame) {
    c->CopyResource(g.statSt, g.stats);
    g_statAsked = true, g_statFrame = g_seq;
  }
}

// --- the pairs ------------------------------------------------------------------
// The bound pair's place in g_pairs; -1: no room for it.
int PairNow(Ctx* c) {
  Pair now;
  c->PSGetShader(&now.ps, nullptr, nullptr);
  c->IAGetInputLayout(&now.il);
  now.cand = bbpk::g_rt.cand;
  int i = 0;
  while (i < g_pairN && (g_pairs[i].ps != now.ps || g_pairs[i].il != now.il || g_pairs[i].cand != now.cand)) ++i;
  if (i == g_pairN && i < kPairs) return g_pairs[g_pairN++] = now, i;
  Rel(now.ps), Rel(now.il);
  if (i < kPairs) return i;
  if (!g_pairFull) g_pairFull = true, vbsp::Note("tree cull: more than %d pairs of pixel shader and input layout: the others' batches stay packed", kPairs);
  return -1;
}
void DropPairs() {
  for (Pair& p : g_pairs) Rel(p.ps), Rel(p.il), p = Pair{};
  g_pairN = 0, g_pairFull = false, g_ck.pair = -1;
  g_pairsProven = g_pairsGiven = 0;
}

// --- called by tree_cull_observe.h and vb_spread.h (render thread) --------------
ID3D11DeviceContext1* CutCtx() { return g_gpu.c1; }  // null before the first cull
// A packed draw that passed the observer's checks; its arguments are in vbsp::g_rt. True: it will draw our list.
bool Cut(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, uint32_t trees) {
  Gpu& g = g_gpu;
  if (!g_ready.load(std::memory_order_acquire) || g_latch.load(std::memory_order_relaxed) || d != g.d) return false;
  if (bbpk::g_rt.cullVs.st4 && !g_ready41.load(std::memory_order_acquire)) return false;
  ID3D11Buffer* const args = vbsp::g_rt.argsOverride;
  const UINT off = vbsp::g_rt.argsOffset;
  if (!args || args != bbpk::g_argsOut || off % 20 || off / 20 >= static_cast<UINT>(bbpk::kSlots)) return false;
  if (!g.c1 && FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g.c1)))) return g.c1 = nullptr, Latch("no Direct3D 11.1 context"), false;
  if (!Room(d, trees)) return false;
  ID3D11Buffer* const box = BoxFor(d, vb);
  ID3D11ShaderResourceView* const depth = box ? DepthFor(d) : nullptr;
  if (!depth) return false;
  CheckNow& k = g_ck;
  const int pair = g_pairNeed ? PairNow(c) : -1;
  const bool proof = g_pairNeed && (pair < 0 || g_pairs[pair].good < g_pairNeed);
  if (proof) {  // another batch each frame: one whose trees all stay or all go says nothing
    g_pairFrame = g_seq;
    if (pair < 0 || g_pairs[pair].off || g_timed || k.drawn || k.waiting || g_pairSeen++ != g_seq % 4) return false;
  }
  g_cut = true;
  g_was.at = bbpk::g_rt.cullVs;
  if (g_seen.vs[0])
    Move(g_was.vs, g_seen.vs);
  else
    GetLists(c, g_was.at, g_was.vs);
  if (proof) {
    ++g_pairs[pair].tries, k.pair = pair;
    if (!CheckDraw(c, d, box, depth, args, off)) {
      k.pair = -1, g_pairs[pair].off = true, ++g_pairsGiven;
      vbsp::Note("tree cull: pixel shader and input layout %d: cannot be compared, its batches stay packed", pair + 1);
    }
    return false;
  }
  if (k.want && !g_timed && k.view == g_p.view && k.seen++ == k.at && CheckDraw(c, d, box, depth, args, off)) return false;
  TakeTargets(c);
  Dispatches(c, box, depth, off / 20);
  TargetsBack(c);
  OurLists(c);
  Trip(2);
  vbsp::g_rt.argsOverride = g.args, vbsp::g_rt.argsOffset = 0;
  g_second = true;
  return true;
}
void PostBody(Ctx* c) {
  const uint64_t t0 = g_timed ? __rdtsc() : 0;
  Trip(3);
  if (g_was.lists) {
    ListsBack(c);
    g_second = false;
    c->DrawIndexedInstancedIndirect(g_gpu.disp, 16);
  }
  if (g_ck.drawn) CheckCompare(c);
  PutBack(c);
  if (g_timed) {
    const double t = static_cast<double>(__rdtsc() - t0) - g_floorTicks;
    g_frameTicks += t, g_cutNow += t;
  }
}
// After a fault: DCS's state back, or left as it is if that faults too.
void CutAbort(Ctx* c) {
  __try {
    PutBack(c);
    DropSeen(), LetGo(), EndCheck();
    Rel(g_p.dsv);  // no pass end will come
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_was.targets = g_was.stage = g_was.lists = g_cut = false;
  }
}
// After a fault behind DCS's draw, its state back: a batch the shaders refused has not been drawn yet.
void SecondDraw(Ctx* c) {
  if (!g_second) return;
  g_second = false;
  __try {
    c->DrawIndexedInstancedIndirect(g_gpu.disp, 16);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}
void DrawPost(Ctx* c) {
  __try {
    PostBody(c);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
    CutAbort(c);
    SecondDraw(c);
  }
}
void CutFrame(Ctx* c) {
  CheckNow& k = g_ck;
  if (!g_ready.load(std::memory_order_acquire) || g_latch.load(std::memory_order_relaxed)) return;
  ReadStats(c);
  if (k.waiting && g_seq >= k.frame + 3) ReadCheck(c);
  if (k.want && k.seen && k.at >= k.seen) k.at = 0, k.missed = 0;  // fewer batches than that in this view: its first one
  if (k.want && ++k.missed > 8) {  // no such batch in this view: the other eye
    if (k.at) k.at = 0;
    else k.view ^= 1;
    k.missed = 0;
  }
  const int every = g_checkEvery.load(std::memory_order_relaxed);
  if (every <= 0) k.want = false;
  else if (!k.want && !k.waiting && g_seq % static_cast<uint64_t>(every) == 0) k.want = true, k.missed = 0;
  k.seen = 0, g_pairSeen = 0;
  // the copies of DCS's targets are large: not kept without a check in sight
  if (k.w[8].t && every <= 0 && !k.waiting && !k.drawn && g_seq > std::max(k.frame, g_pairFrame) + 120)
    for (Twin& w : k.w) FreeTwin(w);
}
// A mission's reset: what belongs to the old scene.
void ResetCut() {
  for (MeshCb& b : g_boxes) Rel(b.cb);
  g_boxes.clear();
  for (DepthView& e : g_depth) Rel(e.v), e.tex = nullptr;
  EndCheck();
  for (Twin& w : g_ck.w) FreeTwin(w);
  g_ck.waiting = false, g_ck.pair = -1;
  if (!g_keepPairs) DropPairs();
  g_statHave = g_statAsked = false, g_statFrame = g_seq;
}

// --- worker -----------------------------------------------------------------
void ReleaseGpu() {
  g_ready = g_ready41 = false;
  Gpu& g = g_gpu;
  for (auto& set : g.cs)
    for (auto*& x : set) Rel(x);
  Rel(g.cmpF), Rel(g.cmpU), Rel(g.c1);
  for (auto** x : {&g.uId, &g.uOff, &g.uCnt, &g.uArgs, &g.uMask, &g.uPre, &g.uDisp, &g.uStats, &g.uBad[0], &g.uBad[1], &g.uBad[2]}) Rel(*x);
  for (auto** x : {&g.sId, &g.sOff, &g.sCnt, &g.sDisp, &g.sPacked}) Rel(*x);
  for (auto** x : {&g.off, &g.cnt, &g.args, &g.disp, &g.stats, &g.statSt, &g.slots, &g.id, &g.mask, &g.pre, &g.bad, &g.badSt}) Rel(*x);
  g = Gpu{};
}
void ReleaseLever() {  // nothing of ours is under way (ReleaseAll)
  ResetCut();
  g_ck = CheckNow{};
  ReleaseGpu();
  g_latch = nullptr;
}
ID3D11ComputeShader* MakeCs(ID3D11Device* d, const char* src, const char* entry, const char* macro, const char* value, std::string* err, bool st4 = false) {
  const D3D_SHADER_MACRO m[3] = {{macro, value}, {"ST4", st4 ? "1" : "0"}, {nullptr, nullptr}};
  ID3DBlob *b = nullptr, *e = nullptr;
  ID3D11ComputeShader* s = nullptr;
  if (SUCCEEDED(chainfast::g_compile(src, strlen(src), "tree_cull", m, nullptr, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)) && b)
    d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
  else if (e)
    err->assign(static_cast<const char*>(e->GetBufferPointer()), e->GetBufferSize());
  if (b) b->Release();
  if (e) e->Release();
  return s;
}
bool MakeSet(ID3D11Device* d, bool st4, std::string* err) {
  const char* const entry[kCutCs] = {"csArgs", "csTree", "csScan", "csScatter"};
  for (int i = 0; i < kCutCs; ++i)
    if (!(g_gpu.cs[st4][i] = MakeCs(d, kCutHlsl, entry[i], "PLANT", std::to_string(g_plant).c_str(), err, st4))) return false;
  return true;
}
// The shaders for speedtree4.1's trees, once BillboardSmallMeshes is on and the lever is ready (worker). False: they did not build:
// those trees stay packed.
bool StartLever41(ID3D11Device* d) {
  if (g_ready41.load() || !g_ready.load() || d != g_gpu.d) return true;
  std::string err;
  if (!MakeSet(d, true, &err)) {
    for (auto*& x : g_gpu.cs[1]) Rel(x);  // not published: the render thread has not seen them
    return Log("tree cull: shaders for speedtree4.1: %s", err.c_str()), false;
  }
  g_ready41.store(true, std::memory_order_release);
  return true;
}
// What the lever needs before the first tree. Null: there; "": not yet, the packing has no argument ring; else why it cannot run.
const char* StartLever(ID3D11Device* d) {
  Gpu& g = g_gpu;
  if (g_ready.load()) return nullptr;
  if (!d || !bbpk::g_ringReady.load(std::memory_order_acquire)) return "";
  D3D11_FEATURE_DATA_D3D11_OPTIONS o{};
  if (FAILED(d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof(o))) || !o.ConstantBufferOffsetting) return "no constant buffer offsets on this device";
  if (!chainfast::LoadCompiler()) return "no shader compiler";
  std::string err;
  bool ok = MakeSet(d, false, &err);
  ok = ok && (g.cmpF = MakeCs(d, kCompareHlsl, "csCompare", "T", "float4", &err)) && (g.cmpU = MakeCs(d, kCompareHlsl, "csCompare", "T", "uint4", &err));
  if (!ok) {
    Log("tree cull: shaders: %s", err.c_str());
    return ReleaseGpu(), "its shaders did not build";
  }
  const UINT uav = D3D11_BIND_UNORDERED_ACCESS, both = uav | D3D11_BIND_SHADER_RESOURCE;
  const UINT raw = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, ind = raw | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
  const DXGI_FORMAT U = DXGI_FORMAT_R32_UINT, R = DXGI_FORMAT_R32_TYPELESS;
  const UINT nSlots = static_cast<UINT>(bbpk::kSlots);
  const std::vector<uint32_t> zero(kBuckets);
  std::vector<uint32_t> slots(static_cast<size_t>(nSlots) * kSlotConst * 4);
  for (UINT i = 0; i < nSlots; ++i) slots[static_cast<size_t>(i) * kSlotConst * 4] = i * 5;
  ok = MakeBuf(d, kBuckets * 4, both, 0, 0, &g.off, zero.data()) && ViewU(d, g.off, U, kBuckets, &g.uOff) && ViewS(d, g.off, U, kBuckets, &g.sOff) &&
       MakeBuf(d, kBuckets * 4, both, 0, 0, &g.cnt, zero.data()) && ViewU(d, g.cnt, U, kBuckets, &g.uCnt) && ViewS(d, g.cnt, U, kBuckets, &g.sCnt) &&
       MakeBuf(d, 20, uav, ind, 0, &g.args, zero.data()) && ViewU(d, g.args, R, 5, &g.uArgs) &&
       MakeBuf(d, 36, both, ind, 0, &g.disp, zero.data()) && ViewU(d, g.disp, R, 9, &g.uDisp) && ViewS(d, g.disp, R, 9, &g.sDisp) &&
       MakeBuf(d, 16, uav, raw, 0, &g.stats, zero.data()) && ViewU(d, g.stats, R, 4, &g.uStats) && MakeBuf(d, 16, 0, 0, 0, &g.statSt, nullptr, D3D11_USAGE_STAGING) &&
       MakeBuf(d, 16, uav, 0, 0, &g.bad, zero.data()) && ViewU(d, g.bad, U, 4, &g.uBad[0]) && ViewU(d, g.bad, U, 1, &g.uBad[1], 1) && ViewU(d, g.bad, U, 1, &g.uBad[2], 2) &&
       MakeBuf(d, 32, 0, 0, 0, &g.badSt, nullptr, D3D11_USAGE_STAGING) &&
       MakeBuf(d, static_cast<UINT>(slots.size() * 4), D3D11_BIND_CONSTANT_BUFFER, 0, 0, &g.slots, slots.data(), D3D11_USAGE_IMMUTABLE) &&
       ViewS(d, bbpk::g_argsOut, U, nSlots * 5, &g.sPacked);
  if (!ok || !Room(d, 1)) return ReleaseGpu(), "its buffers could not be created";
  g.d = d;
  g_ready.store(true, std::memory_order_release);
  return nullptr;
}

// Why trees are culled or not, from a window's counts: for the log's "tree cull status" line. Never empty.
std::string LeverStatus(const Acc& a, const char* latch, bool psDepth, int proven, int given) {
  const auto why = [&](int r) { return a.v[0].why[r] + a.v[1].why[r]; };
  if (latch) return std::string("OFF for this session: ") + latch;
  if (a.cutFrames) return why(kShader) ? "culling, but some large batches have a vertex shader that the cull does not know" : "culling";
  if (why(kShader)) return psDepth ? "NOT CULLING: a tree pixel shader of DCS writes depth" : "NOT CULLING: the packing draws with a vertex shader that the cull does not know";
  if (why(kBadState)) return "NOT CULLING: DCS draws the trees in a state that the cull does not expect";
  if (why(kOk)) {
    if (a.closed >= a.treeFrames) return "waiting: the GPU does not limit";
    if (!proven) return given ? "NOT CULLING: no pair of pixel shader and input layout could be proven" : "NOT CULLING YET: no pair of pixel shader and input layout is proven";
    return "NOT CULLING: no batch was culled though a pair is proven";
  }
  if (why(kCards)) return "NOT CULLING: the tree meshes are not the two cards it knows";
  if (a.unsettled) return "NOT CULLING: the packing has not settled which shader DCS draws some trees with, DCS draws those itself";
  if (a.otherPasses && !a.views) return "idle: the views are not told apart (no Quad Views, or its focus as wide as its periphery)";
  return a.treeFrames ? "idle: no batch of trees in view is large enough" : "idle: no packed trees";
}

// The lever's line; "window" and "total" as the observer's.
std::string LeverLine(const Acc& a, const char* what, int mode, double sec, uint64_t dcsFrames, double tscHz) {
  const auto U = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  const double per = a.timedFrames && tscHz > 0 ? 1000.0 / tscHz / static_cast<double>(a.timedFrames) : 0;
  char b[1000];
  snprintf(b, sizeof(b),
           "tree cull lever %s: v=1 mode=%d sec=%.1f dcs_frames=%llu frames=%llu gate_closed=%llu tree_frames=%llu cut_frames=%llu cut_l=%llu cut_r=%llu timed_frames=%llu price_ms=%.5f "
           "cut_ms=%.5f gpu_batches=%llu gpu_refused=%llu trees=%llu kept=%llu dropped_pct=%.2f unknown_shader=%llu state_off=%llu checks_l=%llu checks_r=%llu check_bad=%llu controls=%llu "
           "control_bad=%llu check_unable=%llu",
           what, mode, sec, U(dcsFrames), U(a.frames), U(a.closed), U(a.treeFrames), U(a.cutFrames), U(a.v[0].cut), U(a.v[1].cut), U(a.timedFrames), per > 0 ? a.ticks * per : -1.0,
           per > 0 ? a.cutTicks * per : -1.0, U(a.gpu[0]), U(a.gpu[1]), U(a.gpu[2]), U(a.gpu[3]), a.gpu[2] ? 100.0 - Pct(a.gpu[3], a.gpu[2]) : -1.0, U(a.v[0].why[kShader] + a.v[1].why[kShader]),
           U(a.v[0].why[kBadState] + a.v[1].why[kBadState]), U(a.checks[0]), U(a.checks[1]), U(a.checkBad), U(a.controls[0] + a.controls[1]), U(a.controlBad), U(a.unable));
  return b;
}

}  // namespace tcull
