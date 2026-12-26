// The lever of the distant trees' compute cull (tree_cull.h, [D3D] TreeCull=2, 3). Through vb_spread.h's real draw hook with the
// packing on: a synthetic forest in DCS's layout (its own records, lists, constants and card motion), drawn behind a wall, in the four
// Quad Views passes. Every target, the depth and the stencil must equal the packed draw's bit for bit, and DCS's
// state must be back after every draw; then everything the lever must notice is planted. On WARP with 6,000 trees
// (QV_TCULL_ONLY=1) and, with QV_TCULL_GPU=1, on the PC's GPU with 325,000.
// QV_TCULL_REAL=TREES.tcr;TREE_VS.dxbc;TREE_PS.dxbc[;TERRAIN.ccr;SURF_VS.dxbc]: the trees, cameras and shaders of a recorded DCS frame instead (made by
// tools/compute_cull_bench/make_trees.py from the installed game; DCS's data, never in the repository), on the GPU; _WARP=1: on WARP.
// With QV_TCULL_PRICE=1 only its price and gain, under the exclusive quiet lock.
#pragma once

#include <set>
#include <filesystem>
#include <regex>
#include <sstream>

namespace tculltest {

const char kForestVs[] = R"(
cbuffer C0 : register(b0) { uint4 c0[33]; };
cbuffer C10 : register(b10) { float4 c10[10]; };
cbuffer C11 : register(b11) { float4 c11[45]; };
struct Inst { uint4 a, b, c, d; };
StructuredBuffer<Inst> inst : register(t4);
Buffer<uint> ids : register(t5);
Buffer<uint> offs : register(t6);
Buffer<uint> cnts : register(t7);
struct VI { uint vid : SV_VertexID; uint iid : SV_InstanceID; float3 p : TEXCOORD0; float3 n : TEXCOORD1; int f : TEXCOORD2;
            float2 uv : TEXCOORD3; float4 pv : TEXCOORD4; float t : TEXCOORD5; float3 tg : TEXCOORD6; int id : TEXCOORD7; };
struct VO { float4 pos : SV_Position; float4 uv : U; nointerpolation uint h : H; };
VO main(VI i) {
  VO o;
  uint b = c0[31].z, key = ids[offs[b] + i.iid];
  Inst t = inst[key];
  float3 P = asfloat(uint3(t.a.zw, t.b.x)), ax = asfloat(t.b.yzw), az = asfloat(t.c.xyz), d = P - c10[9].xyz, w;
  float lx = length(ax), lz = length(az), fw = asfloat(t.d.x), f = fw < 0 || (t.d.w >> 31) ? abs(fw) : 1;
  float3 up = normalize(cross(az, ax)) * lx;
  if (asuint(c11[44].x) == 1) d = P - c11[38].xyz;
  float side = abs(d.y) / length(d);
  if (i.t == 4) {
    float2 h = normalize(d.xz), s = lerp(i.pv.xz, i.p.xy, saturate(1.2 - side)) * max(lx, lz);
    w = float3(h.y * s.x + h.x * s.y, i.p.z * lx, h.y * s.y - h.x * s.x);
  } else {
    float k = min(1, pow(side + .3, 8));
    w = ax * lerp(i.pv.x, i.p.x, k) + up * i.p.y + az * lerp(i.pv.z, i.p.z, k);
  }
  w = w * f + P;
  o.pos = float4(dot(c11[20].xyz, w) + c11[20].w, dot(c11[21].xyz, w) + c11[21].w, dot(c11[22].xyz, w) + c11[22].w, dot(c11[23].xyz, w) + c11[23].w);
  o.uv = float4(i.uv, i.n.xy + i.tg.xy * .25 + i.id * 1e-6 + i.f * 1e-3);
  o.h = key * 2654435761u ^ t.a.y;
  if (i.iid >= cnts[b]) o.pos = 0;
  return o;
})";
// The same tree as speedtree4.1 moves it (DCS's own shaders are in Small below): its own rows, pull and slots.
std::string Forest41() {
  std::string s = kForestVs;
  const auto put = [&](const char* a, const char* b) {
    for (size_t i = s.find(a); i != std::string::npos; i = s.find(a, i + strlen(b))) s.replace(i, strlen(a), b);
  };
  put("uint4 c0[33]", "uint4 c0[34]"), put("c0[31].z", "c0[32].z"), put("float4 c10[10]", "float4 c10[60]"), put("c10[9]", "c10[8]");
  put("if (asuint(c11[44].x) == 1) d = P - c11[38].xyz;", "if (asuint(c11[44].x)) d = c10[44].xyz;");
  put("s = lerp(i.pv.xz, i.p.xy, saturate(1.2 - side)) * max(lx, lz);", "s = i.p.xy * float2(lx, lz) * min(1, pow(1.7 - side, 8));");
  put("i.p.z * lx,", "i.p.z * lx * min(1, pow(1.7 - side, 8)),");
  put("pow(side + .3, 8)", "pow(side + .3, 1.5)");
  put("ax * lerp(i.pv.x, i.p.x, k) + up * i.p.y + az * lerp(i.pv.z, i.p.z, k)", "(ax * i.p.x + up * i.p.y + az * i.p.z) * k");
  return s;
}
// Every output of DCS's 4.1 shaders in the targets. OUTS: 1 with two colours, 2 with one, 3 with an integer.
const char kAll41Ps[] = R"(
struct VO {
  float4 c0 : COLOR0;
#if OUTS == 1
  float4 c1 : COLOR1;
#endif
  float4 pos : SV_Position; float3 t0 : TEXCOORD0; float t5 : TEXCOORD5; float3 t1 : TEXCOORD1; float t6 : TEXCOORD6;
  float3 t2 : TEXCOORD2; float t7 : TEXCOORD7; float2 t3 : TEXCOORD3; float t4 : TEXCOORD4;
#if OUTS == 3
  nointerpolation int t8 : TEXCOORD8;
#else
  float4 t8 : TEXCOORD8;
#endif
  float4 t9 : TEXCOORD9;
};
struct PO { float4 a : SV_Target0; float4 b : SV_Target1; uint2 c : SV_Target2; };
PO main(VO i) {
  if (((uint)i.pos.x * 7 + (uint)i.pos.y * 13) % 11 < 3) discard;
  PO o;
  float4 s = i.c0;
#if OUTS == 1
  s += i.c1 * 3;
#endif
  o.a = float4(frac(i.t3 * 5), frac(s.x + s.w), 1);
  o.b = float4(i.t0 + i.t1 * 7, i.t4 + i.t5 * 3 + i.t6 * 5 + i.t7 * 7 + s.y);
  o.c = uint2(asuint(dot(i.t2, float3(1, 3, 5)) + dot(i.t9, float4(1, 2, 3, 4)) + s.z), asuint(dot(i.t8, float4(1, 3, 5, 7)) + i.pos.z));
  return o;
})";
const char kForestPs[] = R"(
struct VO { float4 pos : SV_Position; float4 uv : U; nointerpolation uint h : H; };
struct PO { float4 a : SV_Target0; float4 b : SV_Target1; uint2 c : SV_Target2; };
PO main(VO i) {
  if (((uint)i.pos.x * 7 + (uint)i.pos.y * 13 + (i.h >> 7)) % 11 < 3) discard;
  PO o;
  o.a = float4((i.h & 255) / 255.0, frac(i.uv.x * 3), frac(i.uv.y * 5), ((i.h >> 8) & 255) / 255.0);
  o.b = float4(i.uv.zw, i.pos.z * 100, i.pos.x);
  o.c = uint2(i.h, asuint(i.uv.x));
  return o;
})";
const char kWallVs[] = R"(
cbuffer C : register(b13) { float z; };
float4 main(uint v : SV_VertexID) : SV_Position { return float4(v & 1 ? .25 : -1, v & 2 ? .4 : -1, z, 1); })";

