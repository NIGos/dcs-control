// Offline proof of the per-eye single pass, terrain stage (docs/research/R152_per_eye_single_pass.md).
//
//   pep_exact vs <vs blobs> <pairs dir> <rules> [-dev warp|hw|both] [-cases N] [-seed S]
//       DCS's terrain vertex shaders against their clones (pep::PatchVsDualPosition), every output of every vertex by
//       stream output: the clone's own outputs against the stock shader with the periphery's TerrainContext, its
//       second position against the stock shader's position with the FOCUS's TerrainContext. Real per-view buffers
//       of DCS frames (pep_pairs.py); the other inputs random, shaped by the rules file. Bits, no tolerance.
//   pep_exact render <capture run> <pairs dir> <shader dir> <rules> [-dev warp|hw] [-pair TAG] [-frames N]
//       Captured terrain draws (index buffers and arguments of a levers capture) drawn with DCS's shaders twice:
//       stock (periphery pass, focus pass, each its own constants) and merged (one draw for both views, the focus
//       pass skipping what was merged and compositing it; pept::EyePlan decides), and every target compared: the
//       G-buffer slices, motion vectors, depth, stencil, both views. Frame 1 has no prediction (all stock), later
//       frames merge; one frame changes the focus list on purpose (the plan must replay, still exact). On WARP the
//       merged draw is emulated by two draws of the SAME clones (view 1: the clone with its two position outputs
//       swapped, the pixel clone told its view by a constant); on an NVIDIA GPU it is real single-pass stereo.
//   pep_exact predict <pairs dir>
//       The focus constants of frame 1 predicted from frame 0's focus and frame 1's periphery (pept::PredictFocus),
//       against DCS's frame-1 upload (pept::VerifyFocus), per census eye; the jitter centre taken from the focus
//       (the table's hit case).
// Exit 0 = every comparison identical. Not part of the module; build: build.ps1 (one translation unit).
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#define DCSQV_PEP_NO_RUNTIME
#include "../../src/per_eye_pass.h"
#include "../../src/pep_terrain_d3d.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

