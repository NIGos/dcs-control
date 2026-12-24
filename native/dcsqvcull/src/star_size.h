// [Color] StarSize (default 0, live): DCS's stars drawn by angle instead of by pixels, one formula for every HMD view.
//
// DCS (Bazar\shaders\Star.fx, gsStar) makes each star a sprite of k x pixelSize either way in clip space, k from the
// star's magnitude. pixelSize is 1 / the current target's size (SpaceRenderer.dll, StarMaterial::draw), so the sprite is
// k pixels wide whatever the view shows. With Quad Views a periphery pixel is several focus pixels wide: the same star is
// that much wider there and gives that ratio squared more light, which bloom and the glare then spread.
//
// Here the geometry shader is replaced for the star draws by DCS's own source with one call added (PatchStarSource):
//   half angle  = k / 2 x the focus view's angle per pixel (on its axis), the same for every view and both eyes;
//   on the view's plane it is a length: x sec^1.5 of the star's angle from the axis (radially sec^2, tangentially sec:
//                 their geometric mean, so the area is exact and the outline is off by sqrt(sec) at most), x its gProj;
//   drawn size  = that, but kMinHalfPx pixels at least;
//   brightness  = DCS's x sqrt(wanted / drawn), each the area under the SQUARE of DCS's disc profile, the drawn one summed
//                 over the pixel centres the sprite really covers, so a small star gives the same light wherever it falls.
//                 The square: DCS's tone curve goes with about the square of the light in the dark (its toe; the lamps'
//                 flight of 2026-12-24, view_fix.h). A star spread over more pixels at the same scene light would show
//                 3 to 50 % of the focus's light on the screen; the squares keep the light on the SCREEN.
// The star draw is found by what it is: a point list with a geometry shader that gives gsStar's output (star_size_build.h), by
// any draw call. DCS 2.9.34 draws the stars with DrawIndexed (41,475 points of 20 bytes, 16 bit indices) in each view's
// TransparentDecalPass; looking at Draw only was why the first flight found none. Until it is found, one frame in 16 the other
// passes of the HMD views are looked at too, and the pass it is in is kept. Not found: the log names every geometry shader draw seen.
// The focus view's numbers are copied on the GPU at its own star draw (bytes of DCS's constant buffers), so nothing
// is assumed about how DCS fills them; every view uses the last frame's.
//
// The swap is made where DCS sets the shader (GSSetShader), not at the draw, and stays until DCS sets another one or the pass ends. Flight
// 20261224-0835: DCS makes two star draws a view, and one of the left periphery's went past our draw hook for minutes (d3d11 submits inside
// a state call and rewrites its draw entries, fixation_depth.h TogglePoint): the left eye's stars were 4.15 times the focus's light, the
// right's 1.75. GSSetShader is not an entry d3d11 rewrites, and with our shader bound a draw past the hook is drawn by angle all the same.
// Ours or DCS's is decided once a frame, for all four views. If the two eyes still differ (Judge), all views go back to DCS's stars.
// Drawn stock: no Quad Views (plain stereo), no focus star draw in the last frames, a Star.fx whose text or layout is
// not the expected one, a geometry shader that does not give our stock build's output bit for bit.
//
// Render thread: fixation_depth.h arms the draw entries and the geometry stage's setters in each HMD view's pass with the stars and calls BeginPass / SetGs / KeepSlots / DrawPre / EndPass. Worker: star_size_build.h (compiles, identifies, logs).
#pragma once

#include <d3d11_1.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace starsz {

// ===========================================================================
// Pure parts
// ===========================================================================
// The smallest half size drawn, pixels. Measured on WARP over sub-pixel positions (test/star_size_test.h): DCS's profile
// at 1 px moves between 1 and 4 lit pixels (the brightest one x 4), at 1.5 px the brightest pixel stays within 10 %.
constexpr float kMinHalfPx = 1.5f;
constexpr UINT kCbSlot = 13, kSrvSlot = 20;     // our slots of the geometry stage (DCS's go back after the draw)
constexpr UINT kProjOff = 256, kGlobOff = 128;  // gProj in cPerView (b7); the 16 bytes with pixelSize in $Globals (b0)
constexpr UINT kPixelSizeOff = 132;
constexpr UINT kRefBytes = 80;

