// What the terrain item tests share (terrain_hold_test.h, empty_item_*_test.h, all_levers_test.h): a small target with one triangle's shaders and buffers on a
// WARP device, and the few of DCS's objects a fake draw needs.
#pragma once

namespace terrig {

struct FakeCb {  // SConstantBuffer
  uint8_t raw[0x60] = {};
  std::vector<uint8_t> backing;
  explicit FakeCb(uint32_t size) : backing(size, 0) {
    uint8_t* b = backing.data();
    memcpy(raw + 0x20, &b, 8);
    memcpy(raw + 0x28, &size, 4);
  }
};

constexpr int kW = 64, kH = 64;
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Texture2D* rt[2] = {};
  ID3D11RenderTargetView* rtv[2] = {};
  ID3D11Texture2D* staging = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  ID3D11Buffer* vb2 = nullptr;  // another geometry (the same buffer object given another D3D buffer)
  ID3D11Buffer* ib = nullptr;
  ID3D11Buffer* cbuf = nullptr;  // the FX constant buffer's D3D buffer
  bool ok = false;
};
Rig g;
std::vector<uint8_t> g_renderer(0x2200, 0);
uint8_t g_curShader[0x1c0];           // renderer+0xe0: the current shader object (+0x1b0 = its stream count)

const char* kVs =
    "cbuffer C : register(b0) { float4 os; float4 col; float4 fa; };"  // fa: a frame variable no item writes
    "cbuffer V : register(b7) { float4 view; };"  // bound by the pass (DCS's cPerView), zero when unbound
    "struct O { float4 p : SV_Position; float4 c : COLOR; };"
    "O main(float2 p : POSITION) { O o; o.p = float4(p * os.zw + os.xy, 0, 1); o.c = col + view + fa; return o; }";
const char* kPs =
    "cbuffer C : register(b0) { float4 os; float4 col; float4 fa; };"
    "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return c * float4(1, 1, 1, 1) + col * 0; }";

bool Compile(const char* src, const char* target, ID3DBlob** out) {
  ID3DBlob* err = nullptr;
  static auto compile = [] {
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    return dll ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  }();
  if (!compile) return false;
  const HRESULT hr = compile(src, strlen(src), nullptr, nullptr, nullptr, "main", target, 0, 0, out, &err);
  if (err) err->Release();
  return SUCCEEDED(hr);
}
D3D_DRIVER_TYPE g_driver = D3D_DRIVER_TYPE_WARP;  // a bench asks for the GPU
bool Create() {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (!g.dev && FAILED(D3D11CreateDevice(nullptr, g_driver, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr,
                               &g.ctx)))
    return false;
  D3D11_TEXTURE2D_DESC td = {};
  td.Width = kW, td.Height = kH, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (int i = 0; i < 2; ++i)
    if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.rt[i])) ||
        FAILED(g.dev->CreateRenderTargetView(g.rt[i], nullptr, &g.rtv[i])))
      return false;
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &g.staging))) return false;
  ID3DBlob *vsb = nullptr, *psb = nullptr;
  if (!Compile(kVs, "vs_5_0", &vsb) || !Compile(kPs, "ps_5_0", &psb)) return false;
  g.dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g.vs);
  g.dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g.ps);
  D3D11_INPUT_ELEMENT_DESC ie = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
  g.dev->CreateInputLayout(&ie, 1, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g.il);
  vsb->Release(), psb->Release();
  const float verts[6] = {0, 0, 1, 0, 0.5f, 1};
  const uint16_t idx[3] = {0, 2, 1};
  D3D11_BUFFER_DESC bd = {};
  bd.Usage = D3D11_USAGE_DEFAULT;
  D3D11_SUBRESOURCE_DATA sd = {};
  bd.ByteWidth = sizeof(verts), bd.BindFlags = D3D11_BIND_VERTEX_BUFFER, sd.pSysMem = verts;
  g.dev->CreateBuffer(&bd, &sd, &g.vb);
  const float verts2[6] = {0, 0.2f, 1, 0.8f, 0.1f, 1};
  sd.pSysMem = verts2;
  g.dev->CreateBuffer(&bd, &sd, &g.vb2);
  bd.ByteWidth = sizeof(idx), bd.BindFlags = D3D11_BIND_INDEX_BUFFER, sd.pSysMem = idx;
  g.dev->CreateBuffer(&bd, &sd, &g.ib);
  bd.ByteWidth = 48, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  g.dev->CreateBuffer(&bd, nullptr, &g.cbuf);
  g.ok = g.vs && g.ps && g.il && g.vb && g.ib && g.cbuf;
  return g.ok;
}
void Destroy() {
  for (IUnknown* u : std::initializer_list<IUnknown*>{g.rtv[0], g.rtv[1], g.rt[0], g.rt[1], g.staging, g.vs, g.ps,
                                                      g.il, g.vb, g.vb2, g.ib, g.cbuf})
    if (u) u->Release();
  if (g.ctx) g.ctx->ClearState(), g.ctx->Release();
  if (g.dev) g.dev->Release();
  g = Rig{};
}
std::vector<uint8_t> Read(int t) {
  g.ctx->CopyResource(g.staging, g.rt[t]);
  D3D11_MAPPED_SUBRESOURCE m = {};
  std::vector<uint8_t> out(kW * kH * 4);
  if (SUCCEEDED(g.ctx->Map(g.staging, 0, D3D11_MAP_READ, 0, &m))) {
    for (int y = 0; y < kH; ++y) memcpy(&out[y * kW * 4], static_cast<uint8_t*>(m.pData) + y * m.RowPitch, kW * 4);
    g.ctx->Unmap(g.staging, 0);
  }
  return out;
}

}  // namespace terrig