std::vector<uint8_t> FileOf(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
// The shaders of a folder the packing can patch, by name.
std::vector<std::vector<uint8_t>> AllOf(const std::string& dir) {
  std::vector<std::string> names;
  for (const auto& e : std::filesystem::directory_iterator(dir)) names.push_back(e.path().string());
  std::sort(names.begin(), names.end());
  std::vector<std::vector<uint8_t>> out;
  for (const std::string& n : names) {
    std::vector<uint8_t> b = FileOf(n), q;
    std::string why;
    if (bbpk::PatchInstanceId(b, 16, q, why)) out.push_back(std::move(b));
  }
  return out;
}
constexpr int kBatches = 3;
// A recorded frame: the two large batches of both periphery eyes, DCS's terrain constants (b11) and tree shaders.
struct Recorded {
  std::vector<uint8_t> vs, ps;
  UINT w = 0, h = 0;
  uint8_t mesh[2][720];
  std::vector<uint8_t> grass;  // QV_TCULL_GRASS: the 720 + 72 bytes of a grass mesh of DCS's in place of both cards, and a wind
  struct View {
    uint32_t n[2];
    float c11[196];
    std::vector<uint32_t> rec;
  } v[2];
  // the terrain in front of them (tools/compute_cull_bench, .ccr): a patch is 36 bytes a vertex and its indices
  struct Patch {
    std::vector<uint8_t> v;
    std::vector<uint32_t> idx;
  };
  struct Draw {
    uint32_t view, patch, next, count;
    float us, cb0[44];
  };
  std::vector<uint8_t> surf;
  std::vector<Patch> patches;
  std::vector<Draw> draws;
  float c10[56];
  bool Terrain(const std::string& file, const std::string& shader) {
    const std::vector<uint8_t> t = FileOf(file);
    surf = FileOf(shader);
    size_t at = 4;
    bool ok = !surf.empty() && t.size() > 24 && !memcmp(t.data(), "CCR", 3);
    const auto take = [&](void* to, size_t n) {
      ok = ok && at + n <= t.size();
      if (ok) memcpy(to, &t[at], n), at += n;
    };
    uint32_t hd[3] = {}, n[2];
    float o[196], skip[196];
    take(hd, 12);
    if (ok && t[3] == '2') take(n, 8);
    for (uint32_t k = 0; ok && k < hd[2]; ++k) take(k ? skip : c10, 224), take(k ? skip : o, 784);
    patches.resize(ok ? hd[0] : 0);
    for (Patch& q : patches) {
      take(n, 8);
      if (!ok || static_cast<uint64_t>(n[0]) * 36 + n[1] * 4ull > t.size()) return false;
      q.v.resize(n[0] * 36ull), q.idx.resize(n[1]);
      take(q.v.data(), q.v.size()), take(q.idx.data(), q.idx.size() * 4);
    }
    std::vector<bool> seen(patches.size());
    for (uint32_t k = 0; ok && k < hd[1]; ++k) {  // each patch once, moved to the trees' origin
      Draw x;
      static_assert(sizeof(x) == 196);
      take(&x, sizeof(x));
      if (!ok || x.patch >= seen.size() || x.next >= seen.size() || seen[x.patch]) continue;
      seen[x.patch] = true;
      for (int a = 0; a < 3; ++a) x.cb0[(7 + a) * 4 + 3] += o[140 + a] - v[0].c11[140 + a];
      draws.push_back(x);
    }
    memcpy(&c10[36], &v[0].c11[152], 12);
    return ok;
  }
  bool Load(const std::string& spec) {
    const size_t a = spec.find(';'), b = spec.find(';', a + 1), e = spec.find(';', b + 1), s = spec.find(';', e + 1);
    if (b == std::string::npos) return false;
    const std::vector<uint8_t> t = FileOf(spec.substr(0, a));
    vs = FileOf(spec.substr(a + 1, b - a - 1)), ps = FileOf(spec.substr(b + 1, e == std::string::npos ? e : e - b - 1));
    size_t at = 4;
    bool ok = !vs.empty() && !ps.empty();
    const auto take = [&](void* to, size_t n) {
      ok = ok && at + n <= t.size();
      if (ok) memcpy(to, &t[at], n), at += n;
    };
    uint32_t hd[3] = {};
    take(hd, 12), take(mesh, sizeof(mesh));
    if (!ok || hd[0] != 2) return false;
    w = hd[1], h = hd[2];
    for (View& x : v) {
      take(x.n, 8), take(x.c11, sizeof(x.c11));
      if (!ok) return false;
      x.rec.resize((static_cast<size_t>(x.n[0]) + x.n[1]) * 16);
      take(x.rec.data(), x.rec.size() * 4);
    }
    return ok && (e == std::string::npos || (s != std::string::npos && Terrain(spec.substr(e + 1, s - e - 1), spec.substr(s + 1))));
  }
};
struct Forest {
  Rig& g;
  const Recorded* real = nullptr;
  UINT W = 300, H = 251, trees = 20000, nb = kBatches;  // trees: the lists' room; the focus views are 120 wider
  float far_ = 1.0f / 900;  // the wall's depth
  VsSlots at{4, 7};         // where the tree shader reads its records, ids, offsets and counts
  int mesh = 0;             // 0: ten vertices; 1: eight, both cards; 2: one card a batch, as speedtree4.1's two draws; 3: the second batch eight, the others ten
  int Of(UINT b) const { return mesh != 3 ? mesh : b == 1 ? 1 : 0; }
  std::vector<uint8_t> dcs;  // one of DCS's 4.1 shaders in place of the test's own
  int outs = 1;              // ... kAll41Ps
  ID3D11Buffer* sib[2] = {};  // the index buffers of the smaller meshes
  UINT Nv(UINT b) const { return !Of(b) ? 10 : Of(b) == 1 ? 8 : b & 1 ? 4 : 6; }
  UINT Ni(UINT b) const { return !Of(b) ? 18 : mesh == 2 && (b & 1) ? 6 : 12; }
  ID3D11Buffer* Ib(UINT b) const { return grassIb ? grassIb : !Of(b) ? g.r.ib : sib[mesh == 2 && (b & 1)]; }
  struct Ground {
    ID3D11ShaderResourceView* v = nullptr;
    ID3D11Buffer* ib = nullptr;
  };
  std::vector<Ground> ground;
  ID3D11VertexShader* surf = nullptr;
  ID3D11Buffer *surf0 = nullptr, *surf10 = nullptr;
  ID3D11DeviceContext1* c1 = nullptr;
  std::vector<uint8_t> blob;
  ID3D11VertexShader *vs = nullptr, *wallVs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11Buffer *vb[kBatches] = {}, *inst[2] = {}, *ids[2] = {}, *offs[2] = {}, *cnts[2] = {}, *args[2] = {}, *wallCb = nullptr, *cb0[kBatches] = {}, *cam[2] = {}, *eye[2] = {}, *big = nullptr, *app = nullptr, *appSt = nullptr;
  ID3D11Buffer* grassIb = nullptr;
  ID3D11ShaderResourceView* srv[2][4] = {};
  std::vector<IUnknown*> also;                 // of the recorded frame's: stand-ins for what else DCS binds
  ID3D11ShaderResourceView *vsT[9] = {}, *psT[5] = {};
  ID3D11SamplerState* smp = nullptr;
  ID3D11Buffer *cb6 = nullptr, *cb7 = nullptr;
  ID3D11UnorderedAccessView* appU = nullptr;
  int nrt = 3;
  UINT slice[6] = {};  // of its texture, each target
  UINT px[6] = {4, 8, 8};  // bytes of a pixel
  ID3D11Texture2D *rt[6] = {}, *rs[6] = {}, *dt[4] = {}, *ds = nullptr;
  ID3D11RenderTargetView* rtv[6] = {};
  ID3D11DepthStencilView* dsv[4] = {};
  uint32_t n[2][kBatches] = {{3000, 2500, 500}, {3000, 2500, 500}};
  bool stateKept = true;
  uint64_t frame = 5000;
  vbsptest::FakePass gb{&vbsptest::g_vt[0], 11, "GBufferPass"};

  Forest(Rig& r, bool large, const Recorded* rec) : g(r), real(rec) {
    if (large) trees = 400000;
    for (auto& k : n)
      if (large) k[0] = 300000, k[1] = 70000;  // over 1024 groups of 256: the scan's larger step
    if (!rec) return;
    W = rec->w, H = rec->h, nb = 2, nrt = 6, trees = 0;
    for (int v = 0; v < 2; ++v) {
      for (int b = 0; b < 2; ++b) n[v][b] = rec->v[v].n[b];
      trees = std::max(trees, 100 + n[v][0] + n[v][1]);
    }
    for (UINT& p : px) p = 4;
  }
  ID3D11Device* Dev() { return g.r.w.d; }
  ID3D11DeviceContext* Ctx() { return g.r.w.c; }
  ID3D11Buffer* Buf(UINT bytes, UINT bind, const void* data, UINT misc = 0, UINT stride = 0, D3D11_USAGE u = D3D11_USAGE_DEFAULT) {
    ID3D11Buffer* b = nullptr;
    MakeBuf(Dev(), bytes, bind, misc, stride, &b, data, u);
    return b;
  }
  UINT Bucket(int b) const { return real ? 19475 + b * 32 : 5 + b * 2; }
  // The lists as DCS has them: one run of ids a bucket.
  void Lists() {
    for (int v = 0; v < 2; ++v) {
      std::vector<uint32_t> o(20000), k(20000), id(trees), rec = real ? std::vector<uint32_t>(static_cast<size_t>(trees) * 16) : Records();
      uint32_t a[15] = {}, next = 100;
      for (UINT b = 0; b < nb; ++b) {
        o[Bucket(b)] = next, k[Bucket(b)] = n[v][b], a[b * 5] = Ni(b), a[b * 5 + 1] = n[v][b];
        for (uint32_t i = 0; i < n[v][b]; ++i, ++next) {
          const uint32_t key = real ? next : static_cast<uint32_t>((next * 7919ull) % trees);  // prime to trees
          id[next] = key;
          if (!real) rec[key * 16] = Bucket(b) | 0x3000000u;  // a record belongs to one bucket
        }
      }
      if (real) memcpy(&rec[100 * 16], real->v[v].rec.data(), real->v[v].rec.size() * 4);
      Ctx()->UpdateSubresource(offs[v], 0, nullptr, o.data(), 0, 0);
      Ctx()->UpdateSubresource(cnts[v], 0, nullptr, k.data(), 0, 0);
      Ctx()->UpdateSubresource(args[v], 0, nullptr, a, 0, 0);
      Ctx()->UpdateSubresource(ids[v], 0, nullptr, id.data(), 0, 0);
      Ctx()->UpdateSubresource(inst[v], 0, nullptr, rec.data(), 0, 0);
    }
  }
  std::vector<uint32_t> Records() const {
    std::vector<uint32_t> w(static_cast<size_t>(trees) * 16);
    std::mt19937 r(77);
    std::uniform_real_distribution<float> u(0, 1);
    for (UINT i = 0; i < trees; ++i) {
      const float s = (trees > 100000 ? 1 : 3) * (4 + 18 * u(r)), z = s * (0.8f + 0.4f * u(r)), yaw = 6.2831f * u(r), tilt = 0.1f * (u(r) - .5f);
      const float f[14] = {0, 0, 9000 * (u(r) - .5f), 60 * u(r), 60 + 9000 * u(r) * u(r), s * std::cos(yaw), s * tilt, s * std::sin(yaw), -z * std::sin(yaw), 0, z * std::cos(yaw), 0,
                           u(r) < .2f ? -(.3f + u(r)) : 1.f, 0};
      memcpy(&w[i * 16], f, sizeof(f));
      w[i * 16 + 1] = i * 31, w[i * 16 + 15] = i % 50 == 0 ? 0x80000000u : 0;
    }
    return w;
  }
  // A camera elsewhere: moved, its image shifted and scaled (as tools/compute_cull_bench does). Step 0: the recorded one.
  struct Moved {
    float by[3] = {}, x = 0, y = 0, zoom = 1;
  } mv;
  void Step(int k) {
    mv = Moved{};
    if (k > 0 && k <= 24) {  // a fast, turning flight: 6 m and about a degree a frame
      mv.by[0] = 2.f * k, mv.by[1] = .5f * k, mv.by[2] = 5.5f * k, mv.x = .03f * k, mv.y = -.01f * k;
    } else if (k > 24) {  // anywhere
      std::mt19937 r(k);
      const auto u = [&](float a, float b) { return a + (b - a) * static_cast<float>(r() % 100001) / 100000.f; };
      mv.by[0] = u(-3000, 3000), mv.by[1] = u(-60, 900), mv.by[2] = u(-3000, 3000), mv.x = u(-.65f, .65f), mv.y = u(-.65f, .65f), mv.zoom = u(.5f, 3);
    }
    Camera(false);
  }
  void Move(float (*m)[4], float (*e)[4]) const {
    for (int i = 20; i < 24; ++i)
      for (int q = 0; q < 3; ++q) m[i][3] -= m[i][q] * mv.by[q];
    for (int q = 0; q < 4; ++q) m[20][q] = m[20][q] * mv.zoom + mv.x * m[23][q], m[21][q] = m[21][q] * mv.zoom + mv.y * m[23][q];
    for (int q = 0; q < 3; ++q) e[at.st4 ? 8 : 9][q] += mv.by[q];
  }
  // The batches of an eye that are worth a cull.
  uint64_t Worth(int v) const {
    uint64_t k = 0;
    for (UINT b = 0; b < nb; ++b) k += n[v][b] >= g_drawTrees;
    return k;
  }
  void Camera(bool other) {
    for (int v = 0; v < 2; ++v) {
      float m[120][4] = {}, e[60][4] = {};
      if (real) {
        memcpy(m, real->v[v].c11, sizeof(real->v[v].c11));
        memcpy(e[9], m[38], 12);
        m[117][2] = m[118][0] = m[118][1] = m[118][2] = 1;
        e[10][0] = e[11][1] = e[12][2] = e[13][3] = 1;
        if (grassIb) {  // a wind of 5 m/s, the sway 11 ms apart
          e[59][0] = .8f, e[59][2] = .6f, e[59][3] = .5f;
          m[42][0] = 100.011f, m[42][1] = 100.f;
        }
        if (other) reinterpret_cast<uint32_t&>(m[44][0]) = 1;
        Move(m, e);
        Ctx()->UpdateSubresource(cam[v], 0, nullptr, m, 0, 0);
        Ctx()->UpdateSubresource(eye[v], 0, nullptr, e, 0, 0);
        // the wall: as deep as the tree in the middle of the list
        const float *t = reinterpret_cast<const float*>(&real->v[v].rec[real->v[v].n[0] / 2 * 16]), *z = m[22], *w = m[23];
        const auto dot = [&](const float* x) { return x[0] * t[2] + x[1] * t[3] + x[2] * t[4] + x[3]; };
        if (!v) far_ = std::clamp(dot(z) / dot(w), 1e-6f, .9f);
        continue;
      }
      const float E[3] = {v ? 1.5f : -1.5f, 90, 0}, yaw = v ? .3f : -.3f, p = -.06f;
      const float F[3] = {std::sin(yaw) * std::cos(p), std::sin(p), std::cos(yaw) * std::cos(p)}, R[3] = {std::cos(yaw), 0, -std::sin(yaw)};
      const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
      for (int k = 0; k < 3; ++k) {
        m[20][k] = R[k], m[21][k] = 1.2f * U[k], m[23][k] = F[k];
        m[20][3] -= R[k] * E[k], m[21][3] -= 1.2f * U[k] * E[k], m[23][3] -= F[k] * E[k];
        e[at.st4 ? 8 : 9][k] = E[k], m[38][k] = E[k] + 700;
        e[44][k] = k == 1 ? -.9f : .3f;  // speedtree4.1's other camera: a direction
      }
      for (int i = 0; at.st4 && i < 35; ++i)  // the last frame's matrices and whatever else its outputs are made of
        for (int q = 0; q < 4 && (i < 20 || i > 23); ++q) m[i][q] = .001f * static_cast<float>(i * 5 + q * 3 - 40);
      m[22][3] = 1;
      if (other) reinterpret_cast<uint32_t&>(m[44][0]) = 1;
      Move(m, e);
      Ctx()->UpdateSubresource(cam[v], 0, nullptr, m, 0, 0);
      Ctx()->UpdateSubresource(eye[v], 0, nullptr, e, 0, 0);
    }
  }
  bool Make() {
    ID3D11Device* d = Dev();
    std::string src = at.st4 ? Forest41() : kForestVs;
    const std::string from[4] = {"inst : register(t4)", "ids : register(t5)", "offs : register(t6)", "cnts : register(t7)"};
    for (int k = 0; k < 4; ++k) {
      const size_t i = src.find(from[k]);
      src.replace(i, from[k].size(), from[k].substr(0, from[k].find('(') + 2) + std::to_string(k < 3 ? at.records + k : at.counts) + ")");
    }
    blob = real ? real->vs : !dcs.empty() ? dcs : bbpktest::Compile(src.c_str(), "vs_5_0");
    const std::string all = "#define OUTS " + std::to_string(outs) + "\n" + kAll41Ps;
    const std::vector<uint8_t> p = real ? real->ps : bbpktest::Compile(!dcs.empty() ? all.c_str() : kForestPs, "ps_5_0"), wv = bbpktest::Compile(kWallVs, "vs_5_0"),
                               cc = bbpktest::Compile("[numthreads(1,1,1)] void main() {}", "cs_5_0");
    if (blob.empty() || p.empty() || wv.empty() || cc.empty()) return false;
    d->CreateVertexShader(blob.data(), blob.size(), nullptr, &vs), d->CreateVertexShader(wv.data(), wv.size(), nullptr, &wallVs);
    d->CreatePixelShader(p.data(), p.size(), nullptr, &ps);
    d->CreateComputeShader(cc.data(), cc.size(), nullptr, &cs);
    Ctx()->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
    uint8_t m[720] = {};
    const float corner[10][3] = {{-.3f, 0, 0}, {-.3f, 0, 1}, {0, .05f, 1}, {0, .05f, 0}, {.3f, 0, 1}, {.3f, 0, 0}, {-.4f, .5f, -.4f}, {-.4f, .5f, .4f}, {.4f, .6f, .4f}, {.4f, .6f, -.4f}};
    for (int k = 0; k < 10; ++k) {
      float f[18] = {corner[k][0], corner[k][1], corner[k][2], .1f * k, .7f, .2f, 0, corner[k][0] + .5f, corner[k][2], k < 6 ? .02f : .03f, 0, k < 6 ? -.01f : .02f, 0, k < 6 ? 4.f : 5.f, .3f, .1f * k, 0, 0};
      const uint32_t op = 7 | 64;
      memcpy(m + k * 72, f, 72), memcpy(m + k * 72 + 24, &op, 4), memcpy(m + k * 72 + 68, &k, 4);
    }
    const UINT srvB = D3D11_BIND_SHADER_RESOURCE, cbB = D3D11_BIND_CONSTANT_BUFFER;
    if (real && real->grass.size() == 792) {
      grassIb = Buf(72, D3D11_BIND_INDEX_BUFFER, real->grass.data() + 720);
      for (UINT b = 0; b < nb; ++b) memcpy(const_cast<Recorded*>(real)->mesh[b], real->grass.data(), 720);
    }
    for (UINT b = 0; b < nb; ++b) {
      uint8_t x[720];
      memcpy(x, real ? real->mesh[b] : m, 720);
      if (Of(b) == 1) memmove(x + 4 * 72, x + 6 * 72, 4 * 72);      // the standing card's first four, the flat card
      if (mesh == 2 && (b & 1)) memmove(x, x + 6 * 72, 4 * 72);  // the flat card alone (else: the standing one, the first six)
      vb[b] = Buf(Nv(b) * 72, D3D11_BIND_VERTEX_BUFFER, x, 0, 0, D3D11_USAGE_IMMUTABLE);
    }
    if (mesh) {
      const uint32_t i8[12] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 6, 7, 4}, i6[12] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5}, i4[6] = {0, 1, 2, 2, 3, 0};
      sib[0] = Buf(48, D3D11_BIND_INDEX_BUFFER, mesh != 2 ? i8 : i6, 0, 0, D3D11_USAGE_IMMUTABLE), sib[1] = Buf(24, D3D11_BIND_INDEX_BUFFER, i4, 0, 0, D3D11_USAGE_IMMUTABLE);
      std::vector<float> atlas(64 * 4);
      for (size_t k = 0; k < atlas.size(); ++k) atlas[k] = .1f + .01f * static_cast<float>(k);
      ID3D11Buffer* t1 = Buf(1024, srvB, atlas.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
      also.push_back(t1), ViewS(d, t1, DXGI_FORMAT_UNKNOWN, 64, &vsT[1]), also.push_back(vsT[1]);
    }
    for (int v = 0; v < 2; ++v) {
      inst[v] = Buf(trees * 64, srvB, nullptr, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 64);
      ids[v] = Buf(trees * 4, srvB, nullptr), offs[v] = Buf(80000, srvB, nullptr), cnts[v] = Buf(80000, srvB, nullptr);
      args[v] = Buf(60, 0, nullptr, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
      cam[v] = Buf(1920, cbB, nullptr), eye[v] = Buf(960, cbB, nullptr);
      if (!inst[v] || !ids[v] || !offs[v] || !cnts[v] || !args[v] || !cam[v] || !eye[v]) return false;
      ViewS(d, inst[v], DXGI_FORMAT_UNKNOWN, trees, &srv[v][0]), ViewS(d, ids[v], DXGI_FORMAT_R32_UINT, trees, &srv[v][1]);
      ViewS(d, offs[v], DXGI_FORMAT_R32_UINT, 20000, &srv[v][2]), ViewS(d, cnts[v], DXGI_FORMAT_R32_UINT, 20000, &srv[v][3]);
    }
    for (int b = 0; b < kBatches; ++b) {
      uint32_t c0[192] = {};
      const float one = 1, eight = 8;
      c0[(at.st4 ? 32 : 31) * 4 + 2] = Bucket(b);
      if (at.st4) memcpy(&c0[32 * 4 + 1], &one, 4), memcpy(&c0[31 * 4 + 3], &eight, 4);  // the wind's scale; pictures in the atlas
      cb0[b] = Buf(768, cbB, c0);
    }
    if (real && !StandIns()) return false;
    if (real && !real->draws.empty()) {
      for (const Recorded::Patch& q : real->patches) {
        const UINT bytes = static_cast<UINT>(q.v.size());
        ID3D11Buffer* b = Buf(bytes, srvB, q.v.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36, D3D11_USAGE_IMMUTABLE);
        Ground x;
        if (!b) return false;
        ViewS(d, b, DXGI_FORMAT_UNKNOWN, bytes / 36, &x.v), b->Release();
        x.ib = Buf(static_cast<UINT>(q.idx.size() * 4), D3D11_BIND_INDEX_BUFFER, q.idx.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
        ground.push_back(x);
        if (!x.v || !x.ib) return false;
      }
      surf0 = Buf(176, cbB, nullptr), surf10 = Buf(224, cbB, real->c10);
      if (FAILED(d->CreateVertexShader(real->surf.data(), real->surf.size(), nullptr, &surf)) || !surf0 || !surf10) return false;
    }
    big = Buf(4096, cbB, nullptr), app = Buf(64, D3D11_BIND_UNORDERED_ACCESS, nullptr, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4), appSt = Buf(16, 0, nullptr, 0, 0, D3D11_USAGE_STAGING);
    if (!vb[0] || !vb[1] || !app || !cb0[2]) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = 16, ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
    d->CreateUnorderedAccessView(app, &ud, &appU);
    const DXGI_FORMAT c8 = DXGI_FORMAT_R8G8B8A8_UNORM, f[2][6] = {{c8, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32_UINT}, {c8, c8, c8, c8, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_FLOAT}};
    for (int k = 0; k < nrt; ++k) {
      const DXGI_FORMAT fk = f[real != nullptr][k];
      D3D11_TEXTURE2D_DESC td{W, H, 1, 1, fk, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
      // As DCS's G-buffer (its deferred/Decoder.hlsl reads one Texture2DArray): each target a slice of an array, the array shared by
      // those of one format. The last one is a texture of its own.
      D3D11_RENDER_TARGET_VIEW_DESC rd{};
      rd.Format = fk, rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
      if (k + 1 < nrt) {
        td.ArraySize = static_cast<UINT>(nrt), slice[k] = static_cast<UINT>(k);
        if (fk == c8) td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY, rd.Texture2DArray.FirstArraySlice = slice[k], rd.Texture2DArray.ArraySize = 1;
        for (int j = 0; j < k && !rt[k]; ++j)
          if (f[real != nullptr][j] == fk) rt[k] = rt[j], rt[k]->AddRef();
      }
      if (!rt[k]) d->CreateTexture2D(&td, nullptr, &rt[k]);
      if (rt[k]) d->CreateRenderTargetView(rt[k], &rd, &rtv[k]);
      td.ArraySize = 1, td.Format = fk;
      td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      d->CreateTexture2D(&td, nullptr, &rs[k]);
    }
    for (int v = 0; v < 4; ++v) {
      D3D11_TEXTURE2D_DESC td{v < 2 ? W : W + 120, H, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
      D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
      vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      d->CreateTexture2D(&td, nullptr, &dt[v]);
      if (dt[v]) d->CreateDepthStencilView(dt[v], &vd, &dsv[v]);
      if (v) continue;
      td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      d->CreateTexture2D(&td, nullptr, &ds);
    }
    Lists(), Camera(false);
    const float z[4] = {far_};
    wallCb = Buf(16, cbB, z);
    return vs && ps && wallVs && wallCb && cs && c1 && srv[0][3] && srv[1][3] && appU && rtv[0] && rtv[nrt - 1] && rs[nrt - 1] && dsv[3] && ds;
  }
  // What else DCS's tree shaders read (as tools/compute_cull_bench/tree_cull_bench.cpp): it changes pixels, not vertices.
  bool StandIns() {
    ID3D11Device* d = Dev();
    const UINT sr = D3D11_BIND_SHADER_RESOURCE, st = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    std::vector<float> obj(384 * 4), atlas(64), t8(64), c6(32), c7(432);
    for (int o = 0; o < 4; ++o) {
      float* b = &obj[static_cast<size_t>(o) * 384];
      b[0] = b[5] = b[10] = .05f, b[3] = b[7] = b[11] = .5f, b[98] = 1;
      const int32_t k = 8;
      memcpy(&b[118], &k, 4);
    }
    for (int k = 0; k < 16; ++k) atlas[k * 4] = static_cast<float>(k % 8) / 8, atlas[k * 4 + 2] = 1 / 8.f, atlas[k * 4 + 3] = 1;
    c6[29] = 1, c7[128] = c7[133] = c7[138] = c7[143] = 1;
    memcpy(&c7[424], &W, 4), memcpy(&c7[425], &H, 4);
    cb6 = Buf(128, D3D11_BIND_CONSTANT_BUFFER, c6.data()), cb7 = Buf(1728, D3D11_BIND_CONSTANT_BUFFER, c7.data());
    ID3D11Buffer* b[3] = {Buf(6144, sr, obj.data(), st, 1536), Buf(256, sr, atlas.data(), st, 16), Buf(256, sr, t8.data(), st, 32)};
    const UINT count[3] = {4, 16, 8}, slot[3] = {1, 2, 8};
    for (int k = 0; k < 3; ++k) {
      if (!b[k]) return false;
      ViewS(d, b[k], DXGI_FORMAT_UNKNOWN, count[k], &vsT[slot[k]]);
      also.push_back(b[k]), also.push_back(vsT[slot[k]]);
    }
    // leaves: noise with blobs of alpha, every mip
    ID3D11ShaderResourceView* tex[3] = {};
    for (int k = 0; k < 3; ++k) {
      const UINT size = k == 2 ? 16 : 256;
      std::mt19937 r(40 + k);
      std::vector<std::vector<uint32_t>> lv;
      std::vector<D3D11_SUBRESOURCE_DATA> sd;
      for (UINT w = size; w; w /= 2) {
        std::vector<uint32_t> p(static_cast<size_t>(w) * w);
        for (UINT i = 0; i < p.size(); ++i) {
          const float x = (i % w + .5f) / w * 40, y = (i / w + .5f) / w * 40, a = .5f + std::sin(x) * std::cos(y * .8f) * .9f;
          p[i] = ((r() & 0x3f3f3f) + 0x606060) | static_cast<uint32_t>(std::clamp(a, 0.f, 1.f) * 255) << 24;
        }
        lv.push_back(std::move(p));
      }
      for (size_t i = 0; i < lv.size(); ++i) sd.push_back({lv[i].data(), (size >> i) * 4, 0});
      const D3D11_TEXTURE2D_DESC td{size, size, static_cast<UINT>(lv.size()), 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, sr};
      ID3D11Texture2D* t = nullptr;
      if (FAILED(d->CreateTexture2D(&td, sd.data(), &t)) || FAILED(d->CreateShaderResourceView(t, nullptr, &tex[k]))) return false;
      also.push_back(t), also.push_back(tex[k]);
    }
    const std::vector<uint32_t> grey(512, 0xff808080u);
    const D3D11_SUBRESOURCE_DATA gd{grey.data(), 32, 256};
    const D3D11_TEXTURE3D_DESC t3{8, 8, 8, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_IMMUTABLE, sr};
    ID3D11Texture3D* t = nullptr;
    ID3D11ShaderResourceView* v3 = nullptr;
    if (FAILED(d->CreateTexture3D(&t3, &gd, &t)) || FAILED(d->CreateShaderResourceView(t, nullptr, &v3))) return false;
    also.push_back(t), also.push_back(v3);
    vsT[0] = tex[0], vsT[3] = tex[2];
    psT[0] = tex[0], psT[1] = grassIb ? tex[2] : v3, psT[2] = psT[3] = tex[2], psT[4] = tex[1];
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP, s.MaxLOD = D3D11_FLOAT32_MAX, s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    return SUCCEEDED(d->CreateSamplerState(&s, &smp)) && cb6 && cb7;
  }
  ~Forest() {
    Ctx()->ClearState();
    for (auto** x : {&vb[0], &vb[1], &vb[2], &inst[0], &inst[1], &ids[0], &ids[1], &offs[0], &offs[1], &cnts[0], &cnts[1], &args[0], &args[1], &cam[0], &cam[1], &eye[0], &eye[1], &cb0[0], &cb0[1], &cb0[2], &wallCb, &big, &app, &appSt, &cb6, &cb7}) Rel(*x);
    for (auto& v : srv)
      for (auto*& x : v) Rel(x);
    for (auto*& x : rt) Rel(x);
    for (auto*& x : rs) Rel(x);
    for (auto*& x : rtv) Rel(x);
    for (auto*& x : dt) Rel(x);
    for (auto*& x : dsv) Rel(x);
    for (IUnknown* x : also) x->Release();
    for (Ground& x : ground) Rel(x.v), Rel(x.ib);
    Rel(surf), Rel(surf0), Rel(surf10), Rel(grassIb), Rel(sib[0]), Rel(sib[1]);
    Rel(clk.dis), Rel(clk.idle);
    for (auto*& q : clk.q) Rel(q);
    Rel(c1), Rel(vs), Rel(wallVs), Rel(ps), Rel(cs), Rel(appU), Rel(ds), Rel(smp);
  }
  // Everything the lever binds over, as bound now.
  std::vector<uint64_t> Bound() {
    ID3D11DeviceContext* c = Ctx();
    std::vector<uint64_t> r;
    std::vector<IUnknown*> o(8 + 1 + 1 + 1 + 7 + 8 + 5 + 1 + 16 + 12 + 2 + 1);
    IUnknown** p = o.data();
    UINT ref = 0, first[17] = {}, num[17] = {}, st = 0, of = 0, io = 0, nci = 0;
    DXGI_FORMAT fmt{};
    c->OMGetRenderTargets(8, reinterpret_cast<ID3D11RenderTargetView**>(p), reinterpret_cast<ID3D11DepthStencilView**>(p + 8)), p += 9;
    c->OMGetDepthStencilState(reinterpret_cast<ID3D11DepthStencilState**>(p), &ref), p += 1;
    c->CSGetShader(reinterpret_cast<ID3D11ComputeShader**>(p), nullptr, &nci), p += 1;
    c->CSGetShaderResources(8, 7, reinterpret_cast<ID3D11ShaderResourceView**>(p)), p += 7;
    c->CSGetUnorderedAccessViews(0, 8, reinterpret_cast<ID3D11UnorderedAccessView**>(p)), p += 8;
    c1->CSGetConstantBuffers1(0, 5, reinterpret_cast<ID3D11Buffer**>(p), first, num), p += 5;
    c->VSGetShader(reinterpret_cast<ID3D11VertexShader**>(p), nullptr, nullptr), p += 1;
    c->VSGetShaderResources(0, 16, reinterpret_cast<ID3D11ShaderResourceView**>(p)), p += 16;
    c1->VSGetConstantBuffers1(0, 12, reinterpret_cast<ID3D11Buffer**>(p), first + 5, num + 5), p += 12;
    c->IAGetVertexBuffers(0, 1, reinterpret_cast<ID3D11Buffer**>(p), &st, &of), p += 1;
    c->IAGetIndexBuffer(reinterpret_cast<ID3D11Buffer**>(p), &fmt, &io), p += 1;
    c->PSGetShader(reinterpret_cast<ID3D11PixelShader**>(p), nullptr, nullptr);
    for (IUnknown* x : o) {
      r.push_back(reinterpret_cast<uint64_t>(x));
      if (x) x->Release();
    }
    for (int k = 0; k < 17; ++k) r.push_back(first[k]), r.push_back(num[k]);
    for (UINT x : {ref, st, of, io, static_cast<UINT>(fmt)}) r.push_back(x);
    return r;
  }
  void Wall(int v) {
    ID3D11DeviceContext* c = Ctx();
    const float z[4] = {};
    ID3D11RenderTargetView* none[6] = {};
    for (ID3D11RenderTargetView* r : rtv)
      if (v < 2 && r) c->ClearRenderTargetView(r, z);
    c->ClearDepthStencilView(dsv[v], D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0xc2);
    c->OMSetRenderTargets(nrt, v < 2 ? rtv : none, dsv[v]);
    const D3D11_VIEWPORT vp{0, 0, static_cast<float>(v < 2 ? W : W + 120), static_cast<float>(H), 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(g.r.rs);
    c->OMSetBlendState(nullptr, nullptr, ~0u);
    c->OMSetDepthStencilState(g.dss, 21);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    if (surf) {  // the recorded ground, depth and stencil only
      c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      c->VSSetShader(surf, nullptr, 0), c->PSSetShader(nullptr, nullptr, 0);
      c->VSSetConstantBuffers(0, 1, &surf0), c->VSSetConstantBuffers(10, 1, &surf10), c->VSSetConstantBuffers(11, 1, &cam[v & 1]);
      for (const Recorded::Draw& x : real->draws) {
        ID3D11ShaderResourceView* s[2] = {ground[x.patch].v, ground[x.next].v};
        c->UpdateSubresource(surf0, 0, nullptr, x.cb0, 0, 0);
        c->VSSetShaderResources(0, 2, s), c->IASetIndexBuffer(ground[x.patch].ib, DXGI_FORMAT_R32_UINT, 0);
        c->DrawIndexed(x.count, 0, 0);
      }
      return;
    }
    c->VSSetShader(wallVs, nullptr, 0), c->PSSetShader(nullptr, nullptr, 0);
    c->VSSetConstantBuffers(13, 1, &wallCb);
    c->Draw(4, 0);
  }
  void State(int v) {
    ID3D11DeviceContext* c = Ctx();
    c->IASetInputLayout(g.r.il);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->OMSetDepthStencilState(g.dss, 29);
    c->VSSetShader(vs, nullptr, 0), c->PSSetShader(ps, nullptr, 0);
    if (real) {
      c->VSSetShaderResources(0, 9, vsT), c->PSSetShaderResources(0, 5, psT);
      c->VSSetSamplers(15, 1, &smp);
      for (UINT k : {5u, 14u, 15u}) c->PSSetSamplers(k, 1, &smp);
      c->PSSetConstantBuffers(6, 1, &cb6), c->PSSetConstantBuffers(7, 1, &cb7);
      c->PSSetConstantBuffers(10, 1, &eye[v & 1]), c->PSSetConstantBuffers(11, 1, &cam[v & 1]);
    }
    if (at.st4) c->VSSetShaderResources(1, 1, &vsT[1]);
    if (at.counts == 8 || (at.st4 && at.counts == 6)) c->VSSetShaderResources(at.counts - 1, 1, &srv[v & 1][0]);  // DCS's matrices of the last frame: not the cull's
    c->VSSetShaderResources(at.records, 3, srv[v & 1]), c->VSSetShaderResources(at.counts, 1, &srv[v & 1][3]);
    c->VSSetConstantBuffers(10, 1, &eye[v & 1]), c->VSSetConstantBuffers(11, 1, &cam[v & 1]);
    // something of DCS's on the compute stage
    ID3D11ShaderResourceView* t[7] = {srv[0][3], srv[0][2], nullptr, srv[0][0], srv[1][1], srv[0][1], srv[1][3]};
    ID3D11UnorderedAccessView* u[8] = {nullptr, nullptr, g.uav, appU};
    const UINT count[8] = {~0u, ~0u, ~0u, 5, ~0u, ~0u, ~0u, ~0u}, first[5] = {16, 0, 32, 0, 48}, num[5] = {16, 16, 32, 16, 64};
    ID3D11Buffer* b[5] = {big, big, big, nullptr, big};
    c->CSSetShader(cs, nullptr, 0);
    c->CSSetShaderResources(8, 7, t);
    c->CSSetUnorderedAccessViews(0, 8, u, count);
    c1->CSSetConstantBuffers1(0, 5, b, first, num);
  }
  std::vector<uint8_t> Read(int v) {
    std::vector<uint8_t> out;
    ID3D11DeviceContext* c = Ctx();
    for (int k = 0; k <= nrt; ++k) {
      const bool color = k < nrt;
      ID3D11Texture2D* s = color ? rs[k] : ds;
      color ? c->CopySubresourceRegion(s, 0, 0, 0, 0, rt[k], slice[k], nullptr) : c->CopyResource(s, dt[v]);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) return {};
      for (UINT y = 0; y < H; ++y) {
        const uint8_t* r = static_cast<const uint8_t*>(m.pData) + y * m.RowPitch;
        if (color) out.insert(out.end(), r, r + W * px[k]);
        else
          for (UINT x = 0; x < W; ++x) out.insert(out.end(), r + x * 8, r + x * 8 + 5);  // depth, stencil; the rest of the 8 bytes is nothing
      }
      c->Unmap(s, 0);
    }
    return out;
  }
  // n frames of four passes; the last one's two periphery views.
  std::vector<uint8_t> Run(int frames) {
    ID3D11DeviceContext* c = Ctx();
    std::vector<uint8_t> img;
    void* pass = &gb;
    for (int i = 0; i < frames; ++i) {
      ++frame;
      for (int v = 0; v < 4; ++v) {
        ptiming::g_execFrame = frame;
        Wall(v), State(v);
        eshd::OnBoundaryBody(pass, true, 0);
        // a focus view needs one draw to be known as one
        for (UINT b = v < 2 ? 0 : nb - 1; b < nb; ++b) {
          const UINT f = 0, nc = 48, s = 72, o = 0;
          c->IASetVertexBuffers(0, 1, &vb[b], &s, &o), c->IASetIndexBuffer(Ib(b), DXGI_FORMAT_R32_UINT, 0);
          c1->VSSetConstantBuffers1(0, 1, &cb0[b], &f, &nc);
          const std::vector<uint64_t> was = Bound();
          c->DrawIndexedInstancedIndirect(args[v & 1], b * 20);
          if (Bound() != was) stateKept = false;
        }
        eshd::OnBoundaryBody(pass, false, 0);
        if (v < 2 && i == frames - 1) {
          const std::vector<uint8_t> one = Read(v);
          img.insert(img.end(), one.begin(), one.end());
        }
      }
      c->Flush();
      Sleep(1);
    }
    return img;
  }
  // One frame for the price: as Run, but nothing of ours between the draws. gpu: the trees of each periphery view between two
  // timestamps. Returns the render thread's time for those draws, in ticks. cold: other memory first, as DCS's own work would.
  struct Clocks {
    ID3D11Query *dis = nullptr, *q[4] = {}, *idle = nullptr;
  } clk;
  void Idle() {
    Ctx()->End(clk.idle);
    Ctx()->Flush();
    while (Ctx()->GetData(clk.idle, nullptr, 0, 0) == S_FALSE) YieldProcessor();
  }
  double Price(std::vector<uint64_t>* cold, double* gpuMs) {
    ID3D11DeviceContext* c = Ctx();
    void* pass = &gb;
    const auto made = [&](D3D11_QUERY t, ID3D11Query** q) {
      const D3D11_QUERY_DESC d{t, 0};
      if (!*q) Dev()->CreateQuery(&d, q);
    };
    made(D3D11_QUERY_TIMESTAMP_DISJOINT, &clk.dis), made(D3D11_QUERY_EVENT, &clk.idle);
    for (auto*& q : clk.q) made(D3D11_QUERY_TIMESTAMP, &q);
    double ticks = 0;
    ++frame;
    c->Begin(clk.dis);
    for (int v = 0; v < 4; ++v) {
      ptiming::g_execFrame = frame;
      Wall(v), State(v);
      Idle();
      if (cold && v < 2)
        for (size_t k = 0; k < cold->size(); k += 8) ++(*cold)[k];
      if (v < 2) c->End(clk.q[v * 2]);
      const uint64_t t0 = __rdtsc();
      eshd::OnBoundaryBody(pass, true, 0);
      for (UINT b = v < 2 ? 0 : nb - 1; b < nb; ++b) {
        const UINT f = 0, nc = 48, s = 72, o = 0;
        c->IASetVertexBuffers(0, 1, &vb[b], &s, &o), c->IASetIndexBuffer(Ib(b), DXGI_FORMAT_R32_UINT, 0);
        c1->VSSetConstantBuffers1(0, 1, &cb0[b], &f, &nc);
        c->DrawIndexedInstancedIndirect(args[v & 1], b * 20);
      }
      if (v < 2) ticks += static_cast<double>(__rdtsc() - t0), c->End(clk.q[v * 2 + 1]);
      eshd::OnBoundaryBody(pass, false, 0);
    }
    c->End(clk.dis);
    Idle();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    uint64_t t[4] = {};
    while (c->GetData(clk.dis, &dj, sizeof(dj), 0) == S_FALSE) YieldProcessor();
    for (int k = 0; k < 4; ++k)
      while (c->GetData(clk.q[k], &t[k], 8, 0) == S_FALSE) YieldProcessor();
    *gpuMs = dj.Disjoint ? -1 : static_cast<double>(t[1] - t[0] + t[3] - t[2]) * 1000 / static_cast<double>(dj.Frequency);
    return ticks;
  }
  uint32_t AppendCount() {
    Ctx()->CopyStructureCount(appSt, 0, appU);
    D3D11_MAPPED_SUBRESOURCE m{};
    uint32_t v = 0;
    if (SUCCEEDED(Ctx()->Map(appSt, 0, D3D11_MAP_READ, 0, &m))) memcpy(&v, m.pData, 4), Ctx()->Unmap(appSt, 0);
    return v;
  }
  // The references on what DCS has bound at a tree draw.
  std::vector<ULONG> Refs() {
    Ctx()->ClearState(), Ctx()->Flush();
    std::vector<ULONG> count;
    const auto add = [&](IUnknown* x) {
      if (x) x->AddRef(), count.push_back(x->Release());
    };
    for (auto* x : rtv) add(x);
    for (auto* x : dsv) add(x);
    for (auto& v : srv)
      for (auto* x : v) add(x);
    for (auto* x : cam) add(x);
    for (auto* x : eye) add(x);
    for (auto* x : cb0) add(x);
    for (IUnknown* x : std::initializer_list<IUnknown*>{vs, ps, cs, appU, big, vb[0], vb[1], g.dss, g.uav}) add(x);
    return count;
  }
  uint64_t Cuts() const { return std::min(g_acc.v[0].cut, g_acc.v[1].cut); }
  // Until both eyes have a culled batch.
  bool Serve() {
    g_acc = Acc{};
    for (int i = 0; i < 300 && Cuts() < 2; ++i) Run(1);
    return Cuts() >= 2;
  }
  std::vector<uint8_t> Bare() {  // no trees
    const uint32_t none[15] = {};
    for (auto* a : args) Ctx()->UpdateSubresource(a, 0, nullptr, none, 0, 0);
    std::vector<uint8_t> r = Off();
    Lists();
    return r;
  }
  std::vector<uint8_t> Off() {  // the packed trees alone
    Stop();
    std::vector<uint8_t> r = Run(1);
    g_on.store(true);
    return r;
  }
};
const char* StartAll(ID3D11Device* d) {
  const char* const why = StartLever(d);
  if (!why && vbsp::g_small.load() && !StartLever41(d)) return "its 4.1 shaders did not build";
  return why;
}
size_t Differ(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size() || a.empty()) return ~size_t{0};
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
  return n;
}

// The first samples that differ: eye, target (the last: depth and stencil), place.
void Where(const Forest& f, const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  const size_t px = static_cast<size_t>(f.W) * f.H;
  size_t at = 0;
  for (int v = 0; v < 2; ++v)
    for (int k = 0; k <= f.nrt; ++k) {
      const size_t size = k < f.nrt ? f.px[k] : 5;
      size_t n = 0, first = 0;
      for (size_t i = 0; i < px; ++i, at += size)
        if (at + size <= std::min(a.size(), b.size()) && memcmp(&a[at], &b[at], size) && !n++) first = i;
      if (n) printf("  eye %d target %d: %zu samples, the first at %zu, %zu\n", v, k, n, first % f.W, first / f.W);
    }
}

// Median and mean, and the 95 % interval of the median by resampling.
std::string Says(const std::vector<double>& x) {
  if (x.size() < 10) return "no data";
  const auto mid = [](std::vector<double> y) {
    std::nth_element(y.begin(), y.begin() + static_cast<ptrdiff_t>(y.size() / 2), y.end());
    return y[y.size() / 2];
  };
  std::mt19937 r(7);
  std::vector<double> m, y(x.size());
  for (int i = 0; i < 1000; ++i) {
    for (double& z : y) z = x[r() % x.size()];
    m.push_back(mid(y));
  }
  std::sort(m.begin(), m.end());
  double sum = 0;
  for (double z : x) sum += z;
  char b[160];
  snprintf(b, sizeof(b), "median %.4f [%.4f, %.4f], mean %.4f ms, n %zu", mid(x), m[25], m[974], sum / static_cast<double>(x.size()), x.size());
  return b;
}
// The lever's price and gain through the real hook: frames with it and without, in random pairs, every frame timed.
void Price(Forest& f) {
  LARGE_INTEGER hz, q0, q1;
  QueryPerformanceFrequency(&hz), QueryPerformanceCounter(&q0);
  const uint64_t r0 = __rdtsc();
  Sleep(200);
  QueryPerformanceCounter(&q1);
  const double ms = 1000 / (static_cast<double>(__rdtsc() - r0) * static_cast<double>(hz.QuadPart) / static_cast<double>(q1.QuadPart - q0.QuadPart));
  std::vector<uint64_t> junk(32u << 20, 1);
  std::mt19937 r(3);
  g_timeEvery = 1;
  for (int cold = 0; cold < 2; ++cold) {
    std::vector<double> price, cut, checks, saved, thread, off;
    const auto one = [&](bool on, double* cpu) {
      double gpu = 0;
      g_on.store(on);
      *cpu = f.Price(cold ? &junk : nullptr, &gpu) * ms;
      return gpu;
    };
    const int rounds = cold ? 200 : 600;
    for (int i = -20; i < rounds; ++i) {
      const bool first = r() & 1;
      double g[2], c[2], t = 0, u = 0;
      for (int k = 0; k < 2; ++k) {
        const bool on = (k == 0) == first;
        g[on] = one(on, &c[on]);
        if (on) t = g_frameTicks * ms, u = g_cutNow * ms;
      }
      if (i < 0 || g[0] < 0 || g[1] < 0) continue;
      price.push_back(t), cut.push_back(u), checks.push_back(t - u), saved.push_back(g[0] - g[1]), thread.push_back(c[1] - c[0]), off.push_back(g[0]);
    }
    const char* const w = cold ? "cold" : "warm";
    printf("  %s: price, its own clock: %s\n  %s:   of it the cull: %s\n  %s:   of it the checks: %s\n", w, Says(price).c_str(), w, Says(cut).c_str(), w, Says(checks).c_str());
    printf("  %s: the draws' render thread, on minus off: %s\n  %s: GPU saved: %s\n  %s: GPU of the trees without it: %s\n", w, Says(thread).c_str(), w, Says(saved).c_str(), w, Says(off).c_str());
  }
  g_timeEvery = 16, g_on.store(true);
  f.Run(140);
  printf("  %s\n", LeverLine(g_acc, "test", 3, 1, 0, 1e9).c_str());
}

// The live A/B's clock ([D3D] BillboardVbSpreadTiming bits 1 and 5): the cull's own dispatches and second draw between the trees' two
// timestamps, or not. Judged by the order of the calls, not by the times: |, c: such a timestamp, c while the cull has its second draw to do; D: the
// shader of one of its dispatches set (d3d11 writes the dispatches' own entries of its table anew at every GetData).
struct CallOrder {
  static inline std::string calls;
  static inline void* was[2] = {};
  void** const vt;
  const int slot[2] = {DcsQv_ContextSlot("End"), DcsQv_ContextSlot("CSSetShader")};
  static void STDMETHODCALLTYPE End(ID3D11DeviceContext* c, ID3D11Asynchronous* q) {
    for (const vbsp::Slot& s : vbsp::g_ring)
      for (ID3D11Query* t : s.ts)
        if (t && t == q) calls += g_cut ? 'c' : '|';
    reinterpret_cast<decltype(&End)>(was[0])(c, q);
  }
  static void STDMETHODCALLTYPE CSSetShader(ID3D11DeviceContext* c, ID3D11ComputeShader* cs, ID3D11ClassInstance* const* i, UINT n) {
    for (const auto& set : g_gpu.cs)
      for (ID3D11ComputeShader* k : set)
        if (k && k == cs) calls += 'D';
    reinterpret_cast<decltype(&CSSetShader)>(was[1])(c, cs, i, n);
  }
  explicit CallOrder(ID3D11DeviceContext* c) : vt(*reinterpret_cast<void***>(c)) {
    void* const ours[2] = {reinterpret_cast<void*>(&End), reinterpret_cast<void*>(&CSSetShader)};
    calls.clear();
    for (int k = 0; k < 2; ++k) was[k] = vt[slot[k]], d3ds::WriteTablePointer(&vt[slot[k]], ours[k]);
  }
  ~CallOrder() {
    for (int k = 0; k < 2; ++k) d3ds::WriteTablePointer(&vt[slot[k]], was[k]);
  }
};
bool ClockAround(Forest& f) {
  const int every = g_checkEvery.exchange(0);  // no comparison of its own between the draws
  bool ok = true;
  for (const int bits : {2, 34}) {
    vbsp::g_timing = bits;
    f.Run(8);  // those of the other setting read back
    std::string calls;
    {
      CallOrder order(f.Ctx());
      f.Run(1);
      calls = order.calls;
    }
    vbsp::c_drawNs = 0, vbsp::c_gpuFrames = 0;
    for (int i = 0; i < 1000 && !(vbsp::c_gpuFrames && vbsp::c_drawNs); ++i) f.Run(1);
    printf("  the trees' timestamps (|, c before the cull's second draw) and the cull's dispatches (D), timing %d: %s; %.4f ms a frame\n", bits, calls.c_str(),
           static_cast<double>(vbsp::c_drawNs) / 1e6 / static_cast<double>(std::max<uint64_t>(1, vbsp::c_gpuFrames)));
    ok = ok && calls.find('D') != std::string::npos && vbsp::c_drawNs > 0 && std::regex_match(calls, std::regex(bits == 2 ? "(\\|\\||D+cc)+" : "(\\|\\||\\|D+\\|)+"));
  }
  vbsp::g_timing = 0, g_checkEvery = every;
  return ok;
}

void GatePure() {
  Gate g;
  int at = 0;
  for (int i = 1; i <= 10 && !at; ++i)
    if (g.Step(0.9)) at = i;
  Check(at == 5 && g.on, "tcull gate: 5 s with the GPU 0.9 ms over the render thread: opens");
  for (int i = 1; i <= 9; ++i) Check(!g.Step(-3), "tcull gate: the render thread limits: not within 10 s of the last switch");
  Check(!g.Step(-3) && g.on && g.Step(-3) && !g.on, "tcull gate: ... then it shuts");
  Gate h;
  for (int i = 0; i < 40; ++i) h.Step(0.84);
  Check(!h.on, "tcull gate: 0.84 ms: under gain, price and margin: stays shut");
  for (int i = 0; i < 40; ++i) h.Step(0.86);
  for (int i = 0; i < 60; ++i) h.Step(0.86 - 0.35);
  Check(h.on, "tcull gate: its own effect on the gap does not shut it");
  Gate wide;  // a lever that takes 1.0 ms, more than the gate's room
  int switches = 0;
  for (int i = 0; i < 300; ++i) switches += wide.Step(wide.on ? 0.1 : 1.1);
  Check(wide.on && switches == 3, "tcull gate: a lever that takes more than its room: out once, then it stays");
  for (int i = 0; i < 12; ++i) wide.Step(-0.4);  // without it 0.6
  Check(!wide.on, "tcull gate: ... and goes when the load falls");
  Gate q;  // 0.35 ms, and the load falls by 1.5 ms as it comes in
  for (int i = 0; i < 5; ++i) q.Step(1.2);
  for (int i = 0; i < 11; ++i) q.Step(-0.65);
  const bool out = !q.on;
  for (int i = 0; i < 30; ++i) q.Step(-0.3);
  for (int i = 0; i < 20 && !q.on; ++i) q.Step(1.2);
  for (int i = 0; i < 20; ++i) q.Step(0.2);
  Check(out && !q.on, "tcull gate: a load that fell in the same seconds is not taken for the lever's own");
  Gate k;
  for (int i = 0; i < 40; ++i) k.Step(std::numeric_limits<double>::quiet_NaN());
  Check(!k.on, "tcull gate: nothing known: shut");
  for (int i = 0; i < 20; ++i) k.Step(2);
  for (int i = 1; i < 10; ++i) k.Step(std::numeric_limits<double>::quiet_NaN());
  Check(k.on && k.Step(std::numeric_limits<double>::quiet_NaN()) && !k.on, "tcull gate: open, then nothing known for 10 s: shuts");
  // the card bounds, as the bench derives them
  uint8_t m[720];
  float b[12];
  TreeMesh(m);
  const uint32_t seven = 7;
  for (int i = 0; i < 10; ++i) memcpy(m + i * 72 + 24, &seven, 4);
  Check(BoxOfMesh(m, b) && b[0] == 5 && b[1] == 0 && b[2] == 0 && b[3] == 1 && b[4] == 9 && b[8] == 0, "tcull: a mesh's bounds from its vertices");
  const uint32_t three = 3;
  memcpy(m + 24, &three, 4);
  Check(BoxOfMesh(m, b) && b[3] == 0, "tcull: one vertex that the fade does not scale on every axis: noted");
  const float four = 4;
  for (int i = 6; i < 10; ++i) memcpy(m + i * 72 + 52, &four, 4);
  Check(!BoxOfMesh(m, b), "tcull: a mesh without a flat card: no bounds");
}

void Lever(const char* dev, bool large, const Recorded* real = nullptr, int mesh = 0, bool st4 = false) {
  Keep keep;
  Rig g;
  if (!g.Make()) return QvSkip("tcull lever: no device or no compiler\n");
  auto made = std::make_unique<Forest>(g, large, real);
  Forest& f = *made;
  if (real) f.at = VsKnown(real->vs.data(), real->vs.size());
  f.mesh = mesh;
  if (st4) f.at = {2, 5, true};
  g_testSlots = f.at, vbsp::g_small = mesh != 0;
  if (!f.Make()) return QvSkip("tcull lever: the forest could not be made\n");
  const auto see = [&](bool ok, const std::string& what) {
    Check(ok, ("tcull lever (" + std::string(dev) + "): " + what).c_str());
    if (!ok) printf("  %s latch=%s\n", LeverLine(g_acc, "test", g_mode, 1, 0, 1e9).c_str(), g_latch.load() ? g_latch.load() : "-");
  };
  g_quadFrame = 1;
  eshd::g_ctx = f.Ctx(), eshd::g_dev = f.Dev();
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  void* pass = &f.gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass";
  eshd::g_passSsao[pass] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 1, vbsp::g_timing = 0;
  if (!real) g_testVs = VsCode(f.blob.data(), f.blob.size());
  see(*StartAll(f.Dev()) == 0, "before the packing's argument ring exists: not yet");
  std::vector<std::vector<uint8_t>> cands{g.r.vsDecoy};
  for (std::stringstream also(real && getenv("QV_TCULL_ALSO") ? getenv("QV_TCULL_ALSO") : ""); also.good();) {  // others of DCS's, met before the right one
    std::string one;
    if (std::getline(also, one, ';') && !one.empty()) cands.push_back(FileOf(one));
  }
  cands.push_back(f.blob);
  if (const char* all = real ? getenv("QV_TCULL_ALL") : nullptr) cands = AllOf(all);
  if (!bbpk::InjectCandidates(f.Dev(), cands, {16})) return see(false, "the packing's candidates");
  vbsp::g_stride = 256, vbsp::g_packK = 16;
  g_acc = Acc{}, g_frame = ~0ull, g_seq = 0;
  g_pairNeed = 0;  // the pairs' proof has its own part below
  if (!large && !real) g_floorTrees = 4000, g_drawTrees = 1000;
  const char* const why = StartAll(f.Dev());
  if (why) return see(false, std::string("starts: ") + why);

  const uint64_t p0 = bbpk::c_packed.load();
  for (int i = 0; i < 100 && bbpk::c_packed.load() < p0 + 48; ++i) f.Run(1);
  const std::vector<uint8_t> ref = f.Run(1);
  size_t lit = 0;
  for (size_t i = 3; i < static_cast<size_t>(f.W) * f.H * 4; i += 4) lit += ref.size() > i && ref[i] != 0;
  if (real)
    for (const auto& v : bbpk::g_vs) printf("  the packing took candidate %d of %zu, %d equal, code %016llx\n", v.cand, cands.size(), static_cast<int>(v.left.size()), v.cand < 0 ? 0ull : static_cast<unsigned long long>(bbpk::g_cands[v.cand]->vsCode));
  see(bbpk::c_packed.load() >= p0 + 48 && lit > 5000 && Differ(ref, f.Run(1)) == 0, "key off: trees on a good part of the image, and it repeats");

  // the image and the state
  Start(3);
  see(f.Serve(), "both eyes have culled batches");
  g_acc = Acc{};
  if (getenv("QV_TCULL_PRICE")) {
    Price(f);
    vbsp::ReleaseAll();
    eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
    return;
  }
  std::vector<uint8_t> on = f.Run(1);
  const uint64_t big = f.Worth(0);
  see(big && g_acc.v[0].cut == big && g_acc.v[1].cut == f.Worth(1), std::to_string(big) + " of " + std::to_string(f.nb) + " batches an eye large enough: culled, no other");
  size_t worst = Differ(on, ref);
  const int more = real && !estest::g_hardware ? 2 : 20;  // the recorded frames are slow on WARP: the image only
  for (int i = 0; i < more; ++i) worst = std::max(worst, Differ(f.Run(1), ref));
  see(worst == 0, "targets, depth and stencil equal the packed trees' bit for bit, " + std::to_string(more + 1) + " frames");
  if (worst) Where(f, f.Run(1), ref);
  see(f.stateKept && f.AppendCount() == 5, "DCS's state after every draw is DCS's, its append counter too");
  {  // the camera moves every frame: the packed trees' frames, then the culled ones of the same way
    const int last = more == 2 ? 28 : 64, by = more == 2 ? 5 : 1;
    std::vector<std::vector<uint8_t>> want;
    Stop();
    for (int k = 1; k <= last; k += by) f.Step(k), want.push_back(f.Run(1));
    Start(3);
    f.Step(0);
    const bool again = f.Serve();
    size_t bad = 0, moved = 0, i = 0;
    g_acc = Acc{};
    for (int k = 1; k <= last; k += by, ++i) {
      f.Step(k);
      const size_t n = Differ(f.Run(1), want[i]);
      bad += n != 0, moved += Differ(want[i], i ? want[i - 1] : ref) != 0;
      if (n) printf("  camera %d: %zu bytes differ\n", k, n);
    }
    see(again && !bad && moved == i && g_acc.v[0].cut == i * big && g_acc.v[1].cut == i * f.Worth(1),
        "the camera moving, " + std::to_string(i) + " frames, every one another image and culled: bit for bit the packed trees'");
    if (more != 2) {
      g_checkEvery = 1;
      g_acc = Acc{};
      for (int k = 1; k <= 180; ++k) f.Step(1 + k % last), f.Run(1);
      g_checkEvery = 0;
      f.Step(0), f.Run(5);
      see(g_acc.checks[0] >= 5 && g_acc.checks[1] >= 5 && !g_acc.checkBad && !g_acc.controlBad && !g_latch.load(), "... and by the lever's own identity check");
    }
    f.Step(0);
    see(Differ(f.Run(1), ref) == 0 && f.stateKept, "... back at the first camera: the first image, DCS's state kept");
  }
  if (more == 2) {
    const size_t all = Differ(f.Bare(), ref);
    see(all > 0, "... and without those trees the image is another");
    vbsp::ReleaseAll();
    eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
    return;
  }
  {
    const std::vector<ULONG> was = f.Refs();
    f.Run(30);
    see(f.Refs() == was, "no reference on DCS's objects is left over or lost, 30 frames");
  }
  f.Run(140);
  see(g_acc.gpu[0] > 100 && g_acc.gpu[1] == 0 && g_acc.gpu[3] > 0 && g_acc.gpu[3] * 10 < g_acc.gpu[2] * 8 && g_acc.gpu[3] * 100 > g_acc.gpu[2], "a good part of the trees dropped, not all, no batch refused");
  printf("  %s\n", LeverLine(g_acc, "test", 3, 1, 0, 1e9).c_str());
  see(g_acc.timedFrames > 5 && g_acc.cutTicks > 0 && g_acc.ticks > g_acc.cutTicks && g_acc.deepFrames == 0, "its time is counted; no deep frames of the observer's");

  // the identity check
  g_checkEvery = 4;
  g_acc = Acc{};
  worst = 0;
  for (int i = 0; i < 400 && (g_acc.checks[0] < 8 || g_acc.checks[1] < 8 || g_acc.controls[0] < 4 || g_acc.controls[1] < 4); ++i) worst = std::max(worst, Differ(f.Run(1), ref));
  see(g_acc.checks[0] >= 8 && g_acc.checks[1] >= 8 && g_acc.controls[0] >= 4 && g_acc.controls[1] >= 4 && !g_acc.checkBad && !g_acc.controlBad && !g_acc.unable && !g_latch.load(),
      "identity check: both eyes and the control, no bit differs");
  see(worst == 0 && f.stateKept, "identity check: the image and DCS's state stay as they are");
  g_checkEvery = 0;
  f.Run(5);

  // what the shader must notice: our draw gets nothing, the packed one runs as it is
  struct P {
    const char* what;
    std::function<void()> set, back;
  };
  const auto poke = [&](ID3D11Buffer* b, UINT at, uint32_t v) {
    const D3D11_BOX x{at * 4, 0, 0, at * 4 + 4, 1, 1};
    f.Ctx()->UpdateSubresource(b, 0, &x, &v, 0, 0);
  };
  const P plants[] = {
      {"a list count that is not the draw's", [&] { for (int v = 0; v < 2; ++v) poke(f.cnts[v], f.Bucket(0), f.n[v][0] - 100); }, [&] { f.Lists(); }},
      {"the other camera", [&] { f.Camera(true); }, [&] { f.Camera(false); }},
      {"a list that ends outside its buffer", [&] { for (int v = 0; v < 2; ++v) poke(f.offs[v], f.Bucket(0), f.trees - f.n[v][0] / 2); }, [&] { f.Lists(); }},
      {"more trees than our list has room for", [] {}, [] {}},
  };
  for (const P& p : plants) {
    const bool room = p.what[0] == 'm';
    if (room) {  // a list that fits the old count only
      Rel(g_gpu.sId), Rel(g_gpu.uId), Rel(g_gpu.id);
      const UINT less = f.n[0][0] / 2;
      MakeBuf(f.Dev(), less * 4, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0, &g_gpu.id);
      ViewU(f.Dev(), g_gpu.id, DXGI_FORMAT_R32_UINT, less, &g_gpu.uId), ViewS(f.Dev(), g_gpu.id, DXGI_FORMAT_R32_UINT, less, &g_gpu.sId);
    }
    p.set();
    f.Off(), f.Off();
    const std::vector<uint8_t> want = f.Off();
    f.Serve();
    g_acc = Acc{};
    worst = 0;
    for (int i = 0; i < 70; ++i) worst = std::max(worst, i % 10 ? (f.Run(1), size_t{0}) : Differ(f.Run(1), want));
    see(g_acc.gpu[1] > 0 && g_acc.v[0].cut > 0 && worst == 0 && f.stateKept, std::string("planted: ") + p.what + ": refused by the shader, the image the packed trees'");
    p.back();
    f.Run(3);
  }
  Rel(g_gpu.sId), Rel(g_gpu.uId), Rel(g_gpu.id), g_gpu.room = 0;
  see(Room(f.Dev(), 30000) && g_gpu.room == kMinTrees && Room(f.Dev(), 450000) && g_gpu.room == 2 * kMinTrees && !Room(f.Dev(), 9000000) && g_gpu.room == 2 * kMinTrees, "its list grows with the trees, to a limit");
  see(f.Serve() && Differ(f.Run(1), ref) == 0, "... and goes on with the larger one");
  {  // flight 20261217-0901: batches known as large have become empty
    const uint32_t none[15] = {};
    f.Run(130);  // the refusals above read back
    for (auto* a : f.args) f.Ctx()->UpdateSubresource(a, 0, nullptr, none, 0, 0);
    for (int v = 0; v < 2; ++v)
      for (int b = 0; b < kBatches; ++b) poke(f.cnts[v], f.Bucket(b), 0);
    g_acc = Acc{};
    f.Run(3);
    const uint64_t cut = f.Cuts();
    f.Run(130);
    see(cut > 0 && g_acc.gpu[0] > 0 && g_acc.gpu[1] == 0 && !g_fault.load() && f.stateKept, "large batches that become empty: nothing to draw, and not counted as refused");
    f.Lists();
    see(f.Serve() && Differ(f.Run(1), ref) == 0, "... and culled again when the trees are back");
  }

  // not for this draw
  for (int k = 0; k < 2; ++k) {
    auto& cand = *bbpk::g_cands[bbpk::g_vs[0].cand];
    if (k) bbpk::g_scan.psDepth = 1, bbpk::g_psDepth = 1; else cand.cull = {};
    f.Run(2);
    g_acc = Acc{};
    const bool same = Differ(f.Run(2), ref) == 0;
    see(g_acc.v[0].why[kShader] == 2 * big && g_acc.v[0].cut == 0 && same, k ? "planted: a tree pixel shader that writes depth: not culled" : "planted: a vertex shader it does not know: not culled");
    bbpk::g_scan.psDepth = 0, bbpk::g_psDepth = 0, cand.cull = f.at;
  }
  {  // planted: the packing back to "one left, waiting for DCS's draws" (bb_pack.h EndRound, Q82): not committed, so no packed
     // draw and nothing culled, even with the candidate's place still noted; the cull follows again once the packing commits
    bbpk::VsEntry& v = bbpk::g_vs[0];
    const int c = v.cand;
    v.state = 0, v.todo = {c}, v.left.clear(), v.begun = false, v.proofs = 0, v.proven = true, v.used.clear();
    g_acc = Acc{};
    const uint64_t cuts = f.Cuts();
    const bool same = Differ(f.Run(1), ref) == 0;
    see(f.Cuts() == cuts && g_acc.v[0].cut + g_acc.v[1].cut == 0 && g_acc.v[0].why[kOk] == 0 && same,
        "planted: the packing not committed (one candidate left, waiting): nothing culled, the image DCS's");
    for (int i = 0; i < 200 && bbpk::g_vs[0].state != 2; ++i) f.Run(1);
    see(bbpk::g_vs[0].state == 2 && bbpk::g_vs[0].cand == c && f.Serve() && Differ(f.Run(1), ref) == 0,
        "... committed again on DCS's draws with trees: culled again, the same image");
  }
  g_mode = 2, g_gateOpen = false;
  f.Run(1);
  g_acc = Acc{};
  f.Run(3);
  see(f.Cuts() == 0 && g_acc.closed == 3, "mode 2, the gate shut: nothing culled, the frames counted");
  g_gateOpen = true;
  see(Differ(f.Run(3), ref) == 0 && f.Cuts() == 3 * std::min(big, f.Worth(1)), "mode 2, the gate open: culls");
  g_mode = 3, g_gateOpen = false;

  see(ClockAround(f) && f.stateKept, "the A/B's clock takes in the cull's dispatches and second draw with bit 5, not without it");

  Reset();  // a mission's
  see(g_boxes.empty() && f.Serve() && Differ(f.Run(1), ref) == 0, "a mission's reset: everything of the old scene dropped, then it culls again");
  see(!g_fault.load() && !g_latch.load() && f.stateKept, "up to here no fault and no latch");

  // a pixel shader and input layout not met before: packed until two of its batches were compared
  {
    const std::vector<ULONG> was = (Reset(), f.Run(1), Reset(), f.Refs());
    const auto prove = [&](const std::vector<uint8_t>& want, int frames, bool* early) {
      size_t bad = 0;
      g_acc = Acc{};
      for (int i = 0; i < frames && f.Cuts() < 2 && !g_latch.load(); ++i) {
        const uint64_t n = g_acc.checks[0] + g_acc.checks[1];
        bad = std::max(bad, Differ(f.Run(1), want));
        if (n < 2 && g_acc.v[0].cut + g_acc.v[1].cut && g_acc.checks[0] + g_acc.checks[1] < 2) *early = true;
      }
      return bad;
    };
    g_pairNeed = kPairChecks;
    bool early = false;
    size_t bad = prove(ref, 400, &early);
    see(!bad && !early && f.Cuts() >= 2 && g_pairN == 1 && g_pairs[0].good == 2 && g_acc.checks[0] + g_acc.checks[1] == 2 && f.stateKept,
        "a new pixel shader and input layout: nothing culled before two comparisons, the image the packed trees' all along");
    see(g_ck.w[8].t != nullptr, "... compared in copies of the targets");
    f.Run(130);
    see(!g_ck.w[8].t && !g_ck.w[0].t && !g_fault.load(), "... which are let go afterwards");

    ID3D11PixelShader *const first = f.ps, *other = nullptr, *deep = nullptr;
    std::string src = kForestPs;
    src.replace(src.find("% 11 < 3"), 8, "% 11 < 5");
    std::vector<uint8_t> code = bbpktest::Compile(src.c_str(), "ps_5_0");
    if (!code.empty()) f.Dev()->CreatePixelShader(code.data(), code.size(), nullptr, &other);
    src = kForestPs;  // its trees stand in front of everything, whatever the depth test would have said of the card
    src.replace(src.find("uint2 c : SV_Target2;"), 21, "uint2 c : SV_Target2; float z : SV_Depth;");
    src.replace(src.find("  return o;"), 11, "  o.z = .9 + i.pos.z * .1;\n  return o;");
    code = bbpktest::Compile(src.c_str(), "ps_5_0");
    if (!code.empty()) f.Dev()->CreatePixelShader(code.data(), code.size(), nullptr, &deep);
    see(other && deep && bbpk::PsWritesDepth(code.data(), code.size()) && !bbpk::g_scan.psDepth, "two more pixel shaders, one writes depth and the packing's scan does not know it");
    if (other && deep) {
      f.ps = other;
      const std::vector<uint8_t> want = (f.Off(), f.Off());
      early = false, g_acc = Acc{};
      bad = Differ(f.Run(1), want);
      const bool packed = !(g_acc.v[0].cut + g_acc.v[1].cut);
      bad = std::max(bad, prove(want, 400, &early));
      see(Differ(want, ref) > 0 && !bad && packed && !early && f.Cuts() >= 2 && g_pairN == 2 && g_pairs[1].good == 2, "another pixel shader: proves itself anew, then it is culled");
      f.ps = first, g_acc = Acc{};
      bad = Differ(f.Run(1), ref);
      see(!bad && g_acc.v[0].cut == big && g_pairN == 2, "... and the first one is culled on at once");

      f.ps = deep;
      const std::vector<uint8_t> front = (f.Off(), f.Off());
      early = false;
      bad = prove(front, 400, &early);
      see(Differ(front, ref) > 100 && !bad && !early && !f.Cuts() && g_latch.load() && g_acc.checkBad == 1, "planted: a pixel shader that writes depth, unknown to the scan: found before one batch was culled, DCS's image all along");
      g_pairNeed = 0;
      g_latch = nullptr;
      see(f.Serve() && Differ(f.Run(1), front) > 100, "... which without that proof would have been another image");
      g_pairNeed = kPairChecks;
      f.ps = first;
    }
    {  // the key off and on again in the same mission
      Reset();
      early = false;
      prove(ref, 400, &early);
      Stop();
      f.Run(2);
      Start(3);
      g_acc = Acc{};
      f.Serve();
      see(g_pairN == 1 && g_pairs[0].good == 2 && !(g_acc.checks[0] + g_acc.checks[1]) && f.Cuts() >= 2, "switched off and on: what was proven in this mission stays proven");
      g_pairs[0].cand += 1000;  // as if it had been proven with another of DCS's vertex shaders
      early = false, g_acc = Acc{};
      bad = prove(ref, 400, &early);
      see(!bad && !early && f.Cuts() >= 2 && g_pairN == 2 && g_pairs[1].good == 2, "planted: the pair proven with another vertex shader only: proves itself anew before it is culled");
    }
    Reset();
    f.Camera(true);  // the shaders refuse every batch: equal images, but they prove nothing
    const std::vector<uint8_t> want = (f.Off(), f.Off());
    early = false;
    bad = prove(want, 1200, &early);
    see(!bad && !f.Cuts() && !g_latch.load() && g_pairN == 1 && g_pairs[0].off && !g_pairs[0].good && g_pairs[0].tries == kPairTries, "refused batches prove nothing: after 64 tries the pair stays packed");
    f.Camera(false);
    f.Run(1);
    Reset();
    see(!g_pairN && f.Refs() == was, "a mission's reset lets go of the pairs, no reference left");
    if (other) other->Release();
    if (deep) deep->Release();
    g_pairNeed = 0;
    f.Serve();
  }

  // faults at three places: before DCS's draw, between, after
  for (int at = 1; at <= 4; ++at) {
    f.Serve();
    g_tripAt = at;
    if (at == 4) g_checkEvery = 1;
    std::vector<uint8_t> img;
    for (int i = 0; i < 40 && !g_fault.load(); ++i) img = f.Run(1);
    const bool same = Differ(img, ref) == 0, again = Differ(f.Run(2), ref) == 0;
    see(g_fault.load() && same && again && f.stateKept && !eshd::g_fault.load(), "planted: a fault at place " + std::to_string(at) + ": the packed trees that frame and after, DCS's state back, only the cull off");
    g_tripAt = 0, g_checkEvery = 0, g_fault = false;
    ReleaseLever();
    StartAll(f.Dev());
  }

  // behind DCS's draw, with a batch the shaders refused: only the second draw brings its trees
  f.Camera(true);
  f.Off(), f.Off();
  const std::vector<uint8_t> other = f.Off();
  f.Serve();
  f.Run(1);
  const std::vector<ULONG> held = f.Refs();
  f.Serve();
  g_tripAt = 3;
  bool whole = true;
  for (int i = 0; i < 40 && !g_fault.load(); ++i) whole = whole && Differ(f.Run(1), other) == 0;
  g_tripAt = 0;
  see(g_fault.load() && whole && f.stateKept, "planted: a fault behind a batch the shader refused: its trees are drawn all the same");
  f.Run(2);
  const std::vector<ULONG> now = f.Refs();
  bool gone = now.size() == held.size();
  for (size_t i = 0; gone && i < now.size(); ++i) gone = now[i] && now[i] <= held[i];  // one fewer: the pass's depth view, held while it runs
  see(gone, "planted: ... and nothing of DCS's is kept");
  g_fault = false;
  f.Camera(false);
  ReleaseLever();
  StartAll(f.Dev());

  // trees dropped that can be seen: the test and the identity check both find it
  ReleaseLever();
  g_plant = 1;
  StartAll(f.Dev());
  see(f.Serve() && Differ(f.Run(1), ref) > 100, "planted: the shader drops trees that can be seen: the image differs");
  g_checkEvery = 2;
  for (int i = 0; i < 200 && !g_latch.load(); ++i) f.Run(1);
  see(g_latch.load() && g_acc.checkBad == 1 && g_acc.controlBad == 0, "planted: ... the identity check finds it and latches the cull off");
  g_acc = Acc{};
  see(Differ(f.Run(2), ref) == 0 && f.Cuts() == 0, "planted: ... from then on the packed trees");
  g_plant = 0, g_checkEvery = 0;

  // the spread's own part behind a culled draw faults: everything of DCS's back as well, the trees drawn; that whole hook is off from then on
  f.Camera(true);
  ReleaseLever();
  StartAll(f.Dev());
  f.Serve();
  g_tripAt = 5;
  bool there = true;
  for (int i = 0; i < 40 && !eshd::g_fault.load(); ++i) there = there && Differ(f.Run(1), other) == 0;
  g_tripAt = 0;
  see(eshd::g_fault.load() && there && f.stateKept, "planted: a fault in the spread's hook behind a refused batch: its trees drawn, DCS's state back");
  f.Camera(false);
  eshd::g_fault = false, vbsp::g_disabled = false, bbpk::g_off = 0;

  vbsp::ReleaseAll();
  see(!g_ready.load() && !g_gpu.id && !g_gpu.cs[0][0] && !g_gpu.cs[1][0] && g_boxes.empty() && !g_depth[0].v && !g_latch.load(), "the levers' release lets go of everything");
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
}

// The tree shaders the cull knows, and what the log says when it does nothing.
void KnownPure() {
  const std::set<uint64_t> all(std::begin(kVs47), std::end(kVs47));
  size_t n = 0;
  for (uint64_t h : all) n += SlotsOfVs(h).records == 4 && SlotsOfVs(h).counts == 7;
  Check(n == 5 && all.size() == 5 && std::size(kVs47) == 5, "tcull: the five tree shaders compared on the GPU, each with its slots");
  std::set<uint64_t> old;
  bool same = true;
  for (const Vs41& v : kVs41) old.insert(v.code), same = same && SlotsOfVs(v.code).records == 2 && SlotsOfVs(v.code).counts == v.counts && SlotsOfVs(v.code).st4 && CardKin(v.code) == v.kin;
  Check(old.size() == 12 && same && !CardKin(*all.begin()) && !SlotsOfVs(*all.begin()).st4, "tcull: speedtree4.1's twelve, each with its slots and kin");
  Check(!SlotsOfVs(0) && !SlotsOfVs(0x5a3b232f40d59eb6ull) && !SlotsOfVs(0x90ad553c25d8a9d4ull) && !SlotsOfVs(0x93533184b00ea337ull) && !SlotsOfVs(0xd5575920a720ecf5ull),
        "tcull: not known: none, the one for moving trees, one not compared, one of speedtree4.1 for another pass, one bit off");
  const auto is = [](const std::string& s, const char* start) { return s.rfind(start, 0) == 0; };
  Acc a;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "idle: no packed"), "tcull status: nothing seen");
  a.unsettled = 1;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "NOT CULLING: the packing has not settled"), "tcull status: the packing still compares shaders");
  a.unsettled = 0;
  a.otherPasses = 400, a.views = false;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "idle: the views are not told apart (not all four seen yet, "), "tcull status: trees drawn, but no view known");
  a.views = true;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "idle: no packed"), "tcull status: trees in the focus views only");
  a.treeFrames = 100, a.v[0].why[kFew] = 5;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "idle: no batch"), "tcull status: small batches only");
  a.v[1].why[kOk] = 9, a.closed = 100;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "waiting"), "tcull status: the gate shut");
  a.closed = 0;
  Check(is(LeverStatus(a, nullptr, false, 0, 0), "NOT CULLING YET") && is(LeverStatus(a, nullptr, false, 0, 1), "NOT CULLING: no pair"), "tcull status: no pair proven yet; given up");
  a.v[1].why[kShader] = 3;
  Check(is(LeverStatus(a, nullptr, false, 1, 0), "NOT CULLING: the packing draws") && is(LeverStatus(a, nullptr, true, 1, 0), "NOT CULLING: a tree pixel"), "tcull status: flight 1245's case: said, as a pixel shader with depth is");
  a.cutFrames = 1;
  Check(is(LeverStatus(a, nullptr, false, 1, 0), "culling, but") && is(LeverStatus(a, "x", false, 1, 0), "OFF for this session: x"), "tcull status: some culled, some not; latched off");
  a.v[1].why[kShader] = 0;
  Check(LeverStatus(a, nullptr, false, 1, 0) == "culling", "tcull status: culling");
}
// The shader's lists in DCS's other three places; and candidates that stream the same vertices as DCS's shader, met before it.
void Slots(const char* dev) {
  const VsSlots at[] = {{4, 8}, {3, 6}, {3, 7}, {4, 7}};  // the last: a shader it does not know (flight 20261217-1245)
  for (int k = 0; k < 4; ++k) {
    Keep keep;
    Rig g;
    if (!g.Make()) return QvSkip("tcull slots: no device or no compiler\n");
    auto made = std::make_unique<Forest>(g, false, nullptr);
    Forest& f = *made;
    f.at = at[k];
    if (!f.Make()) return QvSkip("tcull slots: the forest could not be made\n");
    g_quadFrame = 1;
    eshd::g_ctx = f.Ctx(), eshd::g_dev = f.Dev();
    for (int i = 0; i < eshd::kDkCount; ++i) eshd::g_slot[i] = DcsQv_ContextSlot(eshd::kDkNames[i]);
    eshd::g_stopping = false, eshd::g_fault = false;
    ptiming::g_topTid = GetCurrentThreadId();
    void* pass = &f.gb;
    eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass", eshd::g_passSsao[pass] = false;
    vbsp::g_disabled = false, vbsp::g_resetReq = false;
    vbsp::ReleaseAll();
    vbsp::g_passes = 1, vbsp::g_timing = 0;
    g_testVs = k == 3 ? 0 : VsCode(f.blob.data(), f.blob.size());
    g_testSlots = at[k];
    g_pairNeed = kPairChecks, g_floorTrees = 4000, g_drawTrees = 1000;
    const bool in = bbpk::InjectCandidates(f.Dev(), {g.r.vsDecoy, f.blob}, {16});
    vbsp::g_stride = 256, vbsp::g_packK = 16;
    g_acc = Acc{}, g_frame = ~0ull, g_seq = 0;
    const bool ready = in && !StartAll(f.Dev());
    const uint64_t p0 = bbpk::c_packed.load();
    for (int i = 0; i < 100 && bbpk::c_packed.load() < p0 + 48; ++i) f.Run(1);
    const std::vector<uint8_t> ref = f.Run(1);
    const std::vector<ULONG> was = (f.Run(1), f.Refs());
    int cand = -1;
    for (const auto& v : bbpk::g_vs) cand = std::max(cand, v.cand);
    Start(3);
    size_t bad = 0;
    for (int i = 0; i < 300 && (k == 3 ? i < 60 : f.Cuts() < 40); ++i) bad = std::max(bad, Differ(f.Run(1), ref));
    const std::string st = LeverStatus(g_acc, g_latch.load(), false, g_pairsProven.load(), g_pairsGiven.load());
    const bool calm = ready && !bad && f.stateKept && !g_fault.load() && !g_latch.load();
    if (k == 3) {
      Check(calm && cand == 1 && !f.Cuts() && g_acc.v[0].why[kShader] > 0 && st.rfind("NOT CULLING: the packing draws with", 0) == 0,
            "tcull slots: planted, flight 1245: the packing's shader is not known: nothing culled, and the status says why");
    } else {
      Check(calm && f.Cuts() >= 40 && g_pairsProven == 1 && st == "culling",
            ("tcull slots (" + std::string(dev) + "): records at t" + std::to_string(at[k].records) + ", counts at t" + std::to_string(at[k].counts) + ": proven, culled, bit for bit, every slot back").c_str());
      f.Run(140);
      Check(g_acc.gpu[1] == 0 && g_acc.gpu[3] < g_acc.gpu[2] && g_acc.gpu[3] > 0, "tcull slots: ... trees dropped, no batch refused");
      Stop(), f.Run(1), Reset(), f.Run(2);
    }
    if (k < 3) {  // planted: the wrong place for the counts: the shader must refuse, never draw another image
      Reset();
      g_testSlots = {at[k].records, at[k].counts == 8 ? 7 : at[k].counts + 1};
      bbpk::g_cands.back()->cull = g_testSlots;
      Start(3);
      g_acc = Acc{}, bad = 0;
      for (int i = 0; i < 200; ++i) bad = std::max(bad, Differ(f.Run(1), ref));
      Check(!bad && !f.Cuts() && f.stateKept && !g_fault.load() && !g_pairsProven.load(), "tcull slots: planted: the wrong slot for the counts: never proven, never culled, the image as it was");
    }
    vbsp::ReleaseAll();
    eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  }
}