using pept::Ref;

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
static std::vector<uint8_t> ReadAll(const std::string& f) {
  std::vector<uint8_t> b;
  FILE* fp = nullptr;
  if (fopen_s(&fp, f.c_str(), "rb") || !fp) return b;
  fseek(fp, 0, SEEK_END);
  const long n = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  b.resize(n > 0 ? n : 0);
  if (n > 0 && fread(b.data(), 1, n, fp) != static_cast<size_t>(n)) b.clear();
  fclose(fp);
  return b;
}
static std::vector<std::string> ListDir(const std::string& dir, const char* pattern) {
  std::vector<std::string> v;
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((dir + "\\" + pattern).c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return v;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back(dir + "\\" + fd.cFileName);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  std::sort(v.begin(), v.end());
  return v;
}
static std::vector<std::string> ListBlobs(const std::string& path) {
  const DWORD a = GetFileAttributesA(path.c_str());
  if (a == INVALID_FILE_ATTRIBUTES) return {};
  if (a & FILE_ATTRIBUTE_DIRECTORY) return ListDir(path, "*.dxbc");
  if (path.size() > 4 && path.substr(path.size() - 4) == ".txt") {
    std::vector<std::string> v;
    const std::vector<uint8_t> b = ReadAll(path);
    std::istringstream is(std::string(b.begin(), b.end()));
    std::string l;
    while (std::getline(is, l)) {
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      if (!l.empty()) v.push_back(l);
    }
    return v;
  }
  return {path};
}
static std::string BaseId(const std::string& f) {
  const size_t s = f.find_last_of("\\/") + 1, e = f.find('.', s);
  return f.substr(s, e == std::string::npos ? std::string::npos : e - s);
}

// ---------------------------------------------------------------------------
// Census pairs: the per-view buffers of one eye of one frame
// ---------------------------------------------------------------------------
struct Pair {
  std::string tag;  // <scene>_f<frame>_<eye>
  std::vector<uint8_t> p[pept::kSlots], f[pept::kSlots];
  bool ok() const { return p[7].size() && p[10].size() && p[11].size() == 2176 && f[7].size() && f[10].size() && f[11].size() == 2176; }
};
static std::vector<Pair> LoadPairs(const std::string& dir) {
  std::map<std::string, Pair> m;
  for (const std::string& f : ListDir(dir, "*.bin")) {
    const std::string n = BaseId(f);  // <tag>_f<fr>_<eye>_<P|F>_b<slot>
    const size_t b = n.rfind("_b"), c = n.rfind('_', b - 1);
    if (b == std::string::npos || c == std::string::npos) continue;
    const std::string tag = n.substr(0, c);
    const char cls = n[c + 1];
    const int slot = atoi(n.c_str() + b + 2);
    if (slot < 0 || slot >= static_cast<int>(pept::kSlots)) continue;
    Pair& p = m[tag];
    p.tag = tag;
    (cls == 'P' ? p.p : p.f)[slot] = ReadAll(f);
  }
  std::vector<Pair> v;
  for (auto& kv : m)
    if (kv.second.ok()) v.push_back(kv.second);
  return v;
}
// Rows that differ between a periphery and its focus in any pair, with the components that differ: the per-view rows.
static std::vector<pep::ViewRow> PerViewRows(const std::vector<Pair>& pairs, uint32_t slot) {
  std::map<uint32_t, uint32_t> rows;
  for (const Pair& p : pairs) {
    const size_t n = std::min(p.p[slot].size(), p.f[slot].size()) / 16;
    for (size_t r = 0; r < n; ++r)
      for (uint32_t c = 0; c < 4; ++c)
        if (memcmp(&p.p[slot][16 * r + 4 * c], &p.f[slot][16 * r + 4 * c], 4)) rows[static_cast<uint32_t>(r)] |= 1u << c;
  }
  std::vector<pep::ViewRow> v;
  for (const auto& kv : rows) v.push_back({kv.first, kv.second});
  return v;
}

// ---------------------------------------------------------------------------
// Input shaping (the rules file; sx_equiv's format)
// ---------------------------------------------------------------------------
struct Rule {
  char kind = 'r';
  std::string name, gen;
  int word = -1;
  double a = 0, b = 0;
};
static std::vector<Rule> g_rules;
static bool LoadRules(const std::string& f) {
  const std::vector<uint8_t> b = ReadAll(f);
  if (b.empty()) return false;
  std::istringstream is(std::string(b.begin(), b.end()));
  std::string l;
  while (std::getline(is, l)) {
    if (l.empty() || l[0] == '#') continue;
    std::istringstream ls(l);
    std::string k, w;
    Rule r;
    if (!(ls >> k >> r.name >> w >> r.gen)) continue;
    r.kind = k == "attr" ? 'a' : 'r';
    r.word = w == "*" ? -1 : atoi(w.c_str());
    ls >> r.a >> r.b;
    g_rules.push_back(r);
  }
  return true;
}
using Rng = std::mt19937;
static uint32_t FBits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
static float RandF(Rng& g, double lo, double hi) { return static_cast<float>(lo + (hi - lo) * (g() / 4294967296.0)); }
static uint32_t DefaultWord(Rng& g) {
  const uint32_t k = g() % 16;
  if (k == 0) return FBits(0.0f);
  if (k == 1) return FBits(1.0f);
  if (k == 2) return FBits(-1.0f);
  if (k == 3) return FBits(RandF(g, -1e-3, 1e-3));
  return FBits(RandF(g, -8, 8));
}
static void GenWord(const Rule& r, Rng& g, uint32_t* out) {
  if (r.gen == "idx") *out = r.a > 0 ? g() % static_cast<uint32_t>(r.a) : 0;
  else if (r.gen == "f") *out = FBits(RandF(g, r.a, r.b));
  else if (r.gen == "u32") *out = g();
}
static void Fill(char kind, const std::string& name, int strideWords, std::vector<uint32_t>& data, Rng& g) {
  for (auto& x : data) x = DefaultWord(g);
  for (const Rule& r : g_rules) {
    if (r.kind != kind || name.find(r.name) == std::string::npos) continue;
    for (size_t i = 0; i < data.size(); ++i) {
      const int w = strideWords > 0 ? static_cast<int>(i % strideWords) : static_cast<int>(i);
      if (r.word < 0 || r.word == w) GenWord(r, g, &data[i]);
    }
  }
}

// ---------------------------------------------------------------------------
// Devices, reflection, resources
// ---------------------------------------------------------------------------
struct Dev {
  Ref<ID3D11Device> d;
  Ref<ID3D11DeviceContext> c;
  bool warp = true;
  nvsps::Api nv;
  std::string name;
};
// The live agents' quiet-machine lock (artifacts\.lane\quiet.lock of the main checkout): QV_QUIET_LOCK names it, else
// it is looked for above the working folder. While it exists no GPU run starts.
static bool QuietLock() {
  char p[MAX_PATH] = {};
  if (GetEnvironmentVariableA("QV_QUIET_LOCK", p, MAX_PATH)) return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
  if (!GetCurrentDirectoryA(MAX_PATH, p)) return true;
  std::string d = p;
  for (;;) {
    if (GetFileAttributesA((d + "\\artifacts\\.lane\\quiet.lock").c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    const size_t s = d.find_last_of("\\/");
    if (s == std::string::npos || s < 3) return false;
    d.resize(s);
  }
}
static bool MakeDevice(bool warp, Dev* out) {
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  out->warp = warp;
  if (warp) {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, out->d.Put(), nullptr, out->c.Put())))
      return false;
    out->name = "warp";
    return true;
  }
  Ref<IDXGIFactory1> fac;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(fac.Put())))) return false;
  Ref<IDXGIAdapter1> ad;
  DXGI_ADAPTER_DESC1 desc = {};
  for (UINT i = 0; fac->EnumAdapters1(i, ad.Put()) != DXGI_ERROR_NOT_FOUND; ++i) {
    ad->GetDesc1(&desc);
    if (desc.VendorId == 0x10de) break;
    ad.Reset();
  }
  if (!ad.p) return false;
  if (FAILED(D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, out->d.Put(), nullptr, out->c.Put())))
    return false;
  nvsps::Bind(LoadLibraryW(L"nvapi64.dll"), out->nv);
  out->name = "hw";
  return true;
}
struct Sig {
  std::string sem;
  UINT index, reg, mask;
  D3D_REGISTER_COMPONENT_TYPE type;
  D3D_NAME sv;
};
struct Bind {
  std::string name;
  D3D_SHADER_INPUT_TYPE type;
  UINT slot, stride, cbBytes;
  D3D_SRV_DIMENSION dim;
  D3D_RESOURCE_RETURN_TYPE ret;
};
struct Refl {
  std::vector<Sig> in, out;
  std::vector<Bind> binds;
};
static int Pop(UINT m) {
  int n = 0;
  for (; m; m &= m - 1) ++n;
  return n;
}
static bool Reflect(const std::vector<uint8_t>& b, Refl* r) {
  Ref<ID3D11ShaderReflection> rf;
  if (FAILED(D3DReflect(b.data(), b.size(), IID_ID3D11ShaderReflection, reinterpret_cast<void**>(rf.Put())))) return false;
  D3D11_SHADER_DESC sd{};
  rf->GetDesc(&sd);
  for (UINT i = 0; i < sd.InputParameters; ++i) {
    D3D11_SIGNATURE_PARAMETER_DESC p{};
    rf->GetInputParameterDesc(i, &p);
    r->in.push_back({p.SemanticName, p.SemanticIndex, p.Register, p.Mask, p.ComponentType, p.SystemValueType});
  }
  for (UINT i = 0; i < sd.OutputParameters; ++i) {
    D3D11_SIGNATURE_PARAMETER_DESC p{};
    rf->GetOutputParameterDesc(i, &p);
    r->out.push_back({p.SemanticName, p.SemanticIndex, p.Register, p.Mask, p.ComponentType, p.SystemValueType});
  }
  for (UINT i = 0; i < sd.BoundResources; ++i) {
    D3D11_SHADER_INPUT_BIND_DESC bd{};
    rf->GetResourceBindingDesc(i, &bd);
    Bind bi{bd.Name, bd.Type, bd.BindPoint, bd.NumSamples, 0, bd.Dimension, bd.ReturnType};
    if (bd.Type == D3D_SIT_CBUFFER) {
      D3D11_SHADER_BUFFER_DESC cd{};
      rf->GetConstantBufferByName(bd.Name)->GetDesc(&cd);
      bi.cbBytes = cd.Size;
    }
    r->binds.push_back(bi);
  }
  return true;
}
static Ref<ID3D11Buffer> MakeBuffer(ID3D11Device* d, UINT bytes, UINT bind, const void* data, UINT misc = 0, UINT stride = 0) {
  Ref<ID3D11Buffer> b;
  D3D11_BUFFER_DESC bd{(bytes + 15) / 16 * 16, D3D11_USAGE_DEFAULT, bind, 0, misc, stride};
  if (bind != D3D11_BIND_CONSTANT_BUFFER) bd.ByteWidth = bytes;
  std::vector<uint8_t> pad;
  if (data && bd.ByteWidth != bytes) {
    pad.assign(bd.ByteWidth, 0);
    memcpy(pad.data(), data, bytes);
    data = pad.data();
  }
  D3D11_SUBRESOURCE_DATA sd{data, 0, 0};
  d->CreateBuffer(&bd, data ? &sd : nullptr, b.Put());
  return b;
}
// Random resources for every binding of a shader that is not a constant buffer named in `skipCb`.
struct Bound {
  std::vector<Ref<ID3D11Buffer>> bufs;
  std::vector<Ref<ID3D11Texture2D>> texs;
  std::vector<Ref<ID3D11ShaderResourceView>> srvs;
  std::vector<Ref<ID3D11SamplerState>> smps;
  ID3D11Buffer* cb[14] = {};
  ID3D11ShaderResourceView* srv[128] = {};
  ID3D11SamplerState* smp[16] = {};
  std::vector<uint32_t> cbData[14];  // the words of each random constant buffer (callers may patch rows, then Upload)
};
static bool MakeBound(ID3D11Device* d, const Refl& rf, Rng& g, uint32_t structElems, Bound* b) {
  for (const Bind& bi : rf.binds) {
    if (bi.type == D3D_SIT_CBUFFER) {
      if (bi.slot >= 14 || b->cb[bi.slot]) continue;
      std::vector<uint32_t>& w = b->cbData[bi.slot];
      w.resize((bi.cbBytes + 15) / 16 * 4);
      Fill('r', bi.name, 0, w, g);
      b->bufs.push_back(MakeBuffer(d, static_cast<UINT>(w.size() * 4), D3D11_BIND_CONSTANT_BUFFER, w.data()));
      b->cb[bi.slot] = b->bufs.back();
    } else if (bi.type == D3D_SIT_SAMPLER) {
      if (bi.slot >= 16 || b->smp[bi.slot]) continue;
      D3D11_SAMPLER_DESC sd{};
      const int k = g() % 3;
      sd.Filter = k == 2 ? D3D11_FILTER_MIN_MAG_MIP_POINT : k == 1 ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_ANISOTROPIC;
      sd.AddressU = sd.AddressV = sd.AddressW = (g() & 1) ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
      sd.MaxAnisotropy = 8;
      sd.MaxLOD = D3D11_FLOAT32_MAX;
      sd.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
      b->smps.emplace_back();
      if (FAILED(d->CreateSamplerState(&sd, b->smps.back().Put()))) return false;
      b->smp[bi.slot] = b->smps.back();
    } else if (bi.type == D3D_SIT_STRUCTURED || (bi.type == D3D_SIT_TEXTURE && bi.dim == D3D_SRV_DIMENSION_BUFFER)) {
      if (bi.slot >= 128 || b->srv[bi.slot]) continue;
      const bool st = bi.type == D3D_SIT_STRUCTURED;
      const UINT stride = st ? bi.stride : 4, elems = st ? structElems : 512;
      std::vector<uint32_t> w(static_cast<size_t>(stride / 4) * elems);
      Fill('r', bi.name, stride / 4, w, g);
      b->bufs.push_back(MakeBuffer(d, static_cast<UINT>(w.size() * 4), D3D11_BIND_SHADER_RESOURCE, w.data(),
                                   st ? static_cast<UINT>(D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) : 0u, st ? stride : 0u));
      D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
      vd.Format = st ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_FLOAT;
      vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
      vd.Buffer.NumElements = elems;
      b->srvs.emplace_back();
      if (FAILED(d->CreateShaderResourceView(b->bufs.back(), &vd, b->srvs.back().Put()))) return false;
      b->srv[bi.slot] = b->srvs.back();
    } else if (bi.type == D3D_SIT_TEXTURE && (bi.dim == D3D_SRV_DIMENSION_TEXTURE2D || bi.dim == D3D_SRV_DIMENSION_TEXTURE2DARRAY)) {
      if (bi.slot >= 128 || b->srv[bi.slot]) continue;
      const UINT size = 32u << (g() % 2), mips = 5, layers = bi.dim == D3D_SRV_DIMENSION_TEXTURE2DARRAY ? 4 : 1;
      D3D11_TEXTURE2D_DESC td{size, size, mips, layers, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
      std::vector<std::vector<uint8_t>> px(mips * layers);
      std::vector<D3D11_SUBRESOURCE_DATA> sd(mips * layers);
      for (UINT l = 0; l < layers; ++l)
        for (UINT m = 0; m < mips; ++m) {
          const UINT w = std::max(1u, size >> m);
          auto& v = px[l * mips + m];
          v.resize(static_cast<size_t>(w) * w * 4);
          for (auto& x : v) x = static_cast<uint8_t>(g());
          sd[l * mips + m] = {v.data(), w * 4, 0};
        }
      b->texs.emplace_back();
      if (FAILED(d->CreateTexture2D(&td, sd.data(), b->texs.back().Put()))) return false;
      b->srvs.emplace_back();
      if (FAILED(d->CreateShaderResourceView(b->texs.back(), nullptr, b->srvs.back().Put()))) return false;
      b->srv[bi.slot] = b->srvs.back();
    } else {
      fprintf(stderr, "    unsupported binding %s (type %d dim %d)\n", bi.name.c_str(), bi.type, bi.dim);
      return false;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Clone variants for the WARP emulation
// ---------------------------------------------------------------------------
// The vertex clone with its first and second position outputs swapped in the code (not in the signature): drawn
// alone it rasterises the FOCUS position, exactly as single-pass stereo's view 1 does with the unswapped clone.
static bool SwapOutputs(const std::vector<uint8_t>& in, uint32_t a, uint32_t b, std::vector<uint8_t>& out) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(in.data(), in.size(), ch)) return false;
  std::vector<pep::ChunkData> cd(ch.size());
  for (size_t i = 0; i < ch.size(); ++i) {
    cd[i].fourcc = ch[i].fourcc;
    cd[i].data.assign(in.data() + ch[i].off, in.data() + ch[i].off + ch[i].size);
    if (ch[i].fourcc != pep::FourCc('S', 'H', 'E', 'X') && ch[i].fourcc != pep::FourCc('S', 'H', 'D', 'R')) continue;
    pep::Code c;
    if (pep::ReadCode(cd[i].data.data(), static_cast<uint32_t>(cd[i].data.size()), c, 1) != pep::kPwOk) return false;
    for (size_t k = c.firstCode; k < c.ins.size(); ++k) {
      const pep::Ins& n = c.ins[k];
      uint32_t* t = c.tok.data() + n.pos;
      pep::Opnd o;
      for (uint32_t p = n.first; p < n.len; p += o.len) {
        if (!pep::DecodeOperand(t + p, n.len - p, o)) return false;
        if (o.type == pep::kOtOutput && o.dim == 1 && o.rep[0] == 0) {
          uint32_t& r = t[p + o.imm[0]];
          r = r == a ? b : r == b ? a : r;
        }
      }
    }
    memcpy(cd[i].data.data(), c.tok.data(), c.tok.size() * 4);
  }
  out = pep::BuildContainer(cd);
  return true;
}

// ---------------------------------------------------------------------------
// vs: clone against stock, stream output
// ---------------------------------------------------------------------------
struct VsRun {
  Ref<ID3D11VertexShader> vs;
  Ref<ID3D11GeometryShader> gs;
  UINT stride = 0;
  std::vector<Sig> out;
};
static bool MakeSo(Dev& dv, const std::vector<uint8_t>& code, VsRun* r) {
  Refl rf;
  if (!Reflect(code, &rf)) return false;
  std::vector<D3D11_SO_DECLARATION_ENTRY> so;
  for (const Sig& s : rf.out) {
    so.push_back({0, s.sem.c_str(), s.index, 0, static_cast<BYTE>(Pop(s.mask)), 0});
    r->stride += 4 * Pop(s.mask);
  }
  r->out = rf.out;
  return SUCCEEDED(dv.d->CreateVertexShader(code.data(), code.size(), nullptr, r->vs.Put())) &&
         SUCCEEDED(dv.d->CreateGeometryShaderWithStreamOutput(code.data(), code.size(), so.data(), static_cast<UINT>(so.size()),
                                                              &r->stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, r->gs.Put()));
}
static int RunVsMode(const std::vector<std::string>& files, const std::vector<Pair>& pairs, const std::string& devs, int cases,
                     uint32_t seed) {
  pep::PatchOpts po;
  const std::vector<pep::ViewRow> tcRows = PerViewRows(pairs, 11);
  po.rows = tcRows.data(), po.nRows = static_cast<uint32_t>(tcRows.size());
  printf("vs: %zu shaders, %zu census eye pairs; TerrainContext rows that differ between a periphery and its focus:", files.size(), pairs.size());
  for (const auto& r : tcRows) printf(" %u", r.row);
  printf("\n");
  int bad = 0;
  for (int w = 0; w < 2; ++w) {
    if ((w == 0 && devs == "hw") || (w == 1 && devs == "warp")) continue;
    if (w == 1 && QuietLock()) {
      printf("vs hw: skipped, artifacts\\.lane\\quiet.lock exists (a live measurement runs)\n");
      continue;
    }
    Dev dv;
    if (!MakeDevice(w == 0, &dv)) {
      printf("vs %s: no device\n", w ? "hw" : "warp");
      continue;
    }
    for (const std::string& f : files) {
      const std::vector<uint8_t> stock = ReadAll(f);
      const pep::PatchResult r = pep::PatchVsDualPosition(stock.data(), stock.size(), po);
      if (r.why != pep::kPwOk) {
        printf("%s %s: not cloned: %s\n", dv.name.c_str(), BaseId(f).c_str(), pep::PatchWhyName(r.why));
        ++bad;
        continue;
      }
      VsRun s, c;
      if (!MakeSo(dv, stock, &s) || !MakeSo(dv, r.blob, &c)) {
        printf("%s %s: shader refused\n", dv.name.c_str(), BaseId(f).c_str());
        ++bad;
        continue;
      }
      Refl rf;
      Reflect(stock, &rf);
      // which output words are the position (stock), and where the clone's second position / mask sit
      UINT posOff = 0, pos2Off = 0, maskOff = 0, acc = 0;
      for (const Sig& o : c.out) {
        if (o.sv == D3D_NAME_POSITION) posOff = acc;
        if (o.sem == "NV_XYZW_RIGHT") pos2Off = acc;
        if (o.sem == "NV_VIEWPORT_MASK") maskOff = acc;
        acc += 4 * Pop(o.mask);
      }
      std::vector<D3D11_INPUT_ELEMENT_DESC> il;
      for (const Sig& sg : rf.in) {
        if (sg.sv == D3D_NAME_VERTEX_ID || sg.sv == D3D_NAME_INSTANCE_ID) continue;
        const DXGI_FORMAT fm = sg.type == D3D_REGISTER_COMPONENT_UINT32 ? DXGI_FORMAT_R32G32B32A32_UINT
                             : sg.type == D3D_REGISTER_COMPONENT_SINT32 ? DXGI_FORMAT_R32G32B32A32_SINT
                                                                         : DXGI_FORMAT_R32G32B32A32_FLOAT;
        il.push_back({sg.sem.c_str(), sg.index, fm, static_cast<UINT>(il.size()), 0, D3D11_INPUT_PER_VERTEX_DATA, 0});
      }
      Ref<ID3D11InputLayout> layout;
      if (!il.empty()) dv.d->CreateInputLayout(il.data(), static_cast<UINT>(il.size()), stock.data(), stock.size(), layout.Put());
      const UINT nv = 1024;
      uint64_t items = 0, diffOwn = 0, diffPos2 = 0, diffMask = 0, viewPos = 0;
      std::string first;
      for (size_t pi = 0; pi < pairs.size(); ++pi) {
        const Pair& pr = pairs[pi];
        for (int cs = 0; cs < cases; ++cs) {
          Rng g(seed * 7919u + cs * 131u + static_cast<uint32_t>(pi));
          Bound b;
          if (!MakeBound(dv.d, rf, g, 256, &b)) return 2;
          Ref<ID3D11Buffer> tcP = MakeBuffer(dv.d, 2176, D3D11_BIND_CONSTANT_BUFFER, pr.p[11].data());
          Ref<ID3D11Buffer> tcF = MakeBuffer(dv.d, 2176, D3D11_BIND_CONSTANT_BUFFER, pr.f[11].data());
          Ref<ID3D11Buffer> b10 = MakeBuffer(dv.d, static_cast<UINT>(pr.p[10].size()), D3D11_BIND_CONSTANT_BUFFER, pr.p[10].data());
          std::vector<uint8_t> inj((r.rows.size() + 1) * 16, 0);
          for (size_t i = 0; i < r.rows.size(); ++i) memcpy(&inj[16 * i], &pr.f[11][16 * r.rows[i]], 16);
          const uint32_t mask = pep::PackViewportMasks(1, 2);
          memcpy(&inj[16 * r.rows.size()], &mask, 4);
          Ref<ID3D11Buffer> cbInj = MakeBuffer(dv.d, static_cast<UINT>(inj.size()), D3D11_BIND_CONSTANT_BUFFER, inj.data());
          std::vector<Ref<ID3D11Buffer>> vbs(il.size());
          std::vector<ID3D11Buffer*> vbp;
          std::vector<UINT> strides(il.size(), 16), offs(il.size(), 0);
          for (size_t e = 0; e < il.size(); ++e) {
            std::vector<uint32_t> wv(4 * nv);
            Fill('a', std::string(il[e].SemanticName) + std::to_string(il[e].SemanticIndex), 4, wv, g);
            vbs[e] = MakeBuffer(dv.d, static_cast<UINT>(wv.size() * 4), D3D11_BIND_VERTEX_BUFFER, wv.data());
            vbp.push_back(vbs[e]);
          }
          Ref<ID3D11Buffer> sob = MakeBuffer(dv.d, std::max(s.stride, c.stride) * nv, D3D11_BIND_STREAM_OUTPUT, nullptr);
          D3D11_BUFFER_DESC rbd{std::max(s.stride, c.stride) * nv, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
          Ref<ID3D11Buffer> rb;
          dv.d->CreateBuffer(&rbd, nullptr, rb.Put());
          std::vector<uint8_t> res[3];
          for (int k = 0; k < 3; ++k) {  // 0 stock + periphery, 1 stock + focus, 2 clone + periphery + injected focus rows
            const VsRun& v = k == 2 ? c : s;
            dv.c->ClearState();
            dv.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
            dv.c->IASetInputLayout(layout);
            if (!vbp.empty()) dv.c->IASetVertexBuffers(0, static_cast<UINT>(vbp.size()), vbp.data(), strides.data(), offs.data());
            dv.c->VSSetShader(v.vs, nullptr, 0);
            dv.c->GSSetShader(v.gs, nullptr, 0);
            ID3D11Buffer* cbs[14];
            memcpy(cbs, b.cb, sizeof(cbs));
            cbs[10] = b10, cbs[11] = k == 1 ? tcF.p : tcP.p;
            if (k == 2) cbs[r.slot] = cbInj;
            dv.c->VSSetConstantBuffers(0, 14, cbs);
            dv.c->VSSetShaderResources(0, 128, b.srv);
            dv.c->VSSetSamplers(0, 16, b.smp);
            ID3D11Buffer* t = sob;
            UINT o = 0;
            dv.c->SOSetTargets(1, &t, &o);
            dv.c->Draw(nv, 0);
            dv.c->SOSetTargets(0, nullptr, nullptr);
            dv.c->CopyResource(rb, sob);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(dv.c->Map(rb, 0, D3D11_MAP_READ, 0, &m))) return 2;
            res[k].assign(static_cast<const uint8_t*>(m.pData), static_cast<const uint8_t*>(m.pData) + v.stride * nv);
            dv.c->Unmap(rb, 0);
          }
          for (UINT i = 0; i < nv; ++i) {
            ++items;
            const uint8_t* a = &res[0][i * s.stride];
            const uint8_t* fo = &res[1][i * s.stride];
            const uint8_t* cl = &res[2][i * c.stride];
            // the clone's own outputs: the stock outputs (the clone keeps the stock registers and order first)
            UINT accS = 0, accC = 0;
            bool own = true;
            for (const Sig& o : s.out) {
              const Sig* co = nullptr;
              for (const Sig& x : c.out)
                if (x.sem == o.sem && x.index == o.index) co = &x;
              UINT offC = 0;
              for (const Sig& x : c.out) {
                if (&x == co) break;
                offC += 4 * Pop(x.mask);
              }
              if (!co || memcmp(a + accS, cl + offC, 4 * Pop(o.mask))) own = false;
              accS += 4 * Pop(o.mask);
            }
            (void)accC;
            const bool pos2 = memcmp(cl + pos2Off, fo + posOff, 16) == 0;
            uint32_t mk = 0;
            memcpy(&mk, cl + maskOff, 4);
            if (memcmp(a + posOff, fo + posOff, 16)) ++viewPos;  // the views really differ there
            if (!own) ++diffOwn;
            if (!pos2) ++diffPos2;
            if (mk != mask) ++diffMask;
            if ((!own || !pos2) && first.empty()) {
              char t[256];
              uint32_t x[4], y[4];
              memcpy(x, cl + pos2Off, 16);
              memcpy(y, fo + posOff, 16);
              snprintf(t, sizeof(t), "pair %s case %d vertex %u: %s; pos2 %08x %08x %08x %08x focus %08x %08x %08x %08x",
                       pr.tag.c_str(), cs, i, own ? "own outputs equal" : "own outputs DIFFER", x[0], x[1], x[2], x[3], y[0], y[1], y[2], y[3]);
              first = t;
            }
          }
        }
      }
      const bool ok = !diffOwn && !diffPos2 && !diffMask;
      if (!ok) ++bad;
      printf("%s %s: clone repeats %u of %u instructions, %zu focus rows; %llu vertices (%llu with different periphery and "
             "focus positions): own outputs = stock periphery %s (%llu differ), second position = stock focus %s (%llu "
             "differ), mask %s%s%s\n",
             dv.name.c_str(), BaseId(f).c_str(), r.twinned, r.ins, r.rows.size(), static_cast<unsigned long long>(items),
             static_cast<unsigned long long>(viewPos), diffOwn ? "NO" : "bit-identical", static_cast<unsigned long long>(diffOwn),
             diffPos2 ? "NO" : "bit-identical", static_cast<unsigned long long>(diffPos2), diffMask ? "WRONG" : "ok",
             first.empty() ? "" : " | first: ", first.c_str());
      fflush(stdout);
    }
  }
  return bad ? 1 : 0;
}

// ---------------------------------------------------------------------------
// predict: frame 1's focus constants from frame 0's focus and frame 1's periphery
// ---------------------------------------------------------------------------
static int RunPredict(const std::vector<Pair>& pairs, const std::vector<std::string>& shaders) {
  pept::RowPlan plan;
  for (const std::string& f : shaders) {
    const std::vector<uint8_t> b = ReadAll(f);
    for (uint32_t s : {7u, 10u, 11u})
      if (!pept::ReadRows(b.data(), b.size(), s, plan.read[s])) printf("predict: %s not parsed\n", BaseId(f).c_str());
  }
  std::set<std::pair<uint32_t, uint32_t>> pv;
  for (uint32_t s : {7u, 10u, 11u})
    for (const auto& r : PerViewRows(pairs, s)) pv.insert({s, r.row});
  for (uint32_t s : {7u, 10u, 11u})
    for (uint32_t r = 0; r < pept::kMaxRows; ++r) {
      if (!plan.read[s][r]) continue;
      const bool mv = s == 7 && (r == 32 || r == 33 || r == 34 || r == 35 || r == 106);
      plan.src[s][r] = mv ? pept::kRowDeferred : (s == 11 && (r == 20 || r == 21)) ? pept::kRowVp : pv.count({s, r}) ? pept::kRowLast : pept::kRowShared;
    }
  printf("predict: rows the merged terrain shaders read:");
  const char* sn[] = {"shared", "vp", "last", "deferred"};
  for (uint32_t s : {7u, 10u, 11u}) {
    printf(" | b%u", s);
    for (uint32_t r = 0; r < pept::kMaxRows; ++r)
      if (plan.read[s][r]) printf(" %u%s", r, plan.src[s][r] ? (std::string("(") + sn[plan.src[s][r]] + ")").c_str() : "");
  }
  printf("\n");
  int bad = 0, n = 0;
  for (const Pair& p1 : pairs) {
    const size_t at = p1.tag.rfind("_f1_");
    if (at == std::string::npos) continue;
    const std::string t0 = p1.tag.substr(0, at) + "_f0_" + p1.tag.substr(at + 4);
    const Pair* p0 = nullptr;
    for (const Pair& q : pairs)
      if (q.tag == t0) p0 = &q;
    if (!p0) continue;
    ++n;
    pept::ViewBufs per, last, foc;
    for (uint32_t s : {7u, 10u, 11u}) {
      per.b[s] = p1.p[s].data(), per.n[s] = static_cast<uint32_t>(p1.p[s].size());
      last.b[s] = p0->f[s].data(), last.n[s] = static_cast<uint32_t>(p0->f[s].size());
      foc.b[s] = p1.f[s].data(), foc.n[s] = static_cast<uint32_t>(p1.f[s].size());
    }
    std::vector<uint8_t> used[pept::kSlots];
    const bool built = pept::PredictFocus(plan, per, last, pept::CentreBits(p1.f[11].data()), used);
    const int v = built ? pept::VerifyFocus(plan, used, foc) : -1;
    if (v) ++bad;
    printf("predict %s from %s: %s\n", p1.tag.c_str(), t0.c_str(),
           !built ? "no prediction" : v == 0 ? "every row the merged draws read = DCS's focus upload, byte for byte"
                                             : (std::string("differs at b") + std::to_string((v - 1) / 1000) + " row " + std::to_string((v - 1) % 1000)).c_str());
  }
  printf("predict: %d eyes, %d with a difference\n", n, bad);
  return bad ? 1 : 0;
}

int RunRender(int argc, char** argv);  // pep_render.inc

#include "pep_render.inc"

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) {
    fprintf(stderr,
            "usage: pep_exact vs <vs blobs> <pairs dir> <rules> [-dev warp|hw|both] [-cases N] [-seed S]\n"
            "       pep_exact render <capture run> <pairs dir> <shader dir> <rules> [-dev warp|hw] [-pair TAG] [-frames N]\n"
            "       pep_exact predict <pairs dir> <shader blobs>\n");
    return 2;
  }
  const std::string cmd = argv[1];
  std::string devs = "warp";
  int cases = 4;
  uint32_t seed = 1;
  for (int i = 2; i + 1 < argc; ++i) {
    if (!strcmp(argv[i], "-dev")) devs = argv[i + 1];
    if (!strcmp(argv[i], "-cases")) cases = atoi(argv[i + 1]);
    if (!strcmp(argv[i], "-seed")) seed = static_cast<uint32_t>(atoi(argv[i + 1]));
  }
  if (cmd == "vs" && argc >= 5) {
    if (!LoadRules(argv[4])) return 2;
    return RunVsMode(ListBlobs(argv[2]), LoadPairs(argv[3]), devs, cases, seed);
  }
  if (cmd == "predict" && argc >= 4) return RunPredict(LoadPairs(argv[2]), ListBlobs(argv[3]));
  if (cmd == "render") return RunRender(argc, argv);
  return 2;
}
