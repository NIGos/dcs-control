// GitHub #79: a scene overlay typed HELMET (the F-4E's and F-14's tinted visor) in the symbology export and in the frame
// generation that takes the symbols out and puts them back. Included inside namespace r95pipe, before the run.
// A generated frame is made as OFXR makes it (hud_symbology.hlsl): the real frame less E, moved with the scene, plus E
// where it was; against the frame DCS would have drawn there. The scene moves by whole pixels, so the motion itself is
// exact and what is left is the overlay's error. QV_OFXR_HUD_HLSL=<hud_symbology.hlsl>: also with OFXR's own shader.
#pragma once

constexpr int kVisorMove = 6;  // the scene's motion from the real frame to the generated one (view pixels)

inline uint8_t Enc8(double l) {
  l = std::min(1.0, std::max(0.0, l));
  const double s = l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
  return static_cast<uint8_t>(s * 255 + 0.5);
}

// Mean difference of the generated frame from the true one in 8-bit codes, inside and outside the window, and how
// sharply it stops at the window's edge (the rows / columns 2 px inside less those 2 px outside).
struct VisorErr {
  bool win = false;
  int winW = 0, winH = 0;
  double in = 0, out = 0, edge = 0;
};
VisorErr Measure(const csy::EmissionView& m, const std::vector<uint8_t>& gen, const std::vector<uint8_t>& truth, int v) {
  VisorErr e;
  e.win = (m.flags & csy::view_flags::present) != 0;
  e.winW = int(m.winW), e.winH = int(m.winH);
  double sum[4] = {};
  int n[4] = {};
  for (int y = 0; y < int(kOH[v]); ++y)
    for (int x = 0; x < int(kOW[v]); ++x) {
      const size_t at = (size_t(y) * kOW[v] + x) * 4;
      double d = 0;
      for (int c = 0; c < 3; ++c) d += std::abs(int(gen[at + c]) - int(truth[at + c])) / 3.0;
      const int dist = std::max(std::max(int(m.winX) - x, x - int(m.winX + m.winW) + 1),
                               std::max(int(m.winY) - y, y - int(m.winY + m.winH) + 1));  // > 0 outside
      const bool inside = e.win && dist <= 0;
      sum[inside ? 0 : 1] += d, ++n[inside ? 0 : 1];
      if (e.win && dist > -2 && dist <= 0) sum[2] += d, ++n[2];
      if (e.win && dist > 0 && dist <= 2) sum[3] += d, ++n[3];
    }
  for (int i = 0; i < 4; ++i) sum[i] /= std::max(n[i], 1);
  e.in = sum[0], e.out = sum[1], e.edge = n[3] ? sum[2] - sum[3] : 0;
  return e;
}

std::vector<uint8_t> Moved(const std::vector<uint8_t>& f, int v, int by) {
  std::vector<uint8_t> o(f.size());
  const int W = int(kOW[v]);
  for (int y = 0; y < int(kOH[v]); ++y)
    for (int x = 0; x < W; ++x) memcpy(&o[(size_t(y) * W + (x + by) % W) * 4], &f[(size_t(y) * W + x) * 4], 4);
  return o;
}

// OFXR's additive path, computed.
std::vector<uint8_t> Generate(const csy::EmissionView& m, const Atl& a, const std::vector<uint8_t>& f, int v) {
  std::vector<uint8_t> clean = f;
  auto each = [&](auto&& fn) {
    if (m.flags & csy::view_flags::present)
      for (uint32_t j = 0; j < m.winH; ++j)
        for (uint32_t i = 0; i < m.winW; ++i) {
          const size_t at = size_t(m.y + j) * a.W + m.x + i;
          if (a.cls[at] == 1 || a.cls[at] == 2)
            for (int c = 0; c < 3; ++c) fn((size_t(m.winY + j) * kOW[v] + m.winX + i) * 4 + c, a.E[at * 4 + c]);
        }
  };
  each([&](size_t p, double e) { if (e != 0) clean[p] = Enc8(Dec8(f[p]) - e); });
  std::vector<uint8_t> g = Moved(clean, v, kVisorMove);
  each([&](size_t p, double e) { if (e != 0) g[p] = Enc8(Dec8(g[p]) + e); });
  return g;
}