// The smaller far meshes ([D3D] BillboardSmallMeshes): the packing and the cull against DCS's own draw without any hook of ours at work,
// over many cameras. With DCS's own twelve 4.1 shaders out of the installed maps' caches where this PC has them, every output of theirs in the
// targets and all maps' tree shaders as candidates, as the engine has them in flight.
// Five cases a part (0 to 2), each part a group (qv_shard.h): the test's own three and two of DCS's, then five and the rest.
constexpr int kSmallParts = 3;
void Small(int part) {
  struct Case {
    std::string name;
    int mesh;
    uint64_t code;  // 0: the test's own shader
    bool st4;
  };
  std::vector<Case> cases = {{"eight vertices", 1, 0, false}, {"one card a draw, speedtree5.1", 2, 0, false}, {"one card a draw, speedtree4.1", 2, 0, true}};
  std::vector<std::vector<uint8_t>> all;
  {
    Keep keep;
    Rig g;
    if (!g.Make()) return QvSkip("tcull small: no device or no compiler\n");
    const std::wstring root = dcsinstall::Root();
    vbsp::ReleaseAll();
    bbpk::g_metaDir = L"C:\\none\\", bbpk::g_installRoot = root;
    if (!root.empty()) bbpk::Scan(g.r.w.d);
    for (const auto& c : bbpk::g_cands) all.push_back(c->blob);
    vbsp::ReleaseAll();
    bbpk::g_metaDir.clear(), bbpk::g_installRoot.clear();
  }
  const auto blobOf = [&](uint64_t code) {
    for (const auto& b : all)
      if (VsCode(b.data(), b.size()) == code) return b;
    return std::vector<uint8_t>();
  };
  size_t have = 0;
  for (const Vs41& v : kVs41)
    if (!blobOf(v.code).empty()) ++have, cases.push_back({"DCS's 4.1 shader " + std::to_string(cases.size() - 2), 2, v.code, true});
  if (!part && !have) QvSkip("tcull small: no speedtree4.1 shaders of DCS's on this PC\n");
  if (!part && have) Check(have == std::size(kVs41), "tcull small: all twelve of speedtree4.1's shaders are in the installed maps' caches");
  const size_t end = part == kSmallParts - 1 ? cases.size() : (std::min<size_t>)(cases.size(), part * 5ull + 5);
  for (size_t i = part * 5ull; i < end; ++i) {
    const Case& k = cases[i];
    Keep keep;
    Rig g;
    if (!g.Make()) return;
    auto made = std::make_unique<Forest>(g, false, nullptr);
    Forest& f = *made;
    f.mesh = k.mesh;
    if (k.code) f.dcs = blobOf(k.code), f.at = SlotsOfVs(k.code), f.outs = CardKin(k.code) < 3 ? 1 : CardKin(k.code) - 1;
    else if (k.st4) f.at = {2, 5, true};
    if (!f.Make()) return Check(false, "tcull small: the forest");
    g_quadFrame = 1;
    eshd::g_ctx = f.Ctx(), eshd::g_dev = f.Dev();
    for (int i = 0; i < eshd::kDkCount; ++i) eshd::g_slot[i] = DcsQv_ContextSlot(eshd::kDkNames[i]);
    eshd::g_stopping = false, eshd::g_fault = false;
    ptiming::g_topTid = GetCurrentThreadId();
    void* pass = &f.gb;
    eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass", eshd::g_passSsao[pass] = false;
    vbsp::g_disabled = false, vbsp::g_resetReq = false;
    vbsp::ReleaseAll();
    vbsp::g_passes = 1, vbsp::g_timing = 0, vbsp::g_small = true;
    g_testVs = k.code ? 0 : VsCode(f.blob.data(), f.blob.size()), g_testSlots = f.at;
    g_pairNeed = kPairChecks, g_floorTrees = 4000, g_drawTrees = 1000;
    const auto see = [&](bool ok, const std::string& what) {
      Check(ok, ("tcull small (" + k.name + "): " + what).c_str());
      if (!ok) printf("  %s latch=%s\n", LeverLine(g_acc, "test", g_mode, 1, 0, 1e9).c_str(), g_latch.load() ? g_latch.load() : "-");
    };
    const std::vector<std::vector<uint8_t>> cands = k.code ? all : std::vector<std::vector<uint8_t>>{g.r.vsDecoy, f.blob};
    if (!bbpk::InjectCandidates(f.Dev(), cands, {16})) { see(false, "the candidates"); continue; }
    g_acc = Acc{}, g_frame = ~0ull, g_seq = 0;
    const int last = 36;
    const auto way = [&](const std::vector<std::vector<uint8_t>>* want) {  // the images of the way, or how many differ
      std::vector<std::vector<uint8_t>> img;
      size_t bad = 0;
      for (int s = 0; s <= last; ++s) {
        f.Step(s);
        img.push_back(f.Run(1));
        if (want && Differ(img.back(), (*want)[s])) ++bad;
      }
      return std::make_pair(std::move(img), bad);
    };
    vbsp::g_stride = 0, vbsp::g_packK = 0;
    f.Run(2);
    const std::vector<std::vector<uint8_t>> own = way(nullptr).first;
    size_t moved = 0, lit = 0;
    for (int s = 1; s <= last; ++s) moved += Differ(own[s], own[s - 1]) != 0;
    for (size_t i = 3; i < static_cast<size_t>(f.W) * f.H * 4; i += 4) lit += own[0][i] != 0;
    f.Step(0);
    const std::vector<uint8_t> bare = f.Bare();
    see(moved == static_cast<size_t>(last) && Differ(bare, own[0]) > 20000, "DCS's own draws: every camera another image, with trees in it");

    vbsp::g_small = false, vbsp::g_stride = 256, vbsp::g_packK = 16;
    const uint64_t seen0 = vbsp::c_drawsSeen.load();
    see(way(&own).second == 0 && vbsp::c_drawsSeen.load() == seen0 && bbpk::g_vs.empty(), "key 0: none of these draws is taken");
    vbsp::g_small = true;
    const uint64_t p0 = bbpk::c_packed.load();
    int frames = 0;
    size_t bad = 0;
    for (; frames < 400 && bbpk::c_packed.load() < p0 + 200; ++frames) f.Step(frames % (last + 1)), bad += Differ(f.Run(1), own[frames % (last + 1)]) != 0;
    int took = -1;
    bool only = false;
    for (const auto& v : bbpk::g_vs) took = std::max(took, v.cand), only = only || v.cardsOnly;
    const uint64_t code = took < 0 ? 0 : bbpk::g_cands[took]->vsCode;
    printf("  small (%s): %zu candidates; packed after %d frames with #%d, code %016llx%s; lit %zu\n", k.name.c_str(), cands.size(), frames, took, static_cast<unsigned long long>(code), only ? ", for cards only" : "", lit);
    see(bbpk::c_packed.load() >= p0 + 200 && !bad, "the packing takes them, DCS's image all along");
    see(k.code ? code && CardKin(code) == CardKin(k.code) : took == 1, "... with DCS's shader or one of its kin");
    const auto packed = way(&own);
    see(packed.second == 0 && f.stateKept && !bbpk::Off() && bbpk::g_argsOk.load() > 0 && !bbpk::g_argsFail.load() && !bbpk::g_meshFail.load(), "packed: every target, depth and stencil DCS's own bit for bit, " + std::to_string(last + 1) + " cameras; arguments and meshes checked");
    if (k.code) {  // CardKin: each of the kin in the packed draw gives DCS's own image, every output of the shader in it
      int kin = 0;
      size_t off = 0;
      for (size_t i = 0; i < bbpk::g_cands.size(); ++i) {
        if (!bbpk::g_cands[i]->kin || bbpk::g_cands[i]->kin != CardKin(k.code)) continue;
        for (auto& v : bbpk::g_vs)
          if (v.state == 2) v.cand = static_cast<int>(i);
        off += way(&own).second, ++kin;
      }
      for (auto& v : bbpk::g_vs)
        if (v.state == 2) v.cand = took;
      see(kin >= 2 && !off, "each of its " + std::to_string(kin) + " kin draws DCS's own image");
    }

    if (k.code) {  // CardKin holds for cards only: a mesh that is not known as cards stays DCS's
      for (auto& m : bbpk::g_meshes_) m.cards = 0;
      const uint64_t p1 = bbpk::c_packed.load();
      see(way(&own).second == 0 && only && bbpk::c_packed.load() == p1, "planted: meshes that are not cards: not packed, DCS's image");
      for (auto& m : bbpk::g_meshes_) m.cards = 1;
    }

    f.Step(0);
    see(!StartAll(f.Dev()), "the cull starts");
    Start(3);
    for (int i = 0; i < 400 && f.Cuts() < 2; ++i) bad += Differ(f.Run(1), own[0]) != 0;
    see(f.Cuts() >= 2 && !bad && g_pairsProven > 0, "proven by its own comparison, then culled");
    g_acc = Acc{};
    const auto culled = way(&own);
    see(culled.second == 0 && g_acc.v[0].cut >= 2ull * last && g_acc.v[1].cut >= 2ull * last && f.stateKept, "culled: DCS's own image bit for bit, " + std::to_string(last + 1) + " cameras");
    f.Step(0), f.Run(140);
    printf("  %s\n", LeverLine(g_acc, "small", 3, 1, 0, 1e9).c_str());
    see(g_acc.gpu[0] > 0 && !g_acc.gpu[1] && g_acc.gpu[3] > 0 && g_acc.gpu[3] < g_acc.gpu[2] && !g_latch.load() && !g_fault.load(), "trees dropped, no batch refused, no latch");
    if (k.st4) {  // the bounds are the shader's own: with those of speedtree5.1's flat card trees go missing
      g_pairNeed = 0;
      ReleaseLever();
      g_plant = 4;
      StartAll(f.Dev());
      f.Serve();
      size_t gone = way(&own).second;
      see(gone > 0, "planted: speedtree5.1's pull for the flat card: trees that can be seen are missing (" + std::to_string(gone) + " images)");
      ReleaseLever();
      g_plant = 0;
      auto& cand = *bbpk::g_cands[took];
      const VsSlots was = cand.cull;
      cand.cull.st4 = false;  // planted: taken for a 5.1 shader: another bucket's row
      StartAll(f.Dev());
      g_acc = Acc{};
      f.Step(0), f.Serve();
      see(way(&own).second == 0 && (f.Run(140), g_acc.gpu[1] > 0 && !g_acc.gpu[3]), "planted: taken for a shader of speedtree5.1: refused, DCS's image");
      cand.cull = was;
    }
    Stop(), f.Run(1);
    vbsp::ReleaseAll();
    eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  }
}

