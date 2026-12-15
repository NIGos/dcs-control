// Three views (native/quadviews/dcsvr_threeviews.h): the real fill pass on a D3D11 device (the GPU, else WARP) over a
// synthetic pair of parallel periphery views with DCS's frusta (left -56.8..+45.9 deg, right mirrored, 64 mm apart):
// a textured wall at 10 m and a cockpit panel at 0.6 m (stencil COCKPIT) seen by both eyes. Checks:
//   1. the matrices: a world point's left NDC maps to its right NDC (double-precision transform, world origin far away);
//   2. the strip and the right view's own cockpit pixels are DCS's, bit for bit;
//   3. the filled pixels match the right view rendered directly (the wall) within a small error;
//   4. the panel never appears in the right view's world away from its edge (the wall the right eye sees past
//      it, hidden from the left eye, takes the background);
//   5. without the pushes (no THREE_VIEWS flag) nothing is filled;
//   6. the splat has only the view bound that it reads, and frames whose depth copy is refilled by a whole
//      CopySubresourceRegion (as the engine does) read this frame's stencil, not an older one (the NVIDIA driver defect
//      in dcsvr_threeviews.h's Fill; the image check can only fail on a GPU that has it, the binding check anywhere).
// Usage: threeviews_test.exe
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <vector>

#include "dcsvr_threeviews.h"

using Microsoft::WRL::ComPtr;
using namespace dcsvr;

static int g_fail = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

struct Cam {
    double l, r, u, d, x;  // tangents, camera x (world)
};
static const double kNear = 0.05, kWallZ = 10.0, kOrigin = 2000.0;  // camera-relative origin (gViewInv rows are floats: 2 km keeps the 64 mm exact to 0.1 mm)
static double Wall(double X, double Y) { return 0.5 + 0.35 * std::sin(X * 2.0) * std::cos(Y * 1.5); }

static std::array<float, 16> Proj(const Cam& c) {
    std::array<float, 16> m{};
    m[0] = float(2 / (c.r - c.l));
    m[5] = float(2 / (c.u - c.d));
    m[8] = float(-(c.r + c.l) / (c.r - c.l));
    m[9] = float(-(c.u + c.d) / (c.u - c.d));
    m[11] = 1.f;
    m[14] = float(kNear);
    return m;
}

// A copy of d3dcompiler_47.dll next to the exe stands for one in DCS's folder: the pass must load System32's, never it.
static std::wstring g_decoy, g_systemCompiler;
static void PlantDecoyCompiler() {
    wchar_t exe[MAX_PATH] = {}, sys[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring dir(exe);
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    g_systemCompiler = std::wstring(sys) + L"\\d3dcompiler_47.dll";
    g_decoy = dir + L"d3dcompiler_47.dll";
    if (!CopyFileW(g_systemCompiler.c_str(), g_decoy.c_str(), FALSE)) g_decoy.clear();
}

// Check 6: which of t0-t7 are bound at each Dispatch, one bit per slot.
static std::vector<UINT> g_boundAtDispatch;
static void(STDMETHODCALLTYPE* g_dispatch)(ID3D11DeviceContext*, UINT, UINT, UINT) = nullptr;
static void STDMETHODCALLTYPE RecordDispatch(ID3D11DeviceContext* c, UINT x, UINT y, UINT z) {
    ID3D11ShaderResourceView* v[8] = {};
    c->CSGetShaderResources(0, 8, v);
    UINT bits = 0;
    for (UINT i = 0; i < 8; ++i)
        if (v[i]) bits |= 1u << i, v[i]->Release();
    g_boundAtDispatch.push_back(bits);
    g_dispatch(c, x, y, z);
}
static void SwapDispatch(ID3D11DeviceContext* c, void* to, void** old) {
    void** slot = *reinterpret_cast<void***>(c) + 41;  // ID3D11DeviceContext::Dispatch
    DWORD prot = 0;
    VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &prot);
    if (old) *old = *slot;
    *slot = to;
    VirtualProtect(slot, sizeof(void*), prot, &prot);
}