// The same through OFXR's own HudRemovePS / HudReaddPS (each view as an eye image of its own; HelmetToSource identity).
struct OfxrHud {
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader *rem = nullptr, *add = nullptr;
  ID3D11BlendState *plus = nullptr, *minus = nullptr;
  ~OfxrHud() { Rel(vs), Rel(rem), Rel(add), Rel(plus), Rel(minus); }
  bool Load(ID3D11Device* dev) {
    char path[1024];
    size_t n = 0;
    if (getenv_s(&n, path, "QV_OFXR_HUD_HLSL") || !n) return false;
    std::string src;
    FILE* fp = nullptr;
    if (fopen_s(&fp, path, "rb") || !fp) return false;
    char buf[4096];
    for (size_t k; (k = fread(buf, 1, sizeof(buf), fp)) > 0;) src.append(buf, k);
    fclose(fp);
    std::vector<uint8_t> a, b, c;
    auto comp = [&](const char* entry, const char* target, std::vector<uint8_t>& o) {
      return CompileTo(("#define " + std::string(entry) + " main\n" + src).c_str(), target, o);
    };
    D3D11_BLEND_DESC bd{};
    auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE, rt.SrcBlend = rt.DestBlend = rt.SrcBlendAlpha = rt.DestBlendAlpha = D3D11_BLEND_ONE;
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD, rt.RenderTargetWriteMask = 7;
    bool ok = comp("HudFullscreenVS", "vs_5_0", a) && comp("HudRemovePS", "ps_5_0", b) && comp("HudReaddPS", "ps_5_0", c) &&
              SUCCEEDED(dev->CreateVertexShader(a.data(), a.size(), nullptr, &vs)) &&
              SUCCEEDED(dev->CreatePixelShader(b.data(), b.size(), nullptr, &rem)) &&
              SUCCEEDED(dev->CreatePixelShader(c.data(), c.size(), nullptr, &add)) &&
              SUCCEEDED(dev->CreateBlendState(&bd, &plus));
    rt.BlendOp = D3D11_BLEND_OP_REV_SUBTRACT;
    ok = ok && SUCCEEDED(dev->CreateBlendState(&bd, &minus));
    return ok;
  }
  // One pass over `dst`; image: what HudRemovePS reads.
  std::vector<uint8_t> Run(Rig& r, const csy::EmissionView& m, const Atl& a, const std::vector<uint8_t>& image,
                           const std::vector<uint8_t>& dst, int v, bool remove) {
    const UINT W = kOW[v], H = kOH[v];
    struct {
      float eye[4];
      uint32_t pa[4], pw[4], fa[4], fw[4];
      float rect[4], rot[4], tt[4], st[4], smooth, shape;
      uint32_t flags, slice;
      int32_t off[2];
      uint32_t srcSlice, pad;
      float hel[4];
    } k{};
    k.eye[2] = float(W), k.eye[3] = float(H);
    const uint32_t pa[4] = {m.x, m.y, m.winX, m.winY}, pw[4] = {m.winW, m.winH, m.outW, m.outH};
    memcpy(k.pa, pa, 16), memcpy(k.pw, pw, 16);
    k.rect[0] = k.rect[1] = 2, k.rect[2] = k.rect[3] = 3;  // no focus view in this image
    k.rot[3] = k.hel[3] = 1;
    memcpy(k.tt, kFov[v], 16), memcpy(k.st, kFov[v], 16);
    k.flags = (m.flags & csy::view_flags::present) ? 1u : 0u;
    if (!remove) k.flags |= 64;
    ID3D11Texture2D *im = nullptr, *tg = nullptr, *e = nullptr, *c = nullptr, *st = nullptr;
    ID3D11ShaderResourceView* s[3] = {};
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Buffer* cb = nullptr;
    auto tex = [&](UINT w, UINT h, DXGI_FORMAT f, const void* px, UINT pitch, UINT bind, ID3D11Texture2D** t) {
      D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
      const D3D11_SUBRESOURCE_DATA sd{px, pitch, 0};
      return SUCCEEDED(r.dev->CreateTexture2D(&d, &sd, t));
    };
    std::vector<uint8_t> out;
    D3D11_BUFFER_DESC bd{sizeof(k), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA ks{&k, 0, 0};
    const DXGI_FORMAT srgb = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    D3D11_SHADER_RESOURCE_VIEW_DESC ad{};
    ad.Format = srgb, ad.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    ad.Texture2DArray.MipLevels = ad.Texture2DArray.ArraySize = 1;
    if (tex(W, H, srgb, image.data(), W * 4, D3D11_BIND_SHADER_RESOURCE, &im) && tex(W, H, srgb, dst.data(), W * 4, D3D11_BIND_RENDER_TARGET, &tg) &&
        tex(a.W, a.H, DXGI_FORMAT_R32G32B32A32_FLOAT, a.E.data(), a.W * 16, D3D11_BIND_SHADER_RESOURCE, &e) &&
        tex(a.W, a.H, DXGI_FORMAT_R8_UINT, a.cls.data(), a.W, D3D11_BIND_SHADER_RESOURCE, &c) &&
        SUCCEEDED(r.dev->CreateShaderResourceView(im, &ad, &s[0])) && SUCCEEDED(r.dev->CreateShaderResourceView(e, nullptr, &s[1])) &&
        SUCCEEDED(r.dev->CreateShaderResourceView(c, nullptr, &s[2])) && SUCCEEDED(r.dev->CreateRenderTargetView(tg, nullptr, &rtv)) &&
        SUCCEEDED(r.dev->CreateBuffer(&bd, &ks, &cb))) {
      Bind(r, rtv, W, H);
      r.c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      r.c->IASetInputLayout(nullptr);
      r.c->VSSetShader(vs, nullptr, 0), r.c->PSSetShader(remove ? rem : add, nullptr, 0);
      r.c->PSSetShaderResources(0, 3, s), r.c->PSSetConstantBuffers(0, 1, &cb);
      r.c->RSSetState(r.rs);
      if (!remove) r.c->OMSetBlendState(plus, nullptr, ~0u);
      r.c->Draw(3, 0);
      if (!remove) {
        k.flags |= 8;
        r.c->UpdateSubresource(cb, 0, nullptr, &k, 0, 0);
        r.c->OMSetBlendState(minus, nullptr, ~0u);
        r.c->Draw(3, 0);
      }
      r.c->OMSetBlendState(nullptr, nullptr, ~0u);
      ID3D11ShaderResourceView* none[3] = {};
      r.c->PSSetShaderResources(0, 3, none);
      BindDefault(r);
      D3D11_TEXTURE2D_DESC d{W, H, 1, 1, srgb, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
      D3D11_MAPPED_SUBRESOURCE q{};
      if (SUCCEEDED(r.dev->CreateTexture2D(&d, nullptr, &st))) {
        r.c->CopyResource(st, tg);
        if (SUCCEEDED(r.c->Map(st, 0, D3D11_MAP_READ, 0, &q))) {
          out.resize(size_t(W) * H * 4);
          for (UINT y = 0; y < H; ++y) memcpy(&out[size_t(y) * W * 4], static_cast<uint8_t*>(q.pData) + y * q.RowPitch, W * 4);
          r.c->Unmap(st, 0);
        }
      }
    }
    for (auto*& x : s) Rel(x);
    Rel(im), Rel(tg), Rel(e), Rel(c), Rel(st), Rel(rtv), Rel(cb);
    return out;
  }
  std::vector<uint8_t> Generate(Rig& r, const csy::EmissionView& m, const Atl& a, const std::vector<uint8_t>& f, int v) {
    std::vector<uint8_t> clean = Run(r, m, a, f, f, v, true);
    return clean.empty() ? clean : Run(r, m, a, f, Moved(clean, v, kVisorMove), v, false);
  }
};

void VisorTest(Pipe& p, int64_t& dt) {
  namespace sy = cmask::sym;
  char what[700];
  OfxrHud ofxr;
  const bool own = ofxr.Load(p.r.dev);
  p.hudOn = p.mfdOn = false;  // (the HUD is world-fixed: this motion would move it wrongly)
  p.helmetOn = p.hasHelmet = true;
  p.lateHelmet = p.preDlss = p.lateScene = false;
  p.yaw = 0, g_helDx = 0;
  const int keepPeri = sy::g_capPeri, keepFocus = sy::g_capFocus;
  auto start = [&](bool helmetOnly, bool whole, int veil) {
    cmask::ConfigureSymbology(true, true, false, helmetOnly);
    sy::g_capPeri = 116, sy::g_capFocus = 160;  // (512 and 1024 of a view of 704 and 1340, at this rig's size)
    sy::g_helmetFlags = whole ? sy::kWhole : 0;
    p.veil = veil, p.sceneShift = 0, p.video = 0, p.veilPart = 1;
    sy::NoteMissionEvent();
    for (int f = 0; f < 40; ++f) Frame(p, dt++);
  };
  struct Shot {
    FrameOut f;
    SymRec s;
    int slot = -1;
    Atl a;
  };
  auto shoot = [&](Shot& o) {
    p.readback = true;
    const int64_t d = dt;
    o.f = Frame(p, dt++);
    p.readback = false;
    o.s = ReadSym(p);
    o.slot = o.s.ok ? csy::find_slot(o.s.h, d) : -1;
    if (o.slot >= 0 && !ReadAtlas(p, o.s.h, o.slot, o.a)) o.slot = -1;
  };
  // 1. The mechanism, and the fix, in every way the helmet's symbols are taken.
  struct Mode {
    const char* name;
    bool helmetOnly, whole;
  };
  const Mode modes[] = {{"0.7.8 / 0.8 Faster (cut window)", true, false}, {"0.8 Best (whole view)", true, true},
                        {"Sharp HUD on (cut window)", false, false}};
  for (const Mode& m : modes)
    for (int fixed = 0; fixed < 2; ++fixed) {
      sy::g_testNoVeil = !fixed;
      start(m.helmetOnly, m.whole, 1);
      Shot a, b;
      p.sceneShift = 20;
      shoot(a);
      p.sceneShift = 20 + kVisorMove;
      shoot(b);
      p.sceneShift = 0;
      if (a.slot < 0 || b.slot < 0) {
        Check(false, "#79: the symbology's frames read");
        continue;
      }
      double worstIn = 0, worstOut = 0, bestIn = 1e9, bestEdge = 1e9;
      std::string line;
      for (int v = 1; v < 4; v += 2) {  // the right eye: the overlay and the helmet's symbols
        const csy::EmissionView& ev = a.s.h.slot[a.slot].view[v];
        const VisorErr e = Measure(ev, Generate(ev, a.a, a.f.F[v], v), b.f.F[v], v);
        VisorErr g = e;
        if (own) {
          const std::vector<uint8_t> o = ofxr.Generate(p.r, ev, a.a, a.f.F[v], v);
          Check(!o.empty(), "#79: OFXR's shader ran");
          if (!o.empty()) g = Measure(ev, o, b.f.F[v], v);
        }
        char one[200];
        sprintf_s(one, "; %s: window %d x %d of %u x %u, error inside %.2f (OFXR's shader %.2f), outside %.2f, step at the edge %.2f",
                  v == 1 ? "periphery" : "focus", e.winW, e.winH, kOW[v], kOH[v], e.in, g.in, e.out, e.edge);
        line += one;
        worstIn = std::max({worstIn, e.in, g.in}), worstOut = std::max(worstOut, e.out), bestIn = std::min({bestIn, e.in, g.in});
        if (e.winW < int(kOW[v]) || e.winH < int(kOH[v])) bestEdge = std::min(bestEdge, e.edge);
      }
      sprintf_s(what, "#79 %s, %s, scene moved %d px%s", m.name, fixed ? "the overlay left in the image" : "as before (ghost)",
                kVisorMove, line.c_str());
      // (before, the untinted picture taken from the window's rim also moves out of it: a bright strip outside)
      Check(fixed ? worstIn < 0.35 && worstOut < 0.35 : bestIn > 2 && bestEdge > 1, what);
    }
  // 2. The overlay found, the symbols beside it kept exactly: over it and under it, tinted glass, a visor half way down.
  struct Case {
    const char* name;
    int veil;
    float col[4];
    double part;
  };
  const Case cases[] = {{"after the symbols", 1, {0, 0, 0, 160 / 255.0f}, 1},
                        {"before the symbols", 2, {0, 0, 0, 160 / 255.0f}, 1},
                        {"yellow glass (F-14)", 1, {0.9f, 0.73f, 0.27f, 8 / 255.0f}, 1},
                        {"gold glass (F-14)", 1, {0.31f, 0.22f, 0.08f, 20 / 255.0f}, 1},
                        {"half way down", 1, {0, 0, 0, 160 / 255.0f}, 0.5}};
  for (const Case& k : cases) {
    memcpy(p.veilCol, k.col, sizeof(p.veilCol));
    const uint64_t found0 = sy::g_veilFound.load();
    start(true, false, k.veil);
    p.veilPart = k.part;
    sy::NoteMissionEvent();
    for (int f = 0; f < 40; ++f) Frame(p, dt++);
    Shot a, b;
    shoot(a);
    p.helmetOn = false;
    shoot(b);
    p.helmetOn = true;
    int tex = 0, bad = 0, zero = 0, cls = 0, out = 0, present = 0, big = 0, left = 0;
    double worst = 0;
    for (int v = 0; v < 4 && a.slot >= 0; ++v) {
      const csy::EmissionView& ev = a.s.h.slot[a.slot].view[v];
      if (!(v & 1)) {
        left += !(ev.flags & csy::view_flags::present);
        continue;
      }
      present += (ev.flags & csy::view_flags::present) && Contains(ev, kHelmet[v]);
      big += int(ev.winW) > 90;
      const ViewCheck c = CheckView(ev, a.a, a.f, b.f, v);
      tex += c.symTex, bad += c.idBad, zero += c.zeroBad, cls += c.clsBad, out += c.outside, worst = std::max(worst, c.worst);
    }
    sprintf_s(what, "#79 a scene overlay %s: found (%llu), %d / 2 left-eye views without a window, %d / 2 right-eye views "
                    "with the helmet's symbols alone (%d too large); %d symbol texels, %d wrong (worst %.2e), %d / %d wrong "
                    "beside them, %d outside", k.name, sy::g_veilFound.load() - found0, left, present, big, tex, bad, worst, zero, cls, out);
    Check(sy::g_veilFound.load() > found0 && left == 2 && present == 2 && big == 0 && tex > 200 && bad == 0 && zero == 0 &&
              cls == 0 && out == 0, what);
  }
  const float black[4] = {0, 0, 0, 160 / 255.0f};
  memcpy(p.veilCol, black, sizeof(black));
  // 3. No overlay: the same bytes with the search and without it, no matter what the helmet display shows.
  for (int video = 0; video < 3; ++video) {
    Shot s[2];
    const uint64_t n0 = sy::g_veilSearches.load();
    for (int on = 0; on < 2; ++on) {
      sy::g_testNoVeil = !on;
      start(true, true, 0);
      p.video = video;
      for (int f = 0; f < 24; ++f) Frame(p, dt++);
      shoot(s[on]);
    }
    sy::g_testNoVeil = false;
    bool same = s[0].slot >= 0 && s[1].slot >= 0 && s[0].a.cls.size() == s[1].a.cls.size();
    int texels = 0;
    for (int v = 0; v < 4 && same; ++v) {
      const csy::EmissionView &x = s[0].s.h.slot[s[0].slot].view[v], &y = s[1].s.h.slot[s[1].slot].view[v];
      same = s[0].f.F[v] == s[1].f.F[v] && x.flags == y.flags && x.winX == y.winX && x.winY == y.winY && x.winW == y.winW && x.winH == y.winH;
      for (uint32_t j = 0; j < x.winH && same; ++j) {
        const size_t p0 = size_t(x.y + j) * s[0].a.W + x.x, p1 = size_t(y.y + j) * s[1].a.W + y.x;
        same = !memcmp(&s[0].a.E[p0 * 4], &s[1].a.E[p1 * 4], x.winW * 16) && !memcmp(&s[0].a.cls[p0], &s[1].a.cls[p1], x.winW);
        texels += int(x.winW);
      }
    }
    sprintf_s(what, "#79 no overlay, helmet display with %s: images, windows, E and classes byte-equal with and without the "
                    "search (%d texels), no search started (%llu)",
              video == 0 ? "symbols" : video == 1 ? "an opaque picture" : "a picture added to the scene", texels,
              sy::g_veilSearches.load() - n0);
    Check(same && texels > 1000 && sy::g_veilSearches.load() == n0, what);
  }
  // 4. The visor lowered in flight: no window with the overlay in it for longer than the probe and the search take; up again.
  {
    start(true, false, 0);
    p.veil = 1;
    int ghost = 0, last = -1;
    for (int f = 0; f < 40; ++f) {
      const int64_t d = dt;
      Frame(p, dt++);
      const SymRec s = ReadSym(p);
      const int sl = s.ok ? csy::find_slot(s.h, d) : -1;
      // (the left eye has no symbols: any window there holds the overlay)
      if (sl >= 0 && ((s.h.slot[sl].view[0].flags | s.h.slot[sl].view[2].flags) & csy::view_flags::present)) ++ghost, last = f;
    }
    const int known = sy::g_veil.n;
    sy::NoteMissionEvent();
    Frame(p, dt++);
    sprintf_s(what, "#79 the visor lowered in flight: %d frames with it in a window (the last %d after it came), %d element known; "
                    "a mission event forgets it (%d)", ghost, last, known, sy::g_veil.n);
    Check(ghost <= 14 && last < 24 && known == 1 && sy::g_veil.n == 0, what);
  }
  // ---- The review of 2eae4f0e: each fault planted again (g_testVeil) and seen, and gone without it. ----
  auto run = [&](int n) { for (int f = 0; f < n; ++f) Frame(p, dt++); };
  auto windows = [&](unsigned eye) {  // bit v: view v of that eye published with a window in the last frame
    const SymRec s = ReadSym(p);
    const int sl = s.ok ? csy::find_slot(s.h, dt - 1) : -1;
    unsigned o = 0;
    for (unsigned v = eye; v < 4 && sl >= 0; v += 2) o |= (s.h.slot[sl].view[v].flags & csy::view_flags::present) ? 1u << v : 0u;
    return o;
  };
  // 5. A mission with the visor moved up and down: Best's shared set is never made again; also without any symbols (F-4E).
  for (int old = 1; old >= 0; --old)
    for (int symbols = 1; symbols >= old; --symbols) {
      sy::g_testVeil = old ? 1 : 0;
      p.helmetOn = p.hasHelmet = symbols != 0;
      start(true, true, 0);
      sy::g_capFocus = 160;
      run(20);
      const uint32_t g0 = MaskGen(p);
      const auto b0 = cmask::g_buildN.load();
      int gens = 0, noHel = 0;
      uint32_t g = g0;
      for (int cycle = 0; cycle < 4; ++cycle)
        for (int down = 1; down >= 0; --down) {
          for (int f = 0; f < 30; ++f) {  // (moving over 10 frames)
            const double at = std::min(1.0, (f + 1) / 10.0);
            p.veilPart = down ? at : 1 - at;
            p.veil = p.veilPart > 0 ? 1 : 0;
            Frame(p, dt++);
            const uint32_t now = MaskGen(p);
            gens += now != g, g = now;
          }
          noHel += symbols && windows(1) != 0xa;
        }
      sprintf_s(what, "#79 visor down and up 4 times, Best, %s%s: %d new generations (%llu builds), helmet views 0x%x, %d ends of a "
                      "move without the symbols' windows", symbols ? "with symbols" : "no symbols", old ? ", the old fault" : "", gens,
                static_cast<unsigned long long>(cmask::g_buildN.load() - b0), sy::g_helmetViews.load(), noHel);
      Check(old ? gens > 0 : gens == 0 && noHel == 0 && (symbols != 0) == (sy::g_helmetViews.load() != 0), what);
    }
  sy::g_testVeil = 0;
  p.helmetOn = p.hasHelmet = true, p.veilPart = 1;
  // 6. The search among 200 helmet elements: the HUD published in every frame, no element asked twice, the overlay found
  //    wherever it is drawn, a later search shorter by what the first one learnt.
  p.hudOn = true;
  p.helElems = 200;
  for (int k = 0; k < 4; ++k) {
    const int where[] = {1, 1, 2, 3};
    sy::g_testVeil = k ? 0 : 2;
    start(false, false, 0);
    p.veil = where[k];
    int gaps = 0, frames = 0, asked = 0;
    const uint64_t f0 = sy::g_veilFound.load();
    for (int f = 0; f < 90; ++f) {
      Frame(p, dt++);
      gaps += windows(0) != 0x5 || windows(1) != 0xa;
      if (sy::g_veil.search) ++frames, asked = std::max(asked, sy::g_veil.asked);
    }
    sprintf_s(what, "#79 search among 201 elements, the overlay %s%s: %llu found, %d frames of search, %d elements asked, %d frames "
                    "without the HUD's windows", where[k] == 1 ? "last" : where[k] == 2 ? "first" : "in the middle",
              k ? "" : ", the old fault", static_cast<unsigned long long>(sy::g_veilFound.load() - f0), frames, asked, gaps);
    if (k == 3) {  // another overlay there: only what no search has asked yet comes first
      const uint64_t f1 = sy::g_veilFound.load();
      int again = 0;
      p.veilId = 0x7b00;
      for (int f = 0; f < 60; ++f) Frame(p, dt++), again += sy::g_veil.search;
      p.veilId = 0x7900;
      char more[120];
      sprintf_s(more, "; a second overlay there: %llu found, %d frames of search", static_cast<unsigned long long>(sy::g_veilFound.load() - f1), again);
      strcat_s(what, more);
      Check(sy::g_veilFound.load() == f1 + 1 && again < frames, "#79 a later search does not ask the first one's elements first");
      sy::g_veilFound = f0 + 1;
    }
    Check(sy::g_veilFound.load() == f0 + 1 && (k ? gaps == 0 && frames <= (where[k] == 3 ? 40 : 12) && asked <= 203 : gaps > 0), what);
  }
  p.helElems = 0;
  // 7. A symbol wrongly taken for an overlay comes back after three checks, a real overlay never does; meanwhile it stays out.
  sy::g_veilCheck = 12;
  for (int old = 1; old >= 0; --old) {
    sy::g_testVeil = old ? 4 : 0;
    start(true, false, 0);
    p.hudOn = false;
    run(60);
    ckipd::ocpu::g_symObj[0] = ckipd::ocpu::g_symObj[1] = 0;
    sy::g_veil.Add(sy::VeilKey(), sy::g_frameN);  // the helmet display's own element
    int back = -1, flick = 0;
    for (int f = 0; f < 120; ++f) {
      Frame(p, dt++);
      const bool in = !sy::g_veil.n;
      if (in && back < 0) back = f;
    }
    run(30);
    const unsigned now = windows(1);
    p.veil = 1;
    run(120);
    const int kept = sy::g_veil.n;
    flick = windows(0) != 0;
    sprintf_s(what, "#79 a wrong verdict%s: taken back after %d frames, the symbols' windows then 0x%x; the real overlay asked "
                    "ten times: %d known, left-eye windows %d", old ? ", the old fault" : "", back, now, kept, flick);
    Check(old ? back < 0 : back >= 24 && back < 60 && now == 0xa && kept == 1 && !flick, what);
  }
  sy::g_veilCheck = 300;
  // 8. The overlay's first frames do not switch the coverage alpha off for the generation.
  const int keepRun = sy::g_alphaOnRun;
  sy::g_alphaOnRun = 4;
  for (int old = 1; old >= 0; --old) {
    sy::g_testVeil = old ? 8 : 0;
    p.hudOn = true;
    start(false, false, 0);
    sy::g_capPeri = old ? 117 : 116;  // (another capacity: a new generation, its latch open)
    run(60);
    const bool before = sy::g_alphaHold.on;
    p.veil = 1;
    run(60);
    p.veil = 0;
    run(40);
    sprintf_s(what, "#79 coverage alpha%s: valid before the visor %d, latched off by it %d, valid after it %d", old ? ", the old fault" : "",
              before, sy::g_alphaHold.latched, sy::g_alphaHold.on);
    Check(before && (old ? sy::g_alphaHold.latched : !sy::g_alphaHold.latched && sy::g_alphaHold.on), what);
  }
  sy::g_alphaOnRun = keepRun;
  sy::g_capPeri = 116;
  p.hudOn = false;
  // 9. A visor resting barely lowered (the F-4E has an axis for it), and one drawn as two halves (F-15E, M-2000C).
  for (int k = 0; k < 4; ++k) {
    sy::g_testVeil = k ? 0 : 16;
    start(true, false, 0);
    p.veilPart = k == 3 ? 1 : k == 2 ? 0.5 : 0.12;
    p.veil = k >= 2 ? 4 : 1;
    run(60);
    const int known = sy::g_veil.n;
    sprintf_s(what, "#79 visor %.0f %% down%s%s: %d element(s) left in the image, left-eye windows 0x%x", p.veilPart * 100,
              p.veil == 4 ? " in two halves" : "", k ? "" : ", the old start", known, windows(0));
    Check(k ? known == (p.veil == 4 ? 2 : 1) && !windows(0) : known == 0, what);
  }
  p.veil = 0, p.veilPart = 1;
  // 9b. Helmet symbols that stand still on the aircraft (helmet_fixed.h) go out as class 1, the others as 2, the light the same.
  sy::g_testVeil = 0;
  p.helElems = 60;
  std::vector<float> light[3];
  for (int k = 0; k < 3; ++k) {  // the first only settles the windows after the case before
    const int on = k == 2;
    start(false, false, 0);
    cmask::g_symHelmetFixed = on != 0;
    double turn = 0;
    p.place = [&](uint64_t id) {
      const auto axes = helfixtest::Look(turn, 0);
      const auto nose = helfixtest::Seen(axes, {1, 0, 0});
      return id >= 20 && id < 40 ? helfixtest::At(axes, nose[0], nose[1]) : helfixtest::At(axes, 0.01 * int(id % 9), 0.01 * int(id % 7));
    };
    const uint64_t runs = sy::g_fixedRuns.load();
    for (int f = 0; f < 40; ++f) turn = 0.3 * std::sin(f * 0.15), Frame(p, dt++);
    const SymRec s = ReadSym(p);
    const int sl = s.ok ? csy::find_slot(s.h, dt - 1) : -1;
    Atl a;
    int as[3] = {}, elsewhere = 0;
    if (sl >= 0 && ReadAtlas(p, s.h, sl, a))
      for (int v = 1; v < 4; v += 2) {
        const csy::EmissionView& m = s.h.slot[sl].view[v];
        const cmask::sym::Box hb = HelBox(v);
        for (uint32_t j = 0; j < m.winH; ++j)
          for (uint32_t i = 0; i < m.winW; ++i) {
            const size_t t = size_t(m.y + j) * a.W + m.x + i;
            for (int c = 0; c < 3; ++c) light[k].push_back(a.E[t * 4 + c]);
            const int c = a.cls[t], w = std::max(1, hb.x1 - hb.x0 - 1);
            if (!c) continue;
            const int n = (int(m.winY + j) - hb.y0) * w + int(m.winX + i) - hb.x0;
            if (n < 0 || n >= 60 || c > 2) elsewhere++;
            else as[(n >= 20 && n < 40) != (c == 1) ? 0 : c]++;
          }
      }
    sprintf_s(what, "helmet symbols that stand still, the key %d: %d texels as class 1, %d as class 2, %d as the wrong one, %d elsewhere; %llu runs",
              on, as[1], as[2], as[0], elsewhere, static_cast<unsigned long long>(sy::g_fixedRuns.load() - runs));
    Check(!elsewhere && (on ? as[1] > 0 && as[2] > 0 && !as[0] && sy::g_fixedRuns.load() > runs : !as[1] && sy::g_fixedRuns.load() == runs), what);
  }
  double most = light[1].size() == light[2].size() && !light[1].empty() ? 0 : 1e9;
  for (size_t i = 0; i < light[1].size() && most < 1e9; ++i) most = std::max(most, std::fabs(double(light[1][i]) - light[2][i]));
  sprintf_s(what, "helmet symbols that stand still: the light with the key %.6f apart from without, of %zu values", most, light[1].size());
  Check(most <= 1.0 / 1024, what);
  cmask::g_symHelmetFixed = true;
  p.place = nullptr;
  p.helElems = 0;
  // 10. After the tone map (OverlayLDRPass): the overlay left in the image, the late helmet's symbols still taken.
  p.lateHelmet = p.lateScene = true;
  start(true, false, 0);
  run(30);
  const unsigned lateBefore = windows(1);
  p.lateVeil = true;
  run(80);
  sprintf_s(what, "#79 after the tone map: right-eye windows 0x%x before the overlay, 0x%x with it; %d element known, left-eye windows 0x%x",
            lateBefore, windows(1), sy::g_veil.n, windows(0));
  Check(lateBefore == 0xa && windows(1) == 0xa && sy::g_veil.n == 1 && !windows(0), what);
  p.lateHelmet = p.lateScene = p.lateVeil = false;
  p.veil = 0;
  p.hudOn = p.mfdOn = true;
  sy::g_helmetFlags = 0;
  sy::g_capPeri = keepPeri, sy::g_capFocus = keepFocus;
  cmask::ConfigureSymbology(true, true, false, false);
  sy::NoteMissionEvent();
  for (int f = 0; f < 12; ++f) Frame(p, dt++);
}
