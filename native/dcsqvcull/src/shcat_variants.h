// Exact shader variants substituted at creation ([D3D] ShaderVariants, mask, default 0; f7 `shaders` round 2026-12-07).
//
// Bit 0, forest shadow dither-first. DCS's forest cascade-shadow pixel shader (speedtree5.1.shadows, the PS of the
// family that costs 0.9-1.07 ms in the cascades, 0.55-0.70 ms of it with the PS bound [M gap runs a_f2 / c_f1]) does two
// independent kill tests: (A) an alpha test (one sample_b of the diffuse alpha, one lod, a mip-dependent threshold) and
// (B) an 8x8 ordered-dither fade (pixel position, a 64-entry table, the fade from two interpolants). The stock code runs
// A then B. The variant is the same 21 instructions with B first: a quad whose four pixels all fail B is dead before
// the texture unit is asked for A's sample and lod. The discard SET is the union of A and B in both orders, and every
// float operation is the same operation on the same operands (no add after a multiply anywhere: no FMA fusion choice
// for the driver), so the shadow map is bit-identical; only the work for fully dithered-out quads can shrink.
// Measured cost of the order: not yet (GPU micro-bench QV_SHCAT_BENCH=1, pending). Gain [E]: 0 to ~0.03 ms; it exists
// only where materials fade (interpolant TEXCOORD0 > 0) and only if the driver keeps the kill ahead of the fetch.
//
// Mechanism (the ShaderFast route for shaders DCS creates after the payload loads): our own HLSL (kForestShadowSrc,
// written from the stock program's disassembly, as shader_fast.h's grass kernel) is compiled by the worker at payload
// start with Windows' d3dcompiler_47 and pinned: its code chunk must hash to kForestShadow.varFnv / varBytes. DCS's
// shader is recognised by its exact bytes at creation (container checksum, code-chunk FNV and length: a DCS update
// that changes one bit leaves it stock). early_shaders.h's creation record (installed at payload start while the mask
// is set) asks Substitute() before it creates a pixel shader: with bit 0 on, the variant is ready and the bytes are
// DCS's, the object DCS gets is built from the variant. No per-draw cost, no bind hook. The object keeps that program
// until DCS creates it again: the key going to 0 (or the engine kill switch) affects the next creation only (mission
// load or DCS restart). Shipped: our source text only, never DCS's bytes.
// Log: "shader variants: ..." at start (ready / why not), once per substitution kind, and counters in the
// "shader variants:" line every 60 s while something was substituted.
// Offline proofs (test/shcat_variant_test.h): same instruction multiset as the stock blob, depth bit-identical on WARP
// over synthetic quads where both kills fire; QV_SHCAT_HW=1 the same on the real GPU (pending), QV_SHCAT_BENCH=1 the
// GPU time of both orders (pending, quiet lock). Both need QV_SHCAT_STOCK_DIR = a folder with DCS's blob (local cache).
//
// Included once from main.cpp (main/features.inc) after shcat_capture.h (uses eshd, chainfast, Log).
#pragma once