constexpr char kStarFn[] = R"(
Buffer<float4> qvStarRef : register(t20);
cbuffer cbQvStar : register(b13) { float4 qvStarVp; float4 qvStarPar; };
void QvStarSize(float4 clip, inout float2 halfNdc, inout float light)
{
	float4 r0 = qvStarRef[0], r1 = qvStarRef[1], r4 = qvStarRef[4];
	float2 pf = float2(r0.x, r1.y);
	float2 p = float2(gProj[0][0], gProj[1][1]);
	float w = gProj[2][3];
	bool ok = abs(pf.x) > 0.05 && abs(pf.x) < 100 && abs(pf.y) > 0.05 && abs(pf.y) < 100 && r4.y > 0 && r4.y < 0.1 &&
		r4.z > 0 && r4.z < 0.1 && abs(p.x) > 0.05 && abs(p.x) < 100 && abs(p.y) > 0.05 && abs(p.y) < 100 &&
		abs(w) > 1e-6 && pixelSize.x > 0 && qvStarVp.z > 0 && qvStarVp.w > 0;
	if (ok)
	{
		float unit = sqrt(r4.y * r4.z / abs(pf.x * pf.y));
		float2 t = (clip.xy - gProj[2].xy / w) / p;
		float sec2 = 1 + dot(t, t);
		float tanHalf = halfNdc.x / pixelSize.x * unit * sqrt(sec2 * sqrt(sec2));
		float2 want = tanHalf * abs(p) * 0.5 * qvStarVp.zw;
		float2 h = max(want, qvStarPar.x);
		float2 c = qvStarVp.xy + float2(0.5 + 0.5 * clip.x, 0.5 - 0.5 * clip.y) * qvStarVp.zw;
		float drawn = 1.0471976 * h.x * h.y;
		if (max(h.x, h.y) < 4)
		{
			float s = 0;
			int2 a = (int2)floor(c - h), b = (int2)floor(c + h);
			[loop] for (int y = a.y; y <= b.y; ++y)
				[loop] for (int x = a.x; x <= b.x; ++x)
				{
					float2 d = (float2(x, y) + 0.5 - c) / h;
					float g = saturate(1 - dot(d, d));
					s += g * g;
				}
			drawn = max(s, 0.25);
		}
		light *= sqrt(1.0471976 * want.x * want.y / drawn);
		halfNdc = h * 2 / qvStarVp.zw;
	}
}

)";
constexpr char kStarCall[] = "QvStarSize(screenPos, sizeClamped, brightness);";

inline std::string Trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Star.fx with kStarFn before gsStar and kStarCall after its brightness line. Refused unless every line the formula
// rests on is there exactly once and in order; the numbers (sizes, brightness) may differ (texture mods change them).
inline bool PatchStarSource(const std::string& src, std::string* out, std::string* why) {
  std::vector<std::string> lines;
  for (size_t p = 0; p < src.size();) {
    size_t e = src.find('\n', p);
    e = e == std::string::npos ? src.size() : e + 1;
    lines.push_back(src.substr(p, e - p));
    p = e;
  }
  struct Want {
    const char* text;
    bool whole;  // the whole line, or its beginning
    int at = -1;
  };
  Want w[] = {{"float2 pixelSize;", true},
              {"[maxvertexcount(4)]", true},
              {"void gsStar(point ", false},
              {"float4 screenPos = mul(worldPos, gViewProj);  screenPos /= screenPos.w;", true},
              {"float2 sizeReal = pixelSize * lerp(sizeMin, sizeMax, magnitude*magnitude);", true},
              {"float2 sizeClamped = max(sizeReal, pixelSize * starSizeMinPx);", true},
              {"float brightness = starBrightnessMin + (starBrightnessMax-starBrightnessMin) * magnitude * magnitude * "
               "min(sizeReal.x / sizeClamped.x, 1.0);",
               true},
              {"vPosition.xy += vertexOffset[ii] * sizeClamped;", false},
              {"vTexCoord = vertexOffset[ii];", false},
              {"float4 psStar(psInput v): SV_TARGET0", true},
              {"float g = saturate(1 - dot(v.vTexCoord.xy, v.vTexCoord.xy));", true}};
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    std::string t = Trim(lines[i]);
    for (const char* v : {"o.", "o2."})  // the vertex's name, o in DCS's file, o2 in ATMOSX's
      if (t.compare(0, strlen(v), v) == 0) {
        t = t.substr(strlen(v));
        break;
      }
    for (Want& x : w) {
      if (x.whole ? t != x.text : t.compare(0, strlen(x.text), x.text) != 0) continue;
      if (x.at >= 0) {
        if (why) *why = std::string("twice: ") + x.text;
        return false;
      }
      x.at = i;
    }
  }
  int last = -1;
  for (const Want& x : w) {
    if (x.at <= last) {
      if (why) *why = std::string(x.at < 0 ? "not found: " : "out of order: ") + x.text;
      return false;
    }
    last = x.at;
  }
  if (w[2].at != w[1].at + 1) {
    if (why) *why = "gsStar's attribute is not on the line before it";
    return false;
  }
  std::string o;
  o.reserve(src.size() + sizeof(kStarFn) + 100);
  for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
    if (i == w[1].at) o += kStarFn;
    o += lines[i];
    if (i == w[6].at) {
      if (o.back() != '\n') o += '\n';
      o += std::string("\t") + kStarCall + "\n";
    }
  }
  *out = std::move(o);
  return true;
}

