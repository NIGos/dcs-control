// Offline probe of pep_proto_patch.h on this GPU (development only).
//  1. every DCS vertex shader named on the command line (DXBC files): PatchVsAffine + NvAPI CreateVertexShaderEx;
//  2. functional: a synthetic VS patched the same way, drawn once under single-pass stereo (RT index offset 1,
//     independent viewport masks) into a 2-slice array; slice 0 must hold the stock triangle, slice 1 the triangle
//     moved by pos2.xy = a * pos.xy + b * pos.w; the stock VS under stereo must leave slice 1 empty.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

void Log(const char*, ...) {}
std::wstring g_dir;
#include "../../native/dcsqvcull/src/per_eye_pass.h"
#include "../../native/dcsqvcull/src/nvapi_sps_min.h"
#include "pep_proto_patch.h"

static std::vector<uint8_t> ReadAll(const char* p) {
  std::vector<uint8_t> b;
  FILE* f = nullptr;
  if (fopen_s(&f, p, "rb") || !f) return b;
  fseek(f, 0, SEEK_END);
  b.resize(ftell(f));
  fseek(f, 0, SEEK_SET);
  fread(b.data(), 1, b.size(), f);
  fclose(f);
  return b;
}

int main(int argc, char** argv) {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    printf("no device\n");
    return 1;
  }
  nvsps::Api api;
  const int b = nvsps::Bind(LoadLibraryW(L"nvapi64.dll"), api);
  nvsps::QuerySps q{nvsps::kQuerySpsVer, 0};
  const int qs = b == 0 ? api.query(dev, &q) : -99;
  printf("nvapi bind %d query %d bits 0x%x\n", b, qs, q.bits);
  if (b || qs || !(q.bits & 2)) return 2;
  nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                  nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
  nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
  int okN = 0, badN = 0;
  for (int i = 1; i < argc; ++i) {
    std::vector<uint8_t> in = ReadAll(argv[i]), out;
    uint32_t slot = 0;
    const int why = pepp::PatchVsAffine(in.data(), in.size(), out, &slot);
    int st = -1;
    ID3D11VertexShader* vs = nullptr;
    if (why == pepp::kCwOk) {
      st = api.createVsEx(dev, out.data(), out.size(), nullptr, &args, &vs);
      ID3D11VertexShader* plain = nullptr;
      const HRESULT hr = dev->CreateVertexShader(out.data(), out.size(), nullptr, &plain);  // the runtime's own validation
      if (plain) plain->Release();
      if (FAILED(hr)) st = 1000 + (hr & 0xfff);
    }
    const char* name = strrchr(argv[i], '\\');
    printf("%s: %s, slot %u, %zu -> %zu B, nvapi %d%s\n", name ? name + 1 : argv[i], pepp::CloneWhyName(why), slot, in.size(),
           out.size(), st, vs ? "" : " NO SHADER");
    (vs && st == 0) ? ++okN : ++badN;
    if (vs) vs->Release();
  }
  printf("DCS shaders: %d cloned and created, %d not\n", okN, badN);

  // 2. functional
  const char* vsSrc =
      "struct O { float4 p : SV_Position; float2 t : TEXCOORD0; };\n"
      "cbuffer K : register(b0) { float4 m; }\n"
      "O main(uint id : SV_VertexID) { O o; float2 v[3] = { float2(-0.2, -0.2), float2(0.2, -0.2), float2(0.0, 0.2) };\n"
      "  float w = 2.0 + m.x; o.p = float4(v[id] * w, 0.5 * w, w); o.t = v[id]; return o; }\n";
  const char* psSrc = "float4 main(float4 p : SV_Position, float2 t : TEXCOORD0) : SV_Target { return float4(1, t, 1); }\n";
  ID3DBlob *vb = nullptr, *pb = nullptr, *err = nullptr;
  if (FAILED(D3DCompile(vsSrc, strlen(vsSrc), "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &err)) ||
      FAILED(D3DCompile(psSrc, strlen(psSrc), "ps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &pb, &err))) {
    printf("compile: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
    return 3;
  }
  std::vector<uint8_t> clone;
  uint32_t slot = 0;
  const int why = pepp::PatchVsAffine(static_cast<const uint8_t*>(vb->GetBufferPointer()), vb->GetBufferSize(), clone, &slot);
  ID3D11VertexShader *vsStock = nullptr, *vsClone = nullptr;
  ID3D11PixelShader* ps = nullptr;
  dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vsStock);
  const int st = why == pepp::kCwOk ? api.createVsEx(dev, clone.data(), clone.size(), nullptr, &args, &vsClone) : -1;
  dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps);
  printf("synthetic clone: %s slot %u nvapi %d\n", pepp::CloneWhyName(why), slot, st);
  if (!vsClone) return 4;
  const UINT W = 64, H = 64;
  D3D11_TEXTURE2D_DESC td = {W, H, 1, 2, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  ID3D11Texture2D* rt = nullptr;
  dev->CreateTexture2D(&td, nullptr, &rt);
  D3D11_RENDER_TARGET_VIEW_DESC rv = {};
  rv.Format = td.Format, rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY, rv.Texture2DArray.ArraySize = 2;
  ID3D11RenderTargetView* rtv = nullptr;
  dev->CreateRenderTargetView(rt, &rv, &rtv);
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* rb = nullptr;
  dev->CreateTexture2D(&td, nullptr, &rb);
  const float aff[4] = {2.0f, 2.0f, 0.5f, 0.0f};  // a.x a.y b.x b.y: view 1 = 2x larger, shifted right by 0.5 w
  const float k0[4] = {0.5f, 0, 0, 0};
  ID3D11Buffer *cbA = nullptr, *cbK = nullptr;
  D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  D3D11_SUBRESOURCE_DATA sd = {aff, 0, 0};
  dev->CreateBuffer(&bd, &sd, &cbA);
  sd.pSysMem = k0;
  dev->CreateBuffer(&bd, &sd, &cbK);
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
  ID3D11RasterizerState* rs = nullptr;
  dev->CreateRasterizerState(&rd, &rs);
  for (int pass = 0; pass < 2; ++pass) {
    const float z[4] = {0, 0, 0, 0};
    ctx->ClearRenderTargetView(rtv, z);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const D3D11_VIEWPORT vps[2] = {{0, 0, (float)W, (float)H, 0, 1}, {0, 0, (float)W, (float)H, 0, 1}};
    ctx->RSSetViewports(2, vps);
    ctx->RSSetState(rs);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(pass ? vsStock : vsClone, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &cbK);
    ctx->VSSetConstantBuffers(slot, 1, &cbA);
    ctx->PSSetShader(ps, nullptr, 0);
    const int on = api.setMode(ctx, 2, 1, 1);
    ctx->Draw(3, 0);
    api.setMode(ctx, 1, 0, 0);
    ctx->CopyResource(rb, rt);
    int cnt[2] = {}, minx[2] = {999, 999}, maxx[2] = {-1, -1}, miny[2] = {999, 999}, maxy[2] = {-1, -1};
    for (UINT s = 0; s < 2; ++s) {
      D3D11_MAPPED_SUBRESOURCE m;
      ctx->Map(rb, D3D11CalcSubresource(0, s, 1), D3D11_MAP_READ, 0, &m);
      for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
          if (static_cast<const uint8_t*>(m.pData)[y * m.RowPitch + 4 * x] > 128) {
            ++cnt[s];
            minx[s] = (std::min)(minx[s], (int)x), maxx[s] = (std::max)(maxx[s], (int)x);
            miny[s] = (std::min)(miny[s], (int)y), maxy[s] = (std::max)(maxy[s], (int)y);
          }
      ctx->Unmap(rb, D3D11CalcSubresource(0, s, 1));
    }
    printf("%s VS under stereo (set %d): slice 0 %d px x %d..%d y %d..%d | slice 1 %d px x %d..%d y %d..%d\n",
           pass ? "stock" : "clone", on, cnt[0], minx[0], maxx[0], miny[0], maxy[0], cnt[1], minx[1], maxx[1], miny[1], maxy[1]);
  }
  // expected, clone: slice 0 ndc x -0.2..0.2 -> px 25..38; slice 1 x' = 2x + 0.5 -> -0.1..0.9 -> px 28..60, y' = 2y -> px 19..44
  return 0;
}