void RunLever() {
  GatePure();
  KnownPure();
  Slots("WARP");
  Lever("WARP", false);
}
void RunLeverEight() { Lever("WARP, eight vertices", false, nullptr, 1); }
void RunLeverTwo() { Lever("WARP, speedtree4.1's two draws", false, nullptr, 2, true); }
void RunLeverGpu() {
  estest::g_hardware = true;
  Lever("GPU", true);
  estest::g_hardware = false;
}
// QV_TCULL_SWAP=OTHER_VS.dxbc: what the packing draws if it takes another shader of DCS's than the one DCS draws with (it takes the first
// that streams 64 trees of one draw alike). DCS's own draw without any hook of ours at work, against the packed draw with the same
// shader (the control) and with the other, over many cameras: how many samples of each target and of the depth differ. No verdict.
void Swap(const Recorded& real, const std::string& other) {
  Keep keep;
  Rig g;
  if (!g.Make()) return QvSkip("tcull swap: no device or no compiler\n");
  auto made = std::make_unique<Forest>(g, false, &real);
  Forest& f = *made;
  f.at = VsKnown(real.vs.data(), real.vs.size());
  if (!f.Make()) return QvSkip("tcull swap: the forest could not be made\n");
  g_quadFrame = 1;
  eshd::g_ctx = f.Ctx(), eshd::g_dev = f.Dev();
  for (int i = 0; i < eshd::kDkCount; ++i) eshd::g_slot[i] = DcsQv_ContextSlot(eshd::kDkNames[i]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  void* pass = &f.gb;
  eshd::g_passLabel[pass] = "GBufferPassData:GBufferPass", eshd::g_passSsao[pass] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 1, vbsp::g_timing = 0;
  std::vector<std::vector<uint8_t>> cands{g.r.vsDecoy, f.blob, FileOf(other)};
  int ownAt = 1, otherAt = 2;
  const char* all = getenv("QV_TCULL_ALL");  // a folder of DCS's shaders: all of them candidates, the other one first
  if (all) {
    cands = {FileOf(other)}, ownAt = -1, otherAt = 0;
    for (std::vector<uint8_t>& b : AllOf(all)) {
      if (b == cands[0]) continue;
      if (b == f.blob) ownAt = static_cast<int>(cands.size());
      cands.push_back(std::move(b));
    }
  }
  if (ownAt < 0 || !bbpk::InjectCandidates(f.Dev(), cands, {16})) return Check(false, "tcull swap: the candidates");
  vbsp::g_stride = 256, vbsp::g_packK = 16;
  int frames = 0;
  for (; frames < 400 && bbpk::c_packed.load() < 48; ++frames) f.Step(frames % 40), f.Run(1);
  for (const std::string& s : vbsp::g_notes)
    if (s.find("identified by output") != std::string::npos || s.find("different code") != std::string::npos) printf("  %s\n", s.c_str());
  const int last = 40;
  std::vector<std::vector<uint8_t>> img[3];
  uint64_t packed[3] = {};
  int took = -1;
  for (const auto& v : bbpk::g_vs) took = v.cand;
  const bool right = took >= 0 && bbpk::CodeKey(cands[took]) == bbpk::CodeKey(f.blob);
  printf("  swap: %zu candidates; taken after %d frames: #%d, DCS's own is #%d: %s\n", cands.size(), frames, took, ownAt, right ? "the same code" : "WRONG");
  Check(right, "tcull swap: the packing by itself takes DCS's own shader");
  for (int k = 0; k < 3; ++k) {
    vbsp::g_stride = k ? 256 : 0, vbsp::g_packK = k ? 16 : 0;
    for (auto& v : bbpk::g_vs)
      if (v.state == 2) v.cand = k == 2 ? otherAt : took;
    f.Run(4);
    const uint64_t p0 = bbpk::c_packed.load();
    for (int s = 0; s <= last; ++s) f.Step(s), img[k].push_back(f.Run(1));
    packed[k] = bbpk::c_packed.load() - p0;
  }
  printf("  swap: the packing by itself took candidate %d; packed draws: hook off %llu, own %llu, other %llu\n", took, static_cast<unsigned long long>(packed[0]), static_cast<unsigned long long>(packed[1]),
         static_cast<unsigned long long>(packed[2]));
  const size_t px = static_cast<size_t>(f.W) * f.H;
  for (int k = 1; k < 3; ++k) {
    uint64_t n[8] = {}, any = 0, anyColour = 0, images = 0, trees = 0;
    int big = 0;
    float deep = 0;
    for (size_t s = 0; s < img[0].size(); ++s) {
      size_t at = 0;
      for (int v = 0; v < 2; ++v) {
        std::vector<uint8_t> hit(px);
        for (int q = 0; q <= f.nrt; ++q) {
          const size_t size = q < f.nrt ? f.px[q] : 5;
          for (size_t i = 0; i < px; ++i, at += size) {
            const uint8_t *a = &img[0][s][at], *b = &img[k][s][at];
            if (!q) trees += a[3] != 0;
            if (!memcmp(a, b, size)) continue;
            ++n[q], hit[i] |= q < f.nrt ? 1 : 2;
            if (q < 4)
              for (size_t y = 0; y < size; ++y) big = std::max(big, std::abs(a[y] - b[y]));
            if (q == f.nrt) {
              float x, y;
              memcpy(&x, a, 4), memcpy(&y, b, 4), deep = std::max(deep, std::fabs(x - y) / std::max(x, 1e-12f));
            }
          }
        }
        uint64_t h = 0;
        for (uint8_t x : hit) h += x != 0, anyColour += x & 1;
        any += h, images += h != 0;
      }
    }
    {  // the motion (the last target, two half floats): DCS's own and the packed draw's
      double own = 0, off = 0;
      uint64_t c = 0, lost = 0;
      const auto half = [](const uint8_t* p) {
        uint16_t h;
        memcpy(&h, p, 2);
        const int e = h >> 10 & 31;
        const double x = e ? std::ldexp(1024.0 + (h & 1023), e - 25) : std::ldexp(h & 1023, -24);
        return h >> 15 ? -x : x;
      };
      const size_t view = img[0][0].size() / 2, at = view - px * 5 - px * 4;
      for (size_t s = 0; s < img[0].size(); ++s)
        for (int v = 0; v < 2; ++v)
          for (size_t i = 0; i < px; ++i) {
            const uint8_t *a = &img[0][s][v * view + at + i * 4], *b = &img[k][s][v * view + at + i * 4];
            const double x = half(a), y = half(a + 2), d = std::hypot(x - half(b), y - half(b + 2));
            if (!img[0][s][v * view + i * 4 + 3]) continue;
            ++c, own += std::hypot(x, y), off += d, lost += d * f.W / 2 > .1;
          }
      printf("  swap: motion: mean of DCS's own %.4g, mean error %.4g, pixels off by over 0.1 of a pixel's width %llu of %llu\n", own / std::max<uint64_t>(c, 1), off / std::max<uint64_t>(c, 1), static_cast<unsigned long long>(lost), static_cast<unsigned long long>(c));
    }
    printf("  swap: DCS's own draw against the packed draw with %s: %llu of %zu eye images differ; pixels that differ %llu (colour %llu, depth or stencil %llu) of %llu with a tree; by target %llu %llu %llu %llu %llu %llu; "
           "largest step of an 8-bit colour %d, of the depth %.3g of itself\n",
           k == 1 ? "DCS's shader" : "the OTHER shader", static_cast<unsigned long long>(images), img[0].size() * 2, static_cast<unsigned long long>(any), static_cast<unsigned long long>(anyColour),
           static_cast<unsigned long long>(n[f.nrt]), static_cast<unsigned long long>(trees), static_cast<unsigned long long>(n[0]), static_cast<unsigned long long>(n[1]), static_cast<unsigned long long>(n[2]),
           static_cast<unsigned long long>(n[3]), static_cast<unsigned long long>(n[4]), static_cast<unsigned long long>(n[5]), big, deep);
  }
  Check(img[1] == img[0], "tcull swap: DCS's own draw and the packed draw: every byte of every target equal");
  Check(!packed[0] && packed[1] && packed[2], "tcull swap: drawn without the packing, with DCS's shader packed, with the other packed");
  vbsp::ReleaseAll();
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
}
void RunLeverReal(const std::string& spec, bool warp) {
  auto r = std::make_unique<Recorded>();
  if (!r->Load(spec)) return Check(false, "tcull lever: QV_TCULL_REAL: the files could not be read");
  Check(VsKnown(r->vs.data(), r->vs.size()) && !bbpk::PsWritesDepth(r->ps.data(), r->ps.size()), "tcull lever: DCS's own tree shader is the one it knows, its pixel shader writes no depth");
  printf("  trees: %u + %u, %u + %u, views of %u x %u\n", r->v[0].n[0], r->v[0].n[1], r->v[1].n[0], r->v[1].n[1], r->w, r->h);
  if (const char* grass = getenv("QV_TCULL_GRASS")) r->grass = FileOf(grass);
  estest::g_hardware = !warp;
  if (const char* other = getenv("QV_TCULL_SWAP")) return Swap(*r, other), static_cast<void>(estest::g_hardware = false);
  Lever(warp ? "DCS's trees, WARP" : "DCS's trees, GPU", false, r.get());
  estest::g_hardware = false;
}
}  // namespace tculltest