int main() {
    PlantDecoyCompiler();
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
        printf("FAIL no D3D11 device\n");
        return 1;
    }
    const double t1 = std::tan(56.8 * 3.14159265358979 / 180), t2 = std::tan(45.9 * 3.14159265358979 / 180),
                 tv = std::tan(50.0 * 3.14159265358979 / 180);
    const Cam camL{-t1, t2, tv, -tv, kOrigin - 0.032}, camR{-t2, t1, tv, -tv, kOrigin + 0.032};
    const UINT W = 538, H = 530, DW = 312, DH = 308;  // half of DCS's 1076x1060 colour and 624x616 depth
    const float strip = 0.55f;
    // The cockpit panel, in the world at 0.6 m: what the left eye sees at tangents x [-0.35, -0.05], y [-0.5, -0.2].
    auto panel = [&](const Cam& c, double tx, double ty) {
        const double X = c.x + tx * 0.6 - camL.x;
        return X > -0.35 * 0.6 && X < -0.05 * 0.6 && ty > -0.5 && ty < -0.2;
    };
    auto render = [&](const Cam& c, bool left, UINT w, UINT h, std::vector<float>* col, std::vector<uint8_t>* depth) {
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x) {
                const double u = (x + 0.5) / w, v = (y + 0.5) / h;
                const double tx = c.l + u * (c.r - c.l), ty = c.u + v * (c.d - c.u);
                bool ck = false;
                double z = kWallZ, val = Wall(c.x + tx * kWallZ - kOrigin, ty * kWallZ);
                if (panel(c, tx, ty)) ck = true, z = 0.6, val = 1.0;
                if (!left && tx > 0.6 && tx < 0.8 && ty > -0.6 && ty < -0.3) ck = true, z = 0.6, val = 0.0;  // its own cockpit
                if (col) {
                    float* p = &(*col)[(y * w + x) * 4];
                    p[0] = p[1] = p[2] = float(val), p[3] = 1.f;
                }
                if (depth) {
                    uint8_t* p = &(*depth)[(y * w + x) * 8];
                    const float d = float(kNear / z);
                    memcpy(p, &d, 4);
                    p[4] = ck ? 0x28 : 0x08, p[5] = p[6] = p[7] = 0;
                }
            }
    };
    std::vector<float> colL(W * H * 4), colR(W * H * 4), colRFill(W * H * 4);
    std::vector<uint8_t> depL(DW * DH * 8), depR(DW * DH * 8);
    render(camL, true, W, H, &colL, nullptr);
    render(camR, false, W, H, &colR, nullptr);
    render(camL, true, DW, DH, nullptr, &depL);
    render(camR, false, DW, DH, nullptr, &depR);
    // DCS's culled right view: outside the strip and its cockpit, sky (0.25).
    colRFill = colR;
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x) {
            const double u = (x + 0.5) / W, v = (y + 0.5) / H;
            const double tx = camR.l + u * (camR.r - camR.l), ty = camR.u + v * (camR.d - camR.u);
            const bool own = tx > 0.6 && tx < 0.8 && ty > -0.6 && ty < -0.3;
            if (u * 2 - 1 < strip && !own)
                for (int k = 0; k < 3; ++k) colRFill[(y * W + x) * 4 + k] = 0.25f;
        }
    auto texture = [&](DXGI_FORMAT f, UINT w, UINT h, const void* data, UINT pitch) {
        D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA s{data, pitch, 0};
        ComPtr<ID3D11Texture2D> t;
        dev->CreateTexture2D(&d, &s, &t);
        return t;
    };
    std::vector<uint16_t> h16L(W * H * 4), h16R(W * H * 4);
    auto toHalf = [](float f) {
        uint32_t x;
        memcpy(&x, &f, 4);
        const uint32_t s = (x >> 16) & 0x8000, e = ((x >> 23) & 0xff), m = x & 0x7fffff;
        if (e < 113) return uint16_t(s);
        return uint16_t(s | ((e - 112) << 10) | (m >> 13));
    };
    for (size_t i = 0; i < h16L.size(); ++i) h16L[i] = toHalf(colL[i]), h16R[i] = toHalf(colRFill[i]);
    auto tL = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, h16L.data(), W * 8);
    auto tR = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, h16R.data(), W * 8);
    auto dL = texture(DXGI_FORMAT_R32G8X24_TYPELESS, DW, DH, depL.data(), DW * 8);
    auto dR = texture(DXGI_FORMAT_R32G8X24_TYPELESS, DW, DH, depR.data(), DW * 8);
    ComPtr<ID3D11ShaderResourceView> sL, sR;
    dev->CreateShaderResourceView(tL.Get(), nullptr, &sL);
    dev->CreateShaderResourceView(tR.Get(), nullptr, &sR);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> samp;
    dev->CreateSamplerState(&sd, &samp);

    auto desc = [&](uint32_t view, const Cam& c, ID3D11Texture2D* t, bool flag) {
        DcsVrDepthView d{};
        d.structSize = sizeof(d);
        d.version = 1;
        d.hmdView = view;
        d.flags = DCSVR_DEPTH_VALID | DCSVR_DEPTH_REVERSE_Z | DCSVR_DEPTH_INFINITE_FAR | DCSVR_DEPTH_HAS_STENCIL |
                  DCSVR_DEPTH_VIEWINV_VALID | (flag ? DCSVR_DEPTH_THREE_VIEWS : 0u);
        d.engineFrame = 7;
        d.generation = 3;
        d.format = DXGI_FORMAT_R32G8X24_TYPELESS;
        d.texture = t;
        d.texWidth = DW, d.texHeight = DH, d.sampleCount = 1;
        d.viewport[2] = float(DW), d.viewport[3] = float(DH), d.viewport[5] = 1.f;
        const auto p = Proj(c);
        memcpy(d.proj, p.data(), sizeof(d.proj));
        d.viewInv[0] = d.viewInv[5] = d.viewInv[10] = d.viewInv[15] = 1.f;
        d.viewInv[12] = float(c.x);
        d.stripNdcX = strip;
        return d;
    };
    // 1. The matrices.
    {
        const DcsVrDepthView a = desc(0, camL, dL.Get(), false), b = desc(1, camR, dR.Get(), true);
        float m[16];
        const bool ok = ThreeViewsTransform(a, b, m);
        // world point (kOrigin + 0.7, 0.4, 3): left view (0.732, 0.4, 3), right (0.668, 0.4, 3)
        auto ndc = [](const Cam& c, double x, double y, double z) {
            const double tx = x / z, ty = y / z;
            return std::array<double, 3>{(tx - c.l) / (c.r - c.l) * 2 - 1, (ty - c.d) / (c.u - c.d) * 2 - 1, kNear / z};
        };
        const auto l = ndc(camL, 0.732, 0.4, 3.0), r = ndc(camR, 0.668, 0.4, 3.0);
        double v[4] = {};
        for (int j = 0; j < 4; ++j) v[j] = l[0] * m[0 * 4 + j] + l[1] * m[1 * 4 + j] + l[2] * m[2 * 4 + j] + m[3 * 4 + j];
        const double e = std::fabs(v[0] / v[3] - r[0]) + std::fabs(v[1] / v[3] - r[1]) + std::fabs(v[2] / v[3] - r[2]);
        Check(ok && e < 1e-4, "matrices: a point's left NDC maps to its right NDC (cameras 2 km from the origin)");
    }
    DepthImport imp;
    imp.SetDevice(dev.Get());
    imp.SetWanted(DepthImport::WantedThreeViews);
    ThreeViews pass;
    auto run = [&](bool flag) -> ID3D11ShaderResourceView* {
        DcsVrDepthView a = desc(0, camL, dL.Get(), false), b = desc(1, camR, dR.Get(), flag);
        imp.Push(&a), imp.Push(&b);
        pass.BeginFrame(imp);
        return pass.Fill(dev.Get(), ctx.Get(), sL.Get(), sR.Get(), W, H, samp.Get());
    };
    ID3D11ShaderResourceView* out = run(true);
    Check(out != nullptr, "the frame with both pushes and the flag is filled");
    {
        const bool sysLoaded = GetModuleHandleW(g_systemCompiler.c_str()) != nullptr;
        const bool decoyLoaded = !g_decoy.empty() && GetModuleHandleW(g_decoy.c_str()) != nullptr;
        Check(!g_decoy.empty() && sysLoaded && !decoyLoaded,
              "the pass compiles with System32's d3dcompiler_47.dll, not a copy in the program's folder");
        if (!decoyLoaded && !g_decoy.empty()) DeleteFileW(g_decoy.c_str());
    }
    if (!out) return 1;
    // Read back the result.
    ComPtr<ID3D11Resource> res;
    out->GetResource(&res);
    D3D11_TEXTURE2D_DESC st{W, H, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ComPtr<ID3D11Texture2D> stage;
    dev->CreateTexture2D(&st, nullptr, &stage);
    ctx->CopyResource(stage.Get(), res.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    ctx->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &m);
    auto half = [](uint16_t h) {
        const uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 0x1f, mm = h & 0x3ff;
        uint32_t x = e ? (s | ((e + 112) << 23) | (mm << 13)) : s;
        float f;
        memcpy(&f, &x, 4);
        return f;
    };
    int ownBad = 0, ownN = 0, fillN = 0, panelLeak = 0, edgeN = 0, worstX = -1, worstY = -1, bigN = 0;
    double worstTx = 0, worstTy = 0;
    double errSum = 0, errMax = 0;
    for (UINT y = 4; y + 4 < H; ++y)
        for (UINT x = 4; x + 4 < W; ++x) {
            const uint16_t* p = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(m.pData) + y * m.RowPitch) + x * 4;
            const float got = half(p[0]);
            const double u = (x + 0.5) / W, v = (y + 0.5) / H;
            const double tx = camR.l + u * (camR.r - camR.l), ty = camR.u + v * (camR.d - camR.u);
            const bool own = tx > 0.6 && tx < 0.8 && ty > -0.6 && ty < -0.3;
            const double ndcx = u * 2 - 1;
            const float dcs = colRFill[(y * W + x) * 4];
            if (own || ndcx >= strip + 0.06) {
                ++ownN;
                if (std::fabs(got - half(toHalf(dcs))) > 1e-6) ++ownBad;
                continue;
            }
            if (ndcx >= strip) continue;  // the cross-fade
            // The left eye sees this wall point? (outside its frustum: not checked; near the panel: the hole test)
            const double X = camR.x + tx * kWallZ - kOrigin, txL = (X + kOrigin - camL.x) / kWallZ;
            if (txL < camL.l + 0.02 || txL > camL.r - 0.02) continue;
            const bool nearPanel = std::fabs(ty + 0.35) < 0.2 && txL > -0.40 && txL < 0.0;
            const double txP = (camR.x + tx * 0.6 - camL.x) / 0.6;  // where the panel is, in left tangents at 0.6 m
            const bool panelEdge = std::fabs(ty + 0.35) < 0.17 && txP > -0.40 && txP < 0.0;  // 1-2 depth texels round it
            if (got > 0.95f && !panelEdge) ++panelLeak;  // the white panel (the wall stays within 0.15..0.85)
            if (nearPanel || panelEdge) {
                ++edgeN;
                continue;
            }
            const double e = std::fabs(got - Wall(X, ty * kWallZ));
            if (e > errMax) worstX = int(x), worstY = int(y), worstTx = tx, worstTy = ty;
            errSum += e, errMax = std::max(errMax, e), ++fillN;
            if (e > 0.08) ++bigN;
        }
    ctx->Unmap(stage.Get(), 0);
    char b[256];
    snprintf(b, sizeof(b), "strip and own cockpit are DCS's pixels: %d of %d differ", ownBad, ownN);
    Check(ownBad == 0 && ownN > 1000, b);
    snprintf(b, sizeof(b), "filled wall matches the direct render: mean error %.4f, max %.4f over %d px (worst at %d,%d tan %.3f,%.3f; %d px above 0.08)", fillN ? errSum / fillN : 1.0,
             errMax, fillN, worstX, worstY, worstTx, worstTy, bigN);
    // Up to one depth texel around the right view's own cockpit keeps DCS's colour (the stencil is at depth resolution):
    // a fringe, counted, not an error of the fill.
    Check(fillN > 10000 && errSum / fillN < 0.01 && bigN < 60, b);
    snprintf(b, sizeof(b), "the cockpit panel does not leak into the right view's world away from its edge: %d px (%d near it)", panelLeak, edgeN);
    Check(panelLeak == 0, b);
    Check(run(false) == nullptr, "without the THREE_VIEWS flag the right periphery stays DCS's own");
    {  // the engine filled the right periphery itself (before its glass): the layer leaves it as it is
        DcsVrDepthView a = desc(0, camL, dL.Get(), false), b = desc(1, camR, dR.Get(), true);
        b.flags |= DCSVR_DEPTH_FILLED_IN_ENGINE;
        imp.Push(&a), imp.Push(&b);
        pass.BeginFrame(imp);
        Check(pass.Active() && pass.Fill(dev.Get(), ctx.Get(), sL.Get(), sR.Get(), W, H, samp.Get()) == nullptr,
              "a frame the engine filled is taken but not filled again (the layer fill is the fallback)");
    }
    {  // the engine remade its copies (a resize): the layer's depth views of the old ones let them go
        auto refs = [](IUnknown* p) {
            p->AddRef();
            return p->Release();
        };
        run(true);
        const ULONG held = refs(dL.Get());
        auto dL2 = texture(DXGI_FORMAT_R32G8X24_TYPELESS, DW, DH, depL.data(), DW * 8);
        auto dR2 = texture(DXGI_FORMAT_R32G8X24_TYPELESS, DW, DH, depR.data(), DW * 8);
        int filled = 0;
        for (int i = 0; i < 130; ++i) {
            DcsVrDepthView a = desc(0, camL, dL2.Get(), false), b = desc(1, camR, dR2.Get(), true);
            imp.Push(&a), imp.Push(&b);
            pass.BeginFrame(imp);
            filled += pass.Fill(dev.Get(), ctx.Get(), sL.Get(), sR.Get(), W, H, samp.Get()) ? 1 : 0;
        }
        const ULONG after = refs(dL.Get()), afterR = refs(dR.Get());
        char m2[200];
        snprintf(m2, sizeof(m2), "old depth copies are let go by the layer's view cache (left refs %lu while used, %lu / right %lu after %d fills on new copies)",
                 held, after, afterR, filled);
        Check(filled == 130 && held > 1 && after == 1 && afterR == 1, m2);
    }
    {  // 6. what is bound at each dispatch
        ID3D11ShaderResourceView* left[8];  // what a pass before it left in the slots
        for (auto*& v : left) v = sL.Get();
        ctx->CSSetShaderResources(0, 8, left);
        SwapDispatch(ctx.Get(), reinterpret_cast<void*>(&RecordDispatch), reinterpret_cast<void**>(&g_dispatch));
        run(true);
        SwapDispatch(ctx.Get(), reinterpret_cast<void*>(g_dispatch), nullptr);
        char text[160];
        snprintf(text, sizeof(text), "the splat has only the left depth (t2) bound, the fill all eight views (bound: %02x, %02x)",
                 g_boundAtDispatch.empty() ? 0u : g_boundAtDispatch[0], g_boundAtDispatch.size() < 2 ? 0u : g_boundAtDispatch[1]);
        Check(g_boundAtDispatch.size() == 2 && g_boundAtDispatch[0] == 0x04 && g_boundAtDispatch[1] == 0xff, text);
    }
    {  // 6. the right view's stencil changes every frame, drawn into a depth target as DCS's: read there, and from a copy
       // of it. Drawn, not cleared: the driver defect needs a source that was drawn into.
        const int kFrames = 24;
        D3D11_TEXTURE2D_DESC td{DW, DH, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT,
                                D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
        vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11Texture2D> live;
        ComPtr<ID3D11DepthStencilView> dsv;
        dev->CreateTexture2D(&td, nullptr, &live);
        dev->CreateDepthStencilView(live.Get(), &vd, &dsv);
        const HMODULE dc = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
        const char vsText[] = "float4 main(uint v : SV_VertexID) : SV_Position { return float4(v == 2 ? 3 : -1, v == 1 ? 3 : -1, 0.005, 1); }";
        ComPtr<ID3DBlob> code;
        ComPtr<ID3D11VertexShader> vs;
        if (compile && SUCCEEDED(compile(vsText, sizeof(vsText) - 1, "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &code, nullptr)))
            dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs);
        D3D11_DEPTH_STENCIL_DESC sdDesc{};
        sdDesc.DepthEnable = sdDesc.StencilEnable = TRUE;
        sdDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, sdDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
        sdDesc.StencilReadMask = sdDesc.StencilWriteMask = 0xff;
        sdDesc.FrontFace = {D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
        sdDesc.BackFace = sdDesc.FrontFace;
        ComPtr<ID3D11DepthStencilState> writes;
        dev->CreateDepthStencilState(&sdDesc, &writes);
        // The stencil after the transparents is another texture that never changes: only the one before them may decide.
        auto post = texture(DXGI_FORMAT_R32G8X24_TYPELESS, DW, DH, depR.data(), DW * 8);
        std::vector<ComPtr<ID3D11Texture2D>> shots[2];  // 0: read in place, 1: read from the copy
        for (int way = 0; way < 2; ++way)
            for (int f = 0; f < kFrames; ++f) {
                ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
                ctx->OMSetRenderTargets(0, nullptr, dsv.Get());
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx->VSSetShader(vs.Get(), nullptr, 0);
                ctx->PSSetShader(nullptr, nullptr, 0);
                // The wall, then a cockpit block that moves: where it is, DCS's own pixels are kept.
                const D3D11_VIEWPORT wall{0, 0, float(DW), float(DH), 0, 1}, block{float(10 + 9 * f), 40, 30, 60, 0, 1};
                ctx->RSSetViewports(1, &wall);
                ctx->OMSetDepthStencilState(writes.Get(), 0x08);
                ctx->Draw(3, 0);
                ctx->RSSetViewports(1, &block);
                ctx->OMSetDepthStencilState(writes.Get(), 0x28);
                ctx->Draw(3, 0);
                if (!way) ctx->OMSetRenderTargets(0, nullptr, nullptr);  // read in place: not bound as the target
                if (way) ctx->CopySubresourceRegion(dR.Get(), 0, 0, 0, 0, live.Get(), 0, nullptr);
                DcsVrDepthView l = desc(0, camL, dL.Get(), false), r = desc(1, camR, way ? dR.Get() : live.Get(), true);
                r.postTransparent = post.Get();
                r.flags |= DCSVR_DEPTH_HAS_POST_TRANSPARENT;
                imp.Push(&l), imp.Push(&r);
                pass.BeginFrame(imp);
                ID3D11ShaderResourceView* v = pass.Fill(dev.Get(), ctx.Get(), sL.Get(), sR.Get(), W, H, samp.Get());
                if (!v) continue;
                ComPtr<ID3D11Resource> image;
                v->GetResource(&image);
                ComPtr<ID3D11Texture2D> t, shot;
                image.As(&t);
                D3D11_TEXTURE2D_DESC d{};
                t->GetDesc(&d);
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                dev->CreateTexture2D(&d, nullptr, &shot);
                ctx->CopyResource(shot.Get(), t.Get());
                shots[way].push_back(shot);
            }
        const bool all = shots[0].size() == size_t(kFrames) && shots[1].size() == size_t(kFrames);
        auto pixels = [&](ID3D11Texture2D* t) {
            std::vector<uint8_t> o(size_t(W) * H * 8);
            D3D11_TEXTURE2D_DESC d{};
            t->GetDesc(&d);
            d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> st;
            dev->CreateTexture2D(&d, nullptr, &st);
            ctx->CopyResource(st.Get(), t);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return std::vector<uint8_t>();
            for (UINT y = 0; y < H; ++y) memcpy(&o[size_t(y) * W * 8], static_cast<uint8_t*>(m.pData) + size_t(y) * m.RowPitch, W * 8);
            ctx->Unmap(st.Get(), 0);
            return o;
        };
        int stale = 0, changes = 0;
        std::vector<uint8_t> before;
        for (int f = 0; all && f < kFrames; ++f) {
            const std::vector<uint8_t> want = pixels(shots[0][f].Get());
            stale += want.empty() || want != pixels(shots[1][f].Get());
            changes += f && want != before;
            before = want;
        }
        char text[160];
        snprintf(text, sizeof(text), "refilled depth copies: each frame reads its own stencil (%d of %d frames differ from a read in place; %d changes)",
                 stale, kFrames, changes);
        Check(all && stale == 0 && changes == kFrames - 1, text);
    }
    printf("%d failure(s)\n", g_fail);
    return g_fail ? 1 : 0;
}