// ===========================================================================
// D3D part, render thread
// ===========================================================================
struct StarCb {
  float vp[4];
  float par[4];
};
static_assert(sizeof(StarCb) == 32, "cbQvStar layout");

// Made by the worker before g_ready, released after the hooks are out.
struct Objects {
  ID3D11Device* dev = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Buffer* ref = nullptr;
  ID3D11ShaderResourceView* refSrv = nullptr;
  ID3D11Buffer* cb[4] = {};
  UINT globalsBytes = 0;  // DCS's $Globals for this effect
  void Release() {
    auto drop = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    drop(gs), drop(refSrv), drop(ref), drop(dev);
    for (auto*& b : cb) drop(b);
  }
  bool Make(ID3D11Device* d, const std::vector<uint8_t>& code, UINT globals) {
    d->AddRef();
    dev = d;
    globalsBytes = globals;
    D3D11_BUFFER_DESC bd{kRefBytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
    const float zero[kRefBytes / 4] = {};
    const D3D11_SUBRESOURCE_DATA z{zero};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_SRV_DIMENSION_BUFFER};
    sd.Buffer.NumElements = kRefBytes / 16;
    bool ok = SUCCEEDED(d->CreateGeometryShader(code.data(), code.size(), nullptr, &gs)) &&
              SUCCEEDED(d->CreateBuffer(&bd, &z, &ref)) && SUCCEEDED(d->CreateShaderResourceView(ref, &sd, &refSrv));
    const D3D11_BUFFER_DESC cd{sizeof(StarCb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    for (auto*& b : cb) ok = ok && SUCCEEDED(d->CreateBuffer(&cd, &z, &b));
    if (!ok) Release();
    return ok;
  }
};
inline Objects g_obj;
inline std::atomic<bool> g_want{false};     // [Color] StarSize
inline std::atomic<bool> g_ready{false};    // g_obj made
inline std::atomic<bool> g_fault{false};
inline std::atomic<bool> g_refused{false};  // a D3D wrapper: no draw arm (as the DLSS masks)
inline std::atomic<ID3D11Device*> g_devSeen{nullptr};  // DCS's device (AddRef'd), for the worker
inline bool Wanted() { return g_want.load(std::memory_order_relaxed) && !g_fault.load(std::memory_order_relaxed); }

// DCS's geometry shaders taken as gsStar (the worker appends, then publishes the count), and the ones waiting.
constexpr int kMaxIdent = 8, kMaxSeen = 16;
inline ID3D11GeometryShader* g_ident[kMaxIdent] = {};  // AddRef'd
inline std::atomic<int> g_nIdent{0};
inline std::mutex g_candMu;
inline std::vector<ID3D11GeometryShader*> g_cands;  // AddRef'd, render thread -> worker
inline ID3D11GeometryShader* g_seen[kMaxSeen] = {};  // render thread: offered once each, AddRef'd (no address reuse)
inline int g_nSeen = 0;

// Where to look (fixation_depth.h StarBoundary). Render thread but for g_search.
constexpr char kStarPass[] = "TransparentDecalPass";
constexpr uint64_t kSearchEvery = 16;       // frames
inline std::atomic<bool> g_search{false};   // worker: not found so far, look in the other passes too
inline char g_passNow[40] = {};             // the open pass
inline char g_passAlso[40] = {};            // the pass a star draw was found in, when it is another one
inline std::atomic<uint32_t> g_kinds{0};    // the draw calls the star draws came by (bits); 0: none seen yet, look at every call
// The geometry shader draws seen before the stars were found, for the log. Under g_candMu.
struct GsNote {
  char pass[40];
  int kind;
  int topo;
  UINT b0;  // bytes of the geometry stage's buffer 0
  uint64_t n;
};
constexpr int kMaxNotes = 16;
inline GsNote g_notes[kMaxNotes] = {};
inline int g_nNotes = 0;
inline std::atomic<uint64_t> g_passesLooked{0};

inline std::atomic<uint64_t> g_swapped[4] = {}, g_noRef{0}, g_noArm{0}, g_refCopies{0};

inline uint64_t g_refFrame = 0;  // render thread: the frame of the last copy of the focus view's numbers
inline bool g_refValid = false;
inline StarCb g_cbNow[4] = {};   // what each view's constant buffer holds

// DCS's star shader and what it had in our two slots, while ours are bound in their place (render thread).
struct Held {
  bool on = false;
  int view = -1;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11ClassInstance* inst[8] = {};
  UINT ninst = 0;
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  ID3D11ShaderResourceView* srv = nullptr;
};
inline Held g_held;
inline ID3D11GeometryShader* g_lastStar = nullptr;  // DCS's shader ours last stood for (one of g_ident: alive)
inline bool g_busy = false;                         // our own state calls, which pass our hooks too

// One frame's star passes, per HMD view.
struct Tally {
  uint64_t frame = ~0ull;
  bool on = false;       // this frame's stars are drawn by angle, in every view
  bool points = true;    // GSSetShader was ours in every pass
  bool star[4] = {};     // DCS set (or had set) its star shader: ours stood for it, or would have
  uint32_t drawn[4] = {};  // star draws our draw hook saw
};
inline Tally g_tally;
constexpr uint64_t kRefFrames = 30;  // the oldest copy of the focus view's numbers used, frames
// The eyes must match. A frame in which they do not adds 8, one in which they do takes 1 off; at 24 every view goes back to DCS's stars until
// they matched for EvenNet::len frames in a row (doubled each time, so a fault that comes back does not blink).
constexpr int kUnevenAdd = 8, kUnevenStop = 24, kHoldFrames = 90, kHoldMost = 5760;
struct EvenNet {  // also the sun's glare (view_fix.h)
  int sum = 0, run = 0, len = kHoldFrames;  // render thread
  std::atomic<bool> hold{false};
  std::atomic<uint64_t> uneven{0}, holds{0};
  void Frame(bool differs) {
    if (differs) uneven.fetch_add(1, std::memory_order_relaxed);
    if (hold.load(std::memory_order_relaxed)) {
      run = differs ? 0 : run + 1;
      if (run < len) return;
      len = len * 2 < kHoldMost ? len * 2 : kHoldMost;
      hold.store(false, std::memory_order_relaxed);
      return;
    }
    sum = differs ? sum + kUnevenAdd : (sum ? sum - 1 : 0);
    if (sum < kUnevenStop) return;
    sum = run = 0;
    hold.store(true, std::memory_order_relaxed);
    holds.fetch_add(1, std::memory_order_relaxed);
  }
  void Reset() { hold = false, sum = run = 0, len = kHoldFrames; }
};
inline EvenNet g_net;
inline std::atomic<uint64_t> g_past[4] = {}, g_passes[4] = {};

// A constant buffer of the geometry stage and the byte its first constant is at (D3D11.1 offsets).
inline ID3D11Buffer* GsCb(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, UINT slot, UINT* first, UINT* num) {
  ID3D11Buffer* b = nullptr;
  *first = *num = 0;
  if (c1) c1->GSGetConstantBuffers1(slot, 1, &b, first, num);
  else c->GSGetConstantBuffers(slot, 1, &b);
  return b;
}
inline bool CopyBytes(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, UINT slot, UINT off, UINT bytes, UINT to) {
  UINT first, num;
  ID3D11Buffer* b = GsCb(c, c1, slot, &first, &num);
  if (!b) return false;
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  const UINT at = first * 16 + off;
  const bool ok = d.ByteWidth >= at + bytes;
  if (ok) {
    const D3D11_BOX box{at, 0, 0, at + bytes, 1, 1};
    c->CopySubresourceRegion(g_obj.ref, 0, to, 0, 0, b, 0, &box);
  }
  b->Release();
  return ok;
}

inline bool IsStarGs(ID3D11GeometryShader* gs) {
  const int n = g_nIdent.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_ident[i] == gs) return true;
  return false;
}
inline void Note(int kind, int topo, UINT b0) {
  std::lock_guard<std::mutex> lock(g_candMu);
  for (int i = 0; i < g_nNotes; ++i) {
    GsNote& x = g_notes[i];
    if (x.kind == kind && x.topo == topo && x.b0 == b0 && strcmp(x.pass, g_passNow) == 0) return void(++x.n);
  }
  if (g_nNotes >= kMaxNotes) return;
  GsNote& x = g_notes[g_nNotes++];
  memcpy(x.pass, g_passNow, sizeof(x.pass));
  x.kind = kind, x.topo = topo, x.b0 = b0, x.n = 1;
}
// A geometry shader not judged yet, drawing points with a $Globals the star effect's fits in: the worker's.
inline void Offer(ID3D11DeviceContext* c, ID3D11GeometryShader* gs, int kind) {
  if (g_nIdent.load(std::memory_order_relaxed)) return;
  D3D11_PRIMITIVE_TOPOLOGY t{};
  c->IAGetPrimitiveTopology(&t);
  ID3D11Buffer* b = nullptr;
  c->GSGetConstantBuffers(0, 1, &b);
  D3D11_BUFFER_DESC d{};
  if (b) b->GetDesc(&d), b->Release();
  Note(kind, static_cast<int>(t), d.ByteWidth);
  if (g_nSeen >= kMaxSeen) return;
  for (int i = 0; i < g_nSeen; ++i)
    if (g_seen[i] == gs) return;
  if (t != D3D11_PRIMITIVE_TOPOLOGY_POINTLIST || d.ByteWidth < g_obj.globalsBytes) return;
  gs->AddRef(), g_seen[g_nSeen++] = gs;
  gs->AddRef();
  std::lock_guard<std::mutex> lock(g_candMu);
  g_cands.push_back(gs);
}

inline void DropHeld() {  // the references only
  Held s = g_held;
  g_held = Held{};
  if (s.gs) s.gs->Release();
  for (UINT i = 0; i < s.ninst; ++i)
    if (s.inst[i]) s.inst[i]->Release();
  if (s.cb) s.cb->Release();
  if (s.srv) s.srv->Release();
}
// This view's constants: where the viewport is.
inline void ViewportNow(ID3D11DeviceContext* c, int v) {
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  c->RSGetViewports(&nvp, &vp);
  if (!nvp) vp = D3D11_VIEWPORT{};  // width 0: the shader leaves DCS's size
  const StarCb want{{vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height}, {kMinHalfPx}};
  if (memcmp(&want, &g_cbNow[v], sizeof(want)) == 0) return;
  c->UpdateSubresource(g_obj.cb[v], 0, nullptr, &want, 0, 0);
  g_cbNow[v] = want;
}
// Our constants and view in our slots; what DCS has put there (again) is kept for it.
inline void KeepSlots(ID3D11DeviceContext* c) {
  Held& h = g_held;
  ID3D11DeviceContext1* c1 = nullptr;
  c->QueryInterface(IID_PPV_ARGS(&c1));
  UINT first, num;
  ID3D11Buffer* cb = GsCb(c, c1, kCbSlot, &first, &num);
  if (c1) c1->Release();
  if (cb != g_obj.cb[h.view]) {
    if (h.cb) h.cb->Release();
    h.cb = cb, h.first = first, h.num = num;
    c->GSSetConstantBuffers(kCbSlot, 1, &g_obj.cb[h.view]);
  } else if (cb) {
    cb->Release();
  }
  ID3D11ShaderResourceView* srv = nullptr;
  c->GSGetShaderResources(kSrvSlot, 1, &srv);
  if (srv != g_obj.refSrv) {
    if (h.srv) h.srv->Release();
    h.srv = srv;
    c->GSSetShaderResources(kSrvSlot, 1, &g_obj.refSrv);
  } else if (srv) {
    srv->Release();
  }
}
// Ours in place of DCS's star shader gs (class instances ci), for view v.
inline void Take(ID3D11DeviceContext* c, ID3D11GeometryShader* gs, ID3D11ClassInstance* const* ci, UINT n, int v) {
  Held& h = g_held;
  gs->AddRef();
  if (h.gs) h.gs->Release();
  for (UINT i = 0; i < h.ninst; ++i)
    if (h.inst[i]) h.inst[i]->Release();
  h.gs = g_lastStar = gs;
  h.ninst = ci ? (n < 8 ? n : 8) : 0;
  for (UINT i = 0; i < h.ninst; ++i)
    if ((h.inst[i] = ci[i]) != nullptr) h.inst[i]->AddRef();
  h.view = v, h.on = true;
  c->GSSetShader(g_obj.gs, nullptr, 0);
  ViewportNow(c, v);
  KeepSlots(c);
}
// Out again: DCS's own back wherever ours is still bound. shader: false when DCS is setting its next one.
inline void GiveBack(ID3D11DeviceContext* c, bool shader) {
  if (!g_held.on) return;
  Held& h = g_held;
  h.on = false;
  if (shader) {
    ID3D11GeometryShader* now = nullptr;
    c->GSGetShader(&now, nullptr, nullptr);
    if (now == g_obj.gs) c->GSSetShader(h.gs, h.ninst ? h.inst : nullptr, h.ninst);
    if (now) now->Release();
  }
  ID3D11DeviceContext1* c1 = nullptr;
  c->QueryInterface(IID_PPV_ARGS(&c1));
  UINT first, num;
  ID3D11Buffer* cb = GsCb(c, c1, kCbSlot, &first, &num);
  if (cb == g_obj.cb[h.view]) {
    if (c1 && h.cb && h.num) c1->GSSetConstantBuffers1(kCbSlot, 1, &h.cb, &h.first, &h.num);
    else c->GSSetConstantBuffers(kCbSlot, 1, &h.cb);
  }
  if (cb) cb->Release();
  if (c1) c1->Release();
  ID3D11ShaderResourceView* srv = nullptr;
  c->GSGetShaderResources(kSrvSlot, 1, &srv);
  if (srv == g_obj.refSrv) c->GSSetShaderResources(kSrvSlot, 1, &h.srv);
  if (srv) srv->Release();
  DropHeld();
}
inline bool FrameOn(uint64_t frame) { return g_tally.on && g_tally.frame == frame && !g_fault.load(std::memory_order_relaxed); }

// The last frame's passes: did both eyes get the same?
inline void Judge() {
  const Tally& t = g_tally;
  if (t.frame == ~0ull || (!t.on && !g_net.hold.load(std::memory_order_relaxed))) return;
  uint32_t most = 0;
  for (uint32_t n : t.drawn) most = n > most ? n : most;
  bool uneven = false;
  for (int v = 0; v < 4; v += 2) uneven = uneven || t.star[v] != t.star[v + 1] || (!t.points && t.drawn[v] != t.drawn[v + 1]);
  if (t.on)
    for (int v = 0; v < 4; ++v) g_past[v].fetch_add(most - t.drawn[v], std::memory_order_relaxed);
  g_net.Frame(uneven);
}
// A star pass of HMD view v opens, whether or not our entries could go in (armed). points: GSSetShader is ours in it.
inline void BeginPass(ID3D11DeviceContext* c, int v, uint64_t frame, bool armed, bool points) {
  if (g_tally.frame != frame) {
    Judge();
    g_tally = Tally{};
    g_tally.frame = frame;
    // Decided at the first view, for the whole frame.
    g_tally.on = v == 0 && armed && Wanted() && g_nIdent.load(std::memory_order_acquire) && g_refValid && frame - g_refFrame <= kRefFrames &&
                 !g_net.hold.load(std::memory_order_relaxed);
  }
  if (!armed) return;
  g_passes[v].fetch_add(1, std::memory_order_relaxed);
  g_tally.points = g_tally.points && points;
  if (!g_nIdent.load(std::memory_order_acquire)) return;
  ID3D11GeometryShader* gs = nullptr;  // bound from before: DCS need not set it again
  ID3D11ClassInstance* ci[8] = {};
  UINT n = 8;
  c->GSGetShader(&gs, ci, &n);
  if (gs && IsStarGs(gs)) {
    g_tally.star[v] = true;
    if (FrameOn(frame)) Take(c, gs, ci, n, v);
  }
  if (gs) gs->Release();
  for (UINT i = 0; i < n && i < 8; ++i)
    if (ci[i]) ci[i]->Release();
}
// DCS sets a geometry shader in view v's star pass. True: ours is bound for it, nothing to forward. False: forward gs.
inline bool SetGs(ID3D11DeviceContext* c, ID3D11GeometryShader*& gs, ID3D11ClassInstance* const* ci, UINT n, int v, uint64_t frame) {
  if (gs && gs == g_obj.gs && g_lastStar) gs = g_lastStar;  // read while ours was bound, put back now
  if (!gs || !IsStarGs(gs)) {
    GiveBack(c, false);
    return false;
  }
  g_tally.star[v] = true;
  if (!FrameOn(frame)) return false;
  Take(c, gs, ci, n, v);
  return true;
}

// Before a draw (call `kind`) of HMD view v in a pass looked at, frame `frame`. The shader is ours already where it should be: the draw is
// counted, and the focus view's numbers are copied. Until the star draw is known this finds it.
inline void DrawPre(ID3D11DeviceContext* c, int kind, int v, uint64_t frame) {
  if (v < 0 || v > 3 || !g_ready.load(std::memory_order_acquire)) return;
  const uint32_t kinds = g_kinds.load(std::memory_order_relaxed);
  if (!g_held.on && kinds && !(kinds >> kind & 1)) return;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11ClassInstance* ci[8] = {};
  UINT n = 8;
  c->GSGetShader(&gs, ci, &n);
  if (g_held.on && gs != g_obj.gs) GiveBack(c, false);  // DCS's state was cleared or restored by another way
  const auto leave = [&] {
    if (gs) gs->Release();
    for (UINT i = 0; i < n && i < 8; ++i)
      if (ci[i]) ci[i]->Release();
  };
  if (!gs) return;
  if (!g_held.on) {
    if (!IsStarGs(gs)) {
      Offer(c, gs, kind);
      return leave();
    }
    g_tally.star[v] = true;
    if (FrameOn(frame)) Take(c, gs, ci, n, v);
  } else {
    KeepSlots(c);
  }
  if (!kinds) {  // found: this call only, and this pass from here on
    g_kinds.store(1u << kind, std::memory_order_relaxed);
    if (strcmp(g_passNow, kStarPass) != 0) memcpy(g_passAlso, g_passNow, sizeof(g_passAlso));
  }
  ++g_tally.drawn[v];
  if (v >= 2 && (!g_refValid || g_refFrame != frame)) {
    // One reference for both eyes: the left focus view's; the right's when none of the left's draws was seen.
    ID3D11DeviceContext1* c1 = nullptr;
    c->QueryInterface(IID_PPV_ARGS(&c1));
    g_refValid = CopyBytes(c, c1, 7, kProjOff, 64, 0) && CopyBytes(c, c1, 0, kGlobOff, 16, 64);
    g_refFrame = frame;
    if (g_refValid) g_refCopies.fetch_add(1, std::memory_order_relaxed);
    if (c1) c1->Release();
  }
  if (g_held.on) g_swapped[v].fetch_add(1, std::memory_order_relaxed);
  else if (!g_net.hold.load(std::memory_order_relaxed)) g_noRef.fetch_add(1, std::memory_order_relaxed);
  leave();
}
// A fault stops the option for the session; the pass end puts DCS's state back.
template <class F>
inline void Guarded(const F& f) {
  if (g_busy) return;  // our own calls
  g_busy = true;
  __try {
    f();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
  g_busy = false;
}
inline void NoteDevice(ID3D11Device* d) {
  if (!d || g_devSeen.load(std::memory_order_relaxed)) return;
  d->AddRef();
  g_devSeen.store(d, std::memory_order_release);
}
// star_size_build.h's identity job: its command list and read-back, at a pass begin with no arm of ours in the table.
inline void (*g_jobStep)(ID3D11DeviceContext* c) = nullptr;

}  // namespace starsz
