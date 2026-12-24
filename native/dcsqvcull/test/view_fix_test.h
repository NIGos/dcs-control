// View fixes (view_fix.h): the view tracker, the lamps' value through the upload hook. QV_VFIX_ONLY=1 runs only these tests.
#pragma once

namespace vfixtest {
using namespace vfix;

struct FakePass {
  void* vt;
  uint64_t len;
  char name[32];
};
char g_vtTag;
FakePass Named(const char* n) {
  FakePass p{&g_vtTag, strlen(n), {}};
  memcpy(p.name, n, p.len);
  return p;
}
// Frames as DCS runs them, given to the tracker as early_shaders.h does: height map, then per view G-buffer, `pass` with what happens inside
// it (f(view)), CopyToHMDPass; a mirror pass behind the last view.
template <class F>
void Frames(int count, int views, const char* pass, F f) {
  FakePass height = Named("HeightMapPass"), gb = Named("GBufferPass"), mine = Named(pass), hmd = Named("CopyToHMDPass"), mirror = Named("MirrorPass");
  for (int n = 0; n < count; ++n) {
    OnTop(&height, true), OnTop(&height, false);
    for (int v = 0; v < views; ++v) {
      OnTop(&gb, true), OnTop(&gb, false);
      OnTop(&mine, true), f(n, v), OnTop(&mine, false);
      OnTop(&hmd, true), OnTop(&hmd, false);
    }
    OnTop(&mirror, true), OnTop(&mirror, false);
  }
}
void Reset(uint32_t keys) {
  g_track = {}, g_lamps = {};
  for (auto& c : c_lamp) c = 0;
  c_lampWait = 0, g_lampNo.n = 0, g_lampNo.why = nullptr;
  g_keys = keys;
}

// --- lamps: DCS's block as sent in 2.9.34 (the parts that are read), and the light of its two lamp vertex shaders
using Block = std::array<uint8_t, kTerrainBytes>;
void Put(Block& b, size_t off, float f) { memcpy(b.data() + off, &f, 4); }
Block Terrain(float p00, float p11, float w, float h) {
  Block b;
  for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>(i * 37 + 11);
  for (size_t o = kProj; o < kProj + 64; o += 4) Put(b, o, 0);
  Put(b, kProj, p00), Put(b, kProj + 20, p11), Put(b, kProj + 8, 0.195f), Put(b, kProj + 40, -7e-8f), Put(b, kProj + 44, 0.02f), Put(b, kProj + 56, 1);
  Put(b, kOrtho, 0), Put(b, kSize, w), Put(b, kSize + 4, h);
  const float rows[8] = {1, 1, 8, 9, 1, 2, 60, 0.002f};
  for (int i = 0; i < 8; ++i) Put(b, kLampScale + 4 * i, rows[i]);
  return b;
}
// Light of a lamp of `size` metres at `d` metres: its brightness times its solid angle (pixels over pixels per radian, squared).
double Light(const void* block, double size, double d) {
  const double p00 = F32(block, kProj), px1 = p00 * F32(block, kSize) / 2;
  double px = size * px1 / d, bright = 1 + d / (F32(block, kLampDouble) * p00);
  if (const double least = F32(block, kLampMinPx); px < least) bright /= (least / px) * (least / px), px = least;
  return bright * px * px / (px1 * px1);
}
std::vector<Block> g_sent;
bool __fastcall Sent(void*, const void* data, int32_t size) {
  Block b{};
  memcpy(b.data(), data, (std::min)(static_cast<size_t>(size), b.size()));
  g_sent.push_back(b);
  return true;
}

void LampTests() {
  const Block per[2] = {Terrain(0.7807f, 0.7906f, 624, 616), Terrain(0.8007f, 0.7906f, 624, 616)};
  const Block foc[2] = {Terrain(2.6025f, 2.6355f, 1132, 1120), Terrain(2.4025f, 2.6355f, 1132, 1120)};
  const auto of = [&](int v) -> const Block& { return v < 2 ? per[v] : foc[v - 2]; };
  alignas(16) uint8_t cb[0x60] = {};
  const auto up0 = eiguard::g_cbUpdate;
  const DWORD tid0 = ptiming::g_topTid.exchange(GetCurrentThreadId());
  eiguard::g_cbUpdate = &Sent, eiguard::g_upload = &LampUpload;
  const auto send = [&](const Block& b, int32_t size = kTerrainBytes) { eiguard::CbUpdate(cb, b.data(), size); };
  const auto run = [&](int frames, int views, const char* pass = "TransparentDecalPass") {
    g_sent.clear();
    Frames(frames, views, pass, [&](int, int v) { send(of(v)); });
  };
  Reset(kLamps);
  run(4, 4);
  // frame 0: the view count is not known; frame 1: no focus yet; from frame 2 on the periphery is changed
  bool stock = true, focus = true, only = true;
  for (size_t i = 0; i < g_sent.size(); ++i) {
    const int v = static_cast<int>(i % 4);
    if (i < 8) stock = stock && (v >= 2 || g_sent[i] == of(v));
    if (v >= 2) focus = focus && g_sent[i] == of(v);
    if (i >= 8 && v < 2) {
      Block b = g_sent[i];
      only = only && b != of(v);
      memcpy(b.data() + kLampDouble, of(v).data() + kLampDouble, 4);
      only = only && b == of(v);
    }
  }
  Check(g_sent.size() == 16 && stock && focus && only, "view fixes: lamps: the focus's block goes out byte for byte, the periphery's with one value changed, from the third frame on");
  double worst = 0, was = 0;
  if (g_sent.size() == 16)
    for (int e = 0; e < 2; ++e)
      for (const double d : {20.0, 200.0, 1000.0, 5000.0, 20000.0, 60000.0})
        for (const double size : {0.05, 0.5, 5.0}) {
          const double f = Light(foc[e].data(), size, d);
          worst = (std::max)(worst, fabs(Light(g_sent[12 + e].data(), size, d) / f - 1)), was = (std::max)(was, Light(per[e].data(), size, d) / f);
          if (e == 0 && size == 0.5) printf("  view fixes: lamp at %5.0f m: light periphery / focus %.3f before, %.6f after\n", d, Light(per[e].data(), size, d) / f, Light(g_sent[12].data(), size, d) / f);
        }
  Check(worst < 1e-5 && was > 3.2, "view fixes: lamps: equal light in the periphery and the focus from 20 m to 60 km (it was up to 3.3 times)");
  Check(c_lamp[0] == 2 && c_lamp[1] == 2 && c_lamp[2] == 3 && c_lamp[3] == 3 && c_lampWait == 2, "view fixes: lamps: the counts say what was done per view");
  const auto same = [&] {
    for (size_t i = 0; i < g_sent.size(); ++i)
      if (g_sent[i] != of(static_cast<int>(i % 4))) return false;
    return !g_sent.empty();
  };
  Reset(kLamps), run(5, 2);
  bool two = g_sent.size() == 10;
  for (size_t i = 0; i < g_sent.size(); ++i) two = two && g_sent[i] == of(static_cast<int>(i % 2));
  Check(two && !g_lampNo.n, "view fixes: lamps: two views a frame (plain stereo) stay as DCS has them");
  Reset(0), run(4, 4);
  Check(same(), "view fixes: lamps: key off: nothing changes");
  Reset(kLamps), run(4, 4, "GBufferLightingPass");
  Check(same(), "view fixes: lamps: uploads of the block in other passes are left alone");
  // refusals: each a block that is not the known one; every upload goes out as it came
  struct Bad {
    const char* what;
    size_t off;
    float v;
  };
  bool refused = true;
  for (const Bad& bad : {Bad{"no projection", kProj + 56, 0}, Bad{"orthographic", kOrtho, 1}, Bad{"another value there", kLampDouble, 0.002f}, Bad{"NaN", kLampDouble, NAN}, Bad{"size", kSize, 0},
                         Bad{"minimum size", kLampMinPx, 9}}) {
    Reset(kLamps), g_sent.clear();
    bool out = true;
    Frames(4, 4, "TransparentDecalPass", [&](int, int v) {
      Block b = of(v);
      Put(b, bad.off, bad.v);
      send(b), out = out && g_sent.back() == b;
    });
    if (!out || !g_lampNo.n || c_lamp[0] || c_lamp[2]) refused = false, printf("  not refused: %s\n", bad.what);
  }
  Check(refused, "view fixes: lamps: a block that is not the known one is refused and goes out as it came");
  {  // DCS's block moved by one value or one row either way, or of another size
    bool ok = true;
    for (const int by : {-16, -4, 4, 16}) {
      float p;
      Block b = per[0];
      memcpy(b.data() + kLampScale - 32, per[0].data() + kLampScale - 32 - by, 128);
      ok = ok && LampBlock(b.data(), &p);
    }
    Reset(kLamps), g_sent.clear();
    Frames(4, 4, "TransparentDecalPass", [&](int, int v) { send(of(v), kTerrainBytes - 16); });
    Check(ok && !c_lamp[0] && !c_lamp[2], "view fixes: lamps: a layout moved by a value or a row, or another size, is not touched");
  }
  {  // the focus stops coming: the kept zoom is not used for long
    Reset(kLamps), run(4, 4);
    const uint64_t n = c_lamp[0];
    Frames(6, 4, "TransparentDecalPass", [&](int, int v) { if (v < 2) send(of(v)); });
    Check(c_lamp[0] == n + 2, "view fixes: lamps: a focus older than two frames is not used");
  }
  eiguard::g_upload = nullptr, eiguard::g_cbUpdate = up0, ptiming::g_topTid = tid0;
  Reset(0);
}

void TrackTests() {
  Reset(kLamps);
  std::string s;
  const auto note = [&](int, int) { s += static_cast<char>(g_track.View() < 0 ? '-' : '0' + g_track.View()); };
  Frames(3, 4, "X", note), Frames(2, 2, "X", note), Frames(2, 4, "X", note), Frames(2, 5, "X", note);
  Check(s == "----01230123" "01--" "----0123" "0123-" "-----", "view fixes: the view is told only after a frame of four views");
  printf("  view fixes: views %s\n", s.c_str());
  Reset(0);
}

// --- the far ground's shade: DCS's own SSAO.fx on drawn scenes (WARP), in the sizes and zooms of a real flight
struct View {
  float p00, p11;
  UINT w, h;
};
constexpr View kPer{0.7807f, 0.7906f, 624, 616}, kFoc{2.6025f, 2.6355f, 1132, 1120};
struct Pic {
  std::vector<float> ao;  // w x h, 1 = no shade
  UINT w = 0;
};
// From `height` metres over flat ground (y up), the head level or rolled by `roll` degrees, with a wall across at `wall` metres (0: none) of `top` metres.
bool Shade(estest::Warp& w, ID3D11VertexShader* vs, ID3D11PixelShader* ps, const View& v, float height, float wall, float top, Pic* out, double roll = 0) {
  const double sr = sin(roll * 3.14159265358979 / 180), cr = cos(roll * 3.14159265358979 / 180);  // the ground's normal in the view: (sr, cr, 0)
  constexpr float kNear = 0.02f, kP22 = -7.1429e-8f;
  std::vector<float> depth(static_cast<size_t>(v.w) * v.h), norm(depth.size() * 4 * 6);
  std::vector<uint32_t> stencil(depth.size() * 2, 0u);
  const size_t slice = depth.size() * 4;
  for (UINT y = 0; y < v.h; ++y)
    for (UINT x = 0; x < v.w; ++x) {
      const size_t i = static_cast<size_t>(y) * v.w + x;
      const double ty = cr * (1 - 2 * (y + 0.5) / v.h) / v.p11 + sr * (2 * (x + 0.5) / v.w - 1) / v.p00;  // up per metre of depth
      double z = ty < 0 ? -height / ty : 1e30;
      const bool onWall = wall > 0 && z > wall && wall * ty < top - height;
      if (onWall) z = wall;
      depth[i] = z > 2.7e5 ? 0.0f : static_cast<float>(kP22 + kNear / z);
      float* n4 = &norm[slice * 4 + i * 4];  // t4.xy: normal x and z
      const double px = onWall ? 0 : sr / (sr + cr), pz = onWall ? -1 : 0;  // packNormal.hlsl: x and z over |x| + |y| + |z|, then their sum and difference
      n4[0] = static_cast<float>(0.5 + 0.5 * (px + pz)), n4[1] = static_cast<float>(0.5 + 0.5 * (px - pz));
      norm[slice * 2 + i * 4] = 1.0f;  // t2.x > 0.5: y up
    }
  uint32_t cb0[8] = {};
  cb0[2] = eshd::FBits(3.0f), cb0[6] = v.w, cb0[7] = v.h;
  std::vector<uint32_t> cb7(eshd::kCb7Bytes / 4, 0u);
  const double id[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
  const double p[4][4] = {{v.p00, 0, 0, 0}, {0, v.p11, 0, 0}, {0, 0, kP22, 1}, {0, 0, kNear, 0}};  // rows: x y z w of a row vector
  double inv[4][4];
  eshd::Inv4(p, inv);
  eshd::StoreCols(id, &cb7[32]), eshd::StoreCols(p, &cb7[64]), eshd::StoreCols(inv, &cb7[80]);
  using Microsoft::WRL::ComPtr;
  ComPtr<ID3D11Texture2D> t[3], rt[2], st;
  ComPtr<ID3D11ShaderResourceView> srv[3];
  ComPtr<ID3D11RenderTargetView> rtv[2];
  ComPtr<ID3D11Buffer> cb[2];
  D3D11_TEXTURE2D_DESC td{v.w, v.h, 1, 6, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
  D3D11_SUBRESOURCE_DATA sd[6];
  for (int s = 0; s < 6; ++s) sd[s] = {&norm[slice * s], v.w * 16, 0};
  bool ok = SUCCEEDED(w.d->CreateTexture2D(&td, sd, &t[0]));
  td.ArraySize = 1, td.Format = DXGI_FORMAT_R32_FLOAT, sd[0] = {depth.data(), v.w * 4, 0};
  ok = ok && SUCCEEDED(w.d->CreateTexture2D(&td, sd, &t[1]));
  td.Format = DXGI_FORMAT_R32G32_UINT, sd[0] = {stencil.data(), v.w * 8, 0};
  ok = ok && SUCCEEDED(w.d->CreateTexture2D(&td, sd, &t[2]));
  for (int i = 0; i < 3; ++i) ok = ok && SUCCEEDED(w.d->CreateShaderResourceView(t[i].Get(), nullptr, &srv[i]));
  td.Format = DXGI_FORMAT_R32_FLOAT, td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (int i = 0; i < 2; ++i) ok = ok && SUCCEEDED(w.d->CreateTexture2D(&td, nullptr, &rt[i])) && SUCCEEDED(w.d->CreateRenderTargetView(rt[i].Get(), nullptr, &rtv[i]));
  td.BindFlags = 0, td.Usage = D3D11_USAGE_STAGING, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ok = ok && SUCCEEDED(w.d->CreateTexture2D(&td, nullptr, &st));
  D3D11_BUFFER_DESC bd{32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  D3D11_SUBRESOURCE_DATA c0{cb0}, c7{cb7.data()};
  ok = ok && SUCCEEDED(w.d->CreateBuffer(&bd, &c0, &cb[0]));
  bd.ByteWidth = eshd::kCb7Bytes;
  ok = ok && SUCCEEDED(w.d->CreateBuffer(&bd, &c7, &cb[1]));
  if (!ok) return false;
  ID3D11RenderTargetView* rts[2] = {rtv[0].Get(), rtv[1].Get()};
  ID3D11ShaderResourceView* srvs[3] = {srv[0].Get(), srv[1].Get(), srv[2].Get()};
  ID3D11Buffer* cbs[8] = {cb[0].Get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, cb[1].Get()};
  D3D11_VIEWPORT vp{0, 0, static_cast<float>(v.w), static_cast<float>(v.h), 0, 1};
  w.c->ClearState();
  w.c->OMSetRenderTargets(2, rts, nullptr), w.c->RSSetViewports(1, &vp);
  Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs;
  D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE};
  w.d->CreateRasterizerState(&rd, &rs), w.c->RSSetState(rs.Get());
  w.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  w.c->VSSetShader(vs, nullptr, 0), w.c->PSSetShader(ps, nullptr, 0);
  w.c->PSSetShaderResources(0, 3, srvs), w.c->PSSetConstantBuffers(0, 8, cbs);
  w.c->Draw(4, 0);
  w.c->ClearState();
  w.c->CopyResource(st.Get(), rt[0].Get());
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(w.c->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
  out->ao.resize(depth.size()), out->w = v.w;
  for (UINT y = 0; y < v.h; ++y) memcpy(&out->ao[static_cast<size_t>(y) * v.w], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, v.w * 4);
  w.c->Unmap(st.Get(), 0);
  return true;
}
// Sky light left on the ground within 6 pixels of `z` metres (what DCS's blur averages), after its pow(x, 3).
double Left(const Pic& p, const View& v, float height, double z, double roll = 0) {
  const double sr = sin(roll * 3.14159265358979 / 180), cr = cos(roll * 3.14159265358979 / 180);
  double sum = 0, c = 0;
  for (UINT x = 0; x < p.w; ++x) {
    const double ty = (-height / z - sr * (2 * (x + 0.5) / v.w - 1) / v.p00) / cr;  // that distance in this column
    const int row = static_cast<int>((1 - v.p11 * ty) / 2 * v.h);
    for (int y = row - 6; y <= row + 6; ++y)
      if (y >= 0 && y < static_cast<int>(v.h)) sum += p.ao[static_cast<size_t>(y) * p.w + x], ++c;
  }
  return c ? pow(sum / c, 3) : 1;
}
std::string FixtureLift(const char* text) {
  std::string out;
  return eshd::PatchSsaoLift(text, &out) ? out : "refused";
}
void ShadeTests() {
  const std::string line = eshd::kSsaoLift;
  Check(FixtureLift(("a;\r\n\t" + line + "\r\nb;").c_str()) == "a;\r\n\t" + std::string(eshd::kSsaoLiftPx) + "\r\nb;" && FixtureLift("a") == "refused" && FixtureLift((line + line).c_str()) == "refused",
        "view fixes: shade: one line changes, and a text without it or with two of it is refused");
  if (!dcsinstall::Found()) return QvSkip("view fixes: shade: no DCS install\n");
  eshd::SsaoBuild b;
  const bool built = eshd::BuildSsao(dcsinstall::Shaders(), &b), lifted = built && eshd::BuildSsaoLift(dcsinstall::Shaders(), &b);
  if (!lifted) printf("  view fixes: %s %s\n", b.why.c_str(), b.liftWhy.c_str());
  Check(lifted, "view fixes: shade: our build of DCS's installed SSAO.fx is the tested code (64 and 128)");
  if (!lifted) {
    uint32_t len;
    std::string src, var, lift, why;
    eshd::TreeInclude::ReadAll(dcsinstall::Shaders() + L"deferred\\SSAO.fx", &src);
    std::vector<uint8_t> code;
    if (eshd::PatchSsaoSource(src, &var, &why) && eshd::PatchSsaoLift(var, &lift))
      for (int k = 0; k < 2; ++k)
        if (eshd::CompileSsao(lift + eshd::kSsaoEntries, dcsinstall::Shaders(), eshd::kSsaoEntry[k], &code, &why)) {
          const uint64_t h = eshd::ShexHash(code, &len);
          printf("  view fixes: code %d: %016llx %u\n", k, static_cast<unsigned long long>(h), len);
        }
    return;
  }
  estest::Warp w;
  if (!w.Make()) return QvSkip("view fixes: shade: no WARP\n");
  ID3D11Device* const dev0 = eshd::g_dev;
  ID3D11DeviceContext* const ctx0 = eshd::g_ctx;
  eshd::g_dev = w.d, eshd::g_ssao.blobs = b;
  Check(eshd::CreateSsaoObjects() && eshd::g_ssao.lift[0] && eshd::g_ssao.lift[1], "view fixes: shade: the builds create on a device");
  double leastPer = 1, leastNew = 1, leastFoc = 1;
  bool same = true, drawn = true;
  for (const double roll : {0.0, 10.0})
    for (const float h : {150.0f, 500.0f, 1500.0f}) {
      Pic s, n, f, fn;
      drawn = drawn && Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.ours[1], kPer, h, 0, 0, &s, roll) && Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.lift[1], kPer, h, 0, 0, &n, roll) &&
              Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.ours[1], kFoc, h, 0, 0, &f, roll) && Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.lift[1], kFoc, h, 0, 0, &fn, roll);
      if (!drawn) break;
      same = same && f.ao == fn.ao;
      for (const double z : {3000.0, 10000.0}) {
        const double ls = Left(s, kPer, h, z, roll), ln = Left(n, kPer, h, z, roll), lf = Left(f, kFoc, h, z, roll);
        printf("  view fixes: flat ground from %4.0f m at %5.0f m, head rolled %2.0f deg: sky light left: periphery %.3f -> %.3f, focus %.3f\n", h, z, roll, ls, ln, lf);
        leastPer = (std::min)(leastPer, ls), leastNew = (std::min)(leastNew, ln), leastFoc = (std::min)(leastFoc, lf);
      }
    }
  Check(drawn && leastPer < 0.85 && leastFoc > 0.995, "view fixes: shade: as DCS has it flat ground at 3 and 10 km darkens itself in the periphery and not in the focus (128 samples)");
  Check(drawn && leastNew > 0.995, "view fixes: shade: with the larger lift it does not in the periphery either");
  Check(drawn && same, "view fixes: shade: at the focus's pixel size our build gives DCS's picture bit for bit");
  {  // what must stay: the shade at the foot of a wall
    for (const float wall : {20.0f, 100.0f, 400.0f}) {
      Pic s, n, f;
      const float eye = wall * 0.1f, top = wall * 0.4f;
      if (!Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.ours[1], kPer, eye, wall, top, &s) || !Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.lift[1], kPer, eye, wall, top, &n) ||
          !Shade(w, eshd::g_ssao.fpVs, eshd::g_ssao.ours[1], kFoc, eye, wall, top, &f))
        break;
      const auto dark = [&](const Pic& p, const View& v) { return 1 - Left(p, v, eye, wall); };
      printf("  view fixes: foot of a wall at %3.0f m: shade periphery %.3f -> %.3f, focus %.3f\n", wall, dark(s, kPer), dark(n, kPer), dark(f, kFoc));
      if (wall < 50) Check(dark(n, kPer) > 0.75 * dark(s, kPer), "view fixes: shade: the shade at the foot of a near wall stays");
    }
  }
  // the draw: periphery ours, focus DCS's own object, whatever the water skip says
  eshd::g_ctx = w.c;
  ID3D11PixelShader *dcs = nullptr, *at = nullptr;
  w.d->CreatePixelShader(b.stock[1].data(), b.stock[1].size(), nullptr, &dcs);
  eshd::g_ssao.ident[0] = dcs, eshd::g_ssao.identKind[0] = 1, eshd::g_ssao.nIdent = 1;
  const uint32_t mask0 = eshd::g_mask.load();
  std::string got;
  const auto draws = [&](uint32_t keys, uint32_t mask, int views) {
    Reset(keys), eshd::g_mask = mask, got.clear();
    for (auto& c : c_shade) c = 0;
    Frames(2, views, "SSAOPass", [&](int n, int) {
      w.c->PSSetShader(dcs, nullptr, 0);
      ID3D11PixelShader* back = eshd::SsaoPre(w.c);
      w.c->PSGetShader(&at, nullptr, nullptr);
      if (n) got += at == dcs ? 'd' : at == eshd::g_ssao.lift[1] ? 'L' : at == eshd::g_ssao.variant[1] ? 'w' : '?';
      at->Release();
      if (back) back->Release();
    });
    return got;
  };
  const bool swaps = draws(kShade, 0, 4) == "LLdd" && c_shade[0] == 1 && c_shade[1] == 1 && c_shade[2] == 1 && c_shade[3] == 1 && draws(kShade, 1, 4) == "LLww" && draws(0, 1, 4) == "wwww" &&
                     draws(0, 0, 4) == "dddd" && draws(kShade, 0, 2) == "dd" && draws(kLamps, 0, 4) == "dddd";
  ID3D11PixelShader* const kept = eshd::g_ssao.lift[1];
  eshd::g_ssao.lift[1] = nullptr;
  Check(swaps && draws(kShade, 0, 4) == "dddd", "view fixes: shade: the periphery's draws get our build, the focus's DCS's own, plain stereo and a missing build stay stock");
  eshd::g_ssao.lift[1] = kept;
  eshd::g_mask = mask0, eshd::g_ssao.nIdent = 0, eshd::g_ssao.ident[0] = nullptr;
  Reset(0);
  eshd::ReleaseSsaoObjects();
  dcs->Release();
  eshd::g_ctx = ctx0, eshd::g_dev = dev0;
}

void Run() {
  TrackTests();
  LampTests();
  ShadeTests();
}
}  // namespace vfixtest
