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
// is assumed about how DCS fills them; the periphery, drawn first, uses the last frame's.
// Drawn stock: no Quad Views (plain stereo), no focus star draw in the last frames, a Star.fx whose text or layout is
// not the expected one, a geometry shader that does not give our stock build's output bit for bit.
//
// Render thread: fixation_depth.h arms the draw entries in each HMD view's pass with the stars and calls DrawPre / DrawPost. Worker: star_size_build.h (compiles, identifies, logs).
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

// The draw in flight (render thread).
struct Saved {
  bool on = false;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11ClassInstance* inst[8] = {};
  UINT ninst = 0;
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  ID3D11ShaderResourceView* srv = nullptr;
};
inline Saved g_saved;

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

inline void DrawPost(ID3D11DeviceContext* c) {
  if (!g_saved.on) return;
  Saved s = g_saved;
  g_saved = Saved{};
  c->GSSetShader(s.gs, s.ninst ? s.inst : nullptr, s.ninst);
  ID3D11DeviceContext1* c1 = nullptr;
  if (s.cb && s.num) c->QueryInterface(IID_PPV_ARGS(&c1));
  if (c1) c1->GSSetConstantBuffers1(kCbSlot, 1, &s.cb, &s.first, &s.num), c1->Release();
  else c->GSSetConstantBuffers(kCbSlot, 1, &s.cb);
  c->GSSetShaderResources(kSrvSlot, 1, &s.srv);
  if (s.gs) s.gs->Release();
  for (UINT i = 0; i < s.ninst; ++i)
    if (s.inst[i]) s.inst[i]->Release();
  if (s.cb) s.cb->Release();
  if (s.srv) s.srv->Release();
}

// Before a draw (call `kind`) of HMD view v in a pass looked at, frame `frame`: DCS's star draw gets our geometry shader.
// quad: the last frame had four HMD views (2 and 3 the focus views).
inline void DrawPre(ID3D11DeviceContext* c, int kind, int v, uint64_t frame, bool quad) {
  if (v < 0 || v > 3 || !quad || !g_ready.load(std::memory_order_acquire)) return;
  const uint32_t kinds = g_kinds.load(std::memory_order_relaxed);
  if (kinds && !(kinds >> kind & 1)) return;
  ID3D11GeometryShader* gs = nullptr;
  Saved s;
  s.ninst = 8;
  c->GSGetShader(&gs, s.inst, &s.ninst);
  if (!gs) return;
  s.gs = gs;
  auto leave = [&] {
    gs->Release();
    for (UINT i = 0; i < s.ninst; ++i)
      if (s.inst[i]) s.inst[i]->Release();
  };
  if (!IsStarGs(gs)) {
    Offer(c, gs, kind);
    return leave();
  }
  if (!kinds) {  // found: this call only, and this pass from here on
    g_kinds.store(1u << kind, std::memory_order_relaxed);
    if (strcmp(g_passNow, kStarPass) != 0) memcpy(g_passAlso, g_passNow, sizeof(g_passAlso));
  }
  ID3D11DeviceContext1* c1 = nullptr;
  c->QueryInterface(IID_PPV_ARGS(&c1));
  if (v == 2 && (!g_refValid || g_refFrame != frame)) {
    // One reference for both eyes: the left focus view's.
    g_refValid = CopyBytes(c, c1, 7, kProjOff, 64, 0) && CopyBytes(c, c1, 0, kGlobOff, 16, 64);
    g_refFrame = frame;
    if (g_refValid) g_refCopies.fetch_add(1, std::memory_order_relaxed);
  }
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  c->RSGetViewports(&nvp, &vp);
  if (!g_refValid || frame - g_refFrame > 2 || !nvp || vp.Width < 1 || vp.Height < 1) {
    g_noRef.fetch_add(1, std::memory_order_relaxed);
    if (c1) c1->Release();
    return leave();
  }
  const StarCb want{{vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height}, {kMinHalfPx}};
  if (memcmp(&want, &g_cbNow[v], sizeof(want)) != 0) {
    c->UpdateSubresource(g_obj.cb[v], 0, nullptr, &want, 0, 0);
    g_cbNow[v] = want;
  }
  s.cb = GsCb(c, c1, kCbSlot, &s.first, &s.num);
  c->GSGetShaderResources(kSrvSlot, 1, &s.srv);
  if (c1) c1->Release();
  s.on = true;
  g_saved = s;
  c->GSSetShader(g_obj.gs, nullptr, 0);
  c->GSSetConstantBuffers(kCbSlot, 1, &g_obj.cb[v]);
  c->GSSetShaderResources(kSrvSlot, 1, &g_obj.refSrv);
  g_swapped[v].fetch_add(1, std::memory_order_relaxed);
}
// A fault stops the option for the session: DCS's state back for the draw about to run.
inline void DrawPreSeh(ID3D11DeviceContext* c, int kind, int v, uint64_t frame, bool quad) {
  __try {
    DrawPre(c, kind, v, frame, quad);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
}
inline void DrawPostSeh(ID3D11DeviceContext* c) {
  __try {
    DrawPost(c);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
}
inline void NoteDevice(ID3D11Device* d) {
  if (!d || g_devSeen.load(std::memory_order_relaxed)) return;
  d->AddRef();
  g_devSeen.store(d, std::memory_order_release);
}
// star_size_build.h's identity job: its command list and read-back, at a pass begin with no arm of ours in the table.
inline void (*g_jobStep)(ID3D11DeviceContext* c) = nullptr;

}  // namespace starsz