namespace shvar {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
struct Recipe {
  const char* name;
  uint8_t stockId[16];     // DXBC container checksum of DCS's blob (DCS 2.9.31 / 2.9.32 capture)
  uint64_t stockFnv;       // FNV-1a 64 of its SHEX/SHDR payload
  uint32_t stockBytes;     // and that payload's length
  uint64_t varFnv;         // our build's code chunk (d3dcompiler_47 10.1, ps_4_1, flags 0)
  uint32_t varBytes;
  uint32_t bit;
};
// 8x8 ordered-dither table of the stock program (its immediate constant buffer, as integers 0..63).
#define SHVAR_BAYER                                                                                                    \
  "0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, " \
  "54, 22, 3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25, 15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, " \
  "61, 29, 53, 21"
// The variant: kill test B (dither) first, then A (alpha). Same input signature as DCS's program (COLOR0 unused in v0,
// SV_Position v1, TEXCOORD0..2 packed in v2.x / v2.yz / v2.w), same t0 / s15.
const char kForestShadowSrc[] =
    "SamplerState s15 : register(s15);\n"
    "Texture2D<float4> t0 : register(t0);\n"
    "static const uint kB[64] = { " SHVAR_BAYER " };\n"
    "void main(float4 c0 : COLOR0, float4 pos : SV_Position, float fade : TEXCOORD0, float2 uv : TEXCOORD1,\n"
    "          float ref : TEXCOORD2) {\n"
    "  float thr = 0.0 < fade ? ref * fade : 1.0;\n"
    "  uint2 p = (uint2)pos.xy & 7;\n"
    "  float d = ((float)kB[p.x * 8 + p.y] + 0.5) * 0.015625;\n"
    "  if (d >= thr) discard;\n"
    "  float a = t0.SampleBias(s15, uv, 0.0).a;\n"
    "  float l = t0.CalculateLevelOfDetail(s15, uv);\n"
    "  float t = 0.5 / exp2(max(l, 0.0) * asfloat(0x3e86ac74u));\n"
    "  if (a < t) discard;\n"
    "}\n";
// The stock order of the same program (A then B), for the offline tests only: what DCS's blob computes, written as
// HLSL. Its build stands in for DCS's bytes where those are not on the machine (the substitution path test).
const char kForestShadowStockOrderSrc[] =
    "SamplerState s15 : register(s15);\n"
    "Texture2D<float4> t0 : register(t0);\n"
    "static const uint kB[64] = { " SHVAR_BAYER " };\n"
    "void main(float4 c0 : COLOR0, float4 pos : SV_Position, float fade : TEXCOORD0, float2 uv : TEXCOORD1,\n"
    "          float ref : TEXCOORD2) {\n"
    "  float a = t0.SampleBias(s15, uv, 0.0).a;\n"
    "  float l = t0.CalculateLevelOfDetail(s15, uv);\n"
    "  float t = 0.5 / exp2(max(l, 0.0) * asfloat(0x3e86ac74u));\n"
    "  if (a < t) discard;\n"
    "  float thr = 0.0 < fade ? ref * fade : 1.0;\n"
    "  uint2 p = (uint2)pos.xy & 7;\n"
    "  float d = ((float)kB[p.x * 8 + p.y] + 0.5) * 0.015625;\n"
    "  if (d >= thr) discard;\n"
    "}\n";
constexpr Recipe kForestShadow = {"forest shadow dither-first (speedtree5.1.shadows PS)",
                                  {0x3b, 0xf4, 0x62, 0x6a, 0x74, 0xfa, 0xb0, 0xec, 0x01, 0xf7, 0x65, 0xf3, 0x85, 0x06,
                                   0x24, 0x13},
                                  0x10815673cec4af4aull,
                                  1688,
                                  0x0c9260929de54f66ull,
                                  1688,
                                  1u};

// The code chunk's FNV and length; false if malformed.
inline bool ShexPin(const void* code, size_t n, uint64_t* fnv, uint32_t* bytes) {
  const uint8_t* p = nullptr;
  uint32_t len = 0;
  if (!chainfast::ShexChunk(code, n, &p, &len)) return false;
  *fnv = chainfast::Fnv64(p, len);
  *bytes = len;
  return true;
}
// DCS's blob is exactly the recipe's stock (checksum, code hash, code length).
inline bool IsStock(const Recipe& r, const void* code, size_t n) {
  if (!code || n < 32 || memcmp(code, "DXBC", 4) != 0 || memcmp(static_cast<const uint8_t*>(code) + 4, r.stockId, 16) != 0)
    return false;
  uint64_t f = 0;
  uint32_t b = 0;
  return ShexPin(code, n, &f, &b) && f == r.stockFnv && b == r.stockBytes;
}

// ===========================================================================
// State
// ===========================================================================
std::atomic<uint32_t> g_mask{0};        // applied mask (worker: key, kill switch)
std::atomic<bool> g_ready{false};       // the variant compiled and pinned
std::vector<uint8_t> g_var;             // its bytes (written once by the worker before g_ready)
std::atomic<uint64_t> g_subs{0}, g_seenStock{0}, g_stockKept{0};
std::string g_why;                      // why not ready
// Tests: a recipe whose stock is our own stock-order build (no DCS bytes needed); nullptr in the payload.
std::atomic<const Recipe*> g_testRecipe{nullptr};

const Recipe& Active() {
  const Recipe* t = g_testRecipe.load();
  return t ? *t : kForestShadow;
}

// Worker: compile and pin the variant.
bool Prepare() {
  if (g_ready.load()) return true;
  if (!chainfast::LoadCompiler()) {
    g_why = "d3dcompiler_47 not available";
    return false;
  }
  ID3DBlob* code = nullptr;
  ID3DBlob* err = nullptr;
  const HRESULT hr = chainfast::g_compile(kForestShadowSrc, sizeof(kForestShadowSrc) - 1, "qv_shvar_forest_shadow",
                                          nullptr, nullptr, "main", "ps_4_1", 0, 0, &code, &err);
  if (err) err->Release();
  if (FAILED(hr) || !code) {
    g_why = "the variant does not compile";
    if (code) code->Release();
    return false;
  }
  std::vector<uint8_t> b(static_cast<const uint8_t*>(code->GetBufferPointer()),
                         static_cast<const uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  code->Release();
  uint64_t f = 0;
  uint32_t n = 0;
  if (!ShexPin(b.data(), b.size(), &f, &n) || f != kForestShadow.varFnv || n != kForestShadow.varBytes) {
    char w[128];
    snprintf(w, sizeof(w), "the variant's code is not the proven one (fnv %016llx, %u bytes)", static_cast<unsigned long long>(f), n);
    g_why = w;
    return false;
  }
  g_var = std::move(b);
  g_ready = true;
  return true;
}

// early_shaders.h's creation record, before it creates a pixel shader (any thread): the bytes to create instead, or
// false for DCS's own.
bool Substitute(const void* code, SIZE_T n, const void** outCode, SIZE_T* outN) {
  const Recipe& r = Active();
  if (!IsStock(r, code, n)) return false;
  g_seenStock.fetch_add(1, std::memory_order_relaxed);
  if (!(g_mask.load(std::memory_order_relaxed) & r.bit) || !g_ready.load(std::memory_order_acquire)) {
    g_stockKept.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  *outCode = g_var.data();
  *outN = g_var.size();
  g_subs.fetch_add(1, std::memory_order_relaxed);
  return true;
}

// Worker, payload start (main/worker.inc ChainFastAtStart): the creation record goes in only with a mask set now.
void AtStart(uint32_t mask) {
  if (!mask) return;
  const bool ok = Prepare();
  const bool rec = eshd::InstallCreateRecord();
  if (rec) eshd::g_createSubst.store(&Substitute);
  g_mask = mask;
  Log("shader variants: mask 0x%x: %s; creation record %s (applies to shaders DCS creates from now on)", mask,
      ok ? "forest shadow dither-first ready (code pinned)" : ("NOT ready: " + g_why).c_str(),
      rec ? "in" : "NOT installed (nothing substituted)");
}

// Worker, every second (main/worker.inc): the applied mask (key, kill switch) and the counters' line.
void Tick(uint32_t mask) {
  if (g_mask.exchange(mask) != mask && eshd::g_createSubst.load())
    Log("shader variants: mask now 0x%x (affects the next creation of each shader)", mask);
  static uint64_t loggedSubs = 0, loggedSeen = 0;
  static ULONGLONG last = 0;
  const ULONGLONG now = GetTickCount64();
  const uint64_t s = g_subs.load(), seen = g_seenStock.load();
  if ((s != loggedSubs || seen != loggedSeen) && now - last >= 60000) {
    last = now;
    loggedSubs = s;
    loggedSeen = seen;
    Log("shader variants: forest shadow dither-first: DCS's program created %llu times, %llu from the variant, %llu stock "
        "(mask off or not ready)",
        static_cast<unsigned long long>(seen), static_cast<unsigned long long>(s),
        static_cast<unsigned long long>(g_stockKept.load()));
  }
}

void Shutdown() { eshd::g_createSubst.store(nullptr); }

}  // namespace shvar
