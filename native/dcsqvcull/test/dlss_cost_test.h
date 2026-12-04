// The DLSS repair's cost (src\dlss_repair.h, dlss_masks.h): the pure parts (tiles, the in-place
// decision, the VRAM estimate, the replay pass index), the depth copies' R16F precision for the ratio test (log2 of
// reversed Z), and on WARP: the shaders compile, the blend in place equals the blend over the copy, and the age pass
// marks exactly the tiles whose ages the blend can still act on.
#pragma once

namespace dlsscosttest {

namespace drep = dlssv::life::drep;
using dlssrig::HalfRound;
using dlssrig::ToHalf;
// The repair's shipped tunings (dlss_keys.h defaults): frames, depth ratio. Flat frames: the WARP round sets the long
// flat-background window explicitly (EdgeRepairFlatFrames=24, the default until 2026-12-02, now 0), so the tile rule
// max(frames, flat frames) keeps a case where the flat window is the larger one.
constexpr int kFrames = ::dkeys::Def(::dkeys::kEdgeRepairFrames), kLongFlatFrames = 24;
constexpr float kZRatio = ::dkeys::Def(::dkeys::kEdgeRepairDepthRatio) / 100.f;

void Pure() {
  Check(drep::TileCount(1) == 1 && drep::TileCount(8) == 1 && drep::TileCount(9) == 2 && drep::TileCount(2028) == 254,
        "DLSS cost: 8x8 tiles of a render size (rounded up)");
  const UINT load = D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD;
  Check(drep::InPlaceBlendOk(DXGI_FORMAT_R16G16B16A16_FLOAT, true, load, true) &&
            !drep::InPlaceBlendOk(DXGI_FORMAT_R16G16B16A16_FLOAT, false, load, true) &&
            !drep::InPlaceBlendOk(DXGI_FORMAT_R16G16B16A16_FLOAT, true, 0, true) &&
            !drep::InPlaceBlendOk(DXGI_FORMAT_R16G16B16A16_FLOAT, true, load, false),
        "DLSS cost: RGBA16F in place only with TypedUAVLoadAdditionalFormats, the format's typed load and the shader");
  Check(drep::InPlaceBlendOk(DXGI_FORMAT_R32_FLOAT, false, 0, true) && !drep::InPlaceBlendOk(DXGI_FORMAT_R32_FLOAT, true, load, false) &&
            !drep::InPlaceBlendOk(DXGI_FORMAT_R11G11B10_FLOAT, true, 0, true) &&
            drep::InPlaceBlendOk(DXGI_FORMAT_R11G11B10_FLOAT, true, load, true),
        "DLSS cost: R32 formats load on every device; R11G11B10 only where the device says so");
  // VRAM: a periphery feature at 1920x1920 render, 2880x2880 output (RGBA16F, 8 bytes).
  const uint64_t inPlace = drep::RepairBytes(1920, 1920, 2880, 2880, 8, true), copy = drep::RepairBytes(1920, 1920, 2880, 2880, 8, false);
  const uint64_t r32Depth = 2ull * 1920 * 1920 * 4, r16Depth = 2ull * 1920 * 1920 * 2;
  printf("  DLSS cost: per feature 1920x1920 -> 2880x2880: %.1f MB in place, %.1f MB with the copy (depth copies %.1f MB; %.1f MB as R32)\n",
         inPlace / 1048576.0, copy / 1048576.0, r16Depth / 1048576.0, r32Depth / 1048576.0);
  Check(copy - inPlace == 2880ull * 2880 * 8 && inPlace == 4ull * 1920 * 1920 + r16Depth + 240ull * 240 + 8,
        "DLSS cost: the VRAM estimate (ages R16 x2, depth R16F x2, tiles, cut counters; the output copy only without the in-place read)");
  Check(::dmask::ReplayPassIndex(true, false) == ::dmask::kRpDecal && ::dmask::ReplayPassIndex(false, false) == ::dmask::kRpTransparent &&
            ::dmask::ReplayPassIndex(false, true) == ::dmask::kRpCockpit && ::dmask::ReplayPassIndex(true, true) == ::dmask::kRpCockpit,
        "DLSS cost: the replay timers' pass kinds (decal, transparent, cockpit)");
}

// The shaders' test (DREP_DEPTH_FRONT) on R32 reversed Z, and on the stored copies (times 2^15, rounded to half).
bool FrontR32(float z, float zr, float r) { return drep::FrontRaw(z, zr, r); }
float Stored(float z) { return HalfRound(z * ::dmask::kDepthScale); }
bool FrontStored(float zs, float zrs, float r) { return drep::FrontScaled(zs, zrs, r); }

// The ratio test on the stored depths against the R32 one: a different answer only where z lies within 0.15 % of the
// threshold zref * ratio + 1e-7. Plain R16F reversed Z (unscaled) fails it: far terrain sits in the half's denormals.
void DepthPrecision() {
  uint32_t seed = 7;
  auto rnd = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / 16777216.f;
  };
  const float ratios[] = {1.05f, 1.2f, 1.5f, 2.f, 4.f, 10.f};
  int flips = 0, bad = 0, plainBad = 0, n = 0;
  double worst = 0.0;
  for (float r : ratios)
    for (int i = 0; i < 200000; ++i) {
      // z and zref log-uniform over 1e-9 .. 1, half the pairs placed close to the threshold
      const float zr = std::pow(10.f, -9.f * rnd());
      const float z = (i & 1) ? (zr * r + 1e-7f) * std::exp2(0.02f * (rnd() - 0.5f)) : std::pow(10.f, -9.f * rnd());
      if (z > 1.f) continue;  // reversed Z is at most 1 (2^15 keeps it below the half's 65504)
      ++n;
      const bool ref = FrontR32(z, zr, r);
      const double off = std::fabs(static_cast<double>(z) / (static_cast<double>(zr) * r + 1e-7) - 1.0);
      if (FrontStored(Stored(z), Stored(zr), r) != ref) {
        ++flips;
        worst = std::max(worst, off);
        if (off > 0.0015) ++bad;
      }
      if (FrontR32(HalfRound(z), HalfRound(zr), r) != ref && off > 0.0015) ++plainBad;
    }
  printf("  DLSS cost: depth R16F x 2^15: %d of %d ratio tests differ from R32, all within %.3f %% of the threshold; "
         "plain R16F: %d far off\n",
         flips, n, worst * 100.0, plainBad);
  Check(bad == 0, "DLSS cost: depth copies in R16F (x 2^15): the ratio test differs from R32 only within 0.15 % of its threshold");
  Check(plainBad > 0, "DLSS cost: plain R16F reversed Z would not do (far depths in its denormals)");
  Check(Stored(1.f) < 65504.f && Stored(1e-7f) >= 6.1035e-5f, "DLSS cost: x 2^15 keeps 1e-7 .. 1 in the half's normal range");
  // The sky (0) against the sky and against an object: as R32.
  Check(!FrontStored(Stored(0.f), Stored(0.f), 1.5f) && FrontStored(Stored(1e-6f), Stored(0.f), 1.5f) &&
            !FrontStored(Stored(0.f), Stored(1e-4f), 1.5f) && !FrontStored(Stored(5e-8f), Stored(0.f), 1.5f),
        "DLSS cost: the stored depth keeps the 1e-7 term (sky vs sky no, object vs sky yes, below 1e-7 no)");
}

// WARP: the shaders, the in-place blend against the copy, the tiles. A texture with its views, from the shared rig.
struct WTex {
  ID3D11Texture2D* t = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  UINT w = 0, h = 0;
  void Free() { drep::Rel(uav), drep::Rel(srv), drep::Rel(t); }
};
bool MakeTex(UINT w, UINT h, DXGI_FORMAT f, const void* init, UINT pitch, bool uav, WTex& r) {
  ID3D11Device* dev = dlssrig::g_rig.dev;
  r.w = w, r.h = h;
  r.t = dlssrig::MakeTex(f, static_cast<int>(w), static_cast<int>(h), D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0u), init, pitch);
  return r.t && SUCCEEDED(dev->CreateShaderResourceView(r.t, nullptr, &r.srv)) &&
         (!uav || SUCCEEDED(dev->CreateUnorderedAccessView(r.t, nullptr, &r.uav)));
}
std::vector<uint8_t> ReadBytes(const WTex& x, int bpp) { return dlssrig::ReadTex<uint8_t>(x.t, static_cast<int>(x.w), static_cast<int>(x.h), bpp); }
void Warp() {
  if (!drep::Compile()) {
    Check(false, "DLSS cost: the repair shaders compile (d3dcompiler_47)");
    printf("  %s\n", drep::g_why);
    return;
  }
  Check(!drep::g_ageBlob.empty() && !drep::g_blendBlob.empty() && !drep::g_injBlob.empty() && !drep::g_blendInBlob.empty(),
        "DLSS cost: the age, blend, in-place blend and injection shaders compile (cs_5_0)");
  if (!dlssrig::OpenWarp()) {
    QvSkip("DLSS cost: no WARP device (the in-place and tile checks)\n");
    return;
  }
  ID3D11Device* dev = dlssrig::g_rig.dev;
  ID3D11DeviceContext* c = dlssrig::g_rig.c;
  ID3D11ComputeShader *age = nullptr, *blend = nullptr, *blendIn = nullptr;
  const bool made = SUCCEEDED(dev->CreateComputeShader(drep::g_ageBlob.data(), drep::g_ageBlob.size(), nullptr, &age)) &&
                    SUCCEEDED(dev->CreateComputeShader(drep::g_blendBlob.data(), drep::g_blendBlob.size(), nullptr, &blend));
  dev->CreateComputeShader(drep::g_blendInBlob.data(), drep::g_blendInBlob.size(), nullptr, &blendIn);
  // The blend runs over its tile list (drep::BuildTileLists, an indirect dispatch), as DispatchAfter runs it.
  ID3D11ComputeShader* listCs = nullptr;
  dev->CreateComputeShader(drep::g_listBlob.data(), drep::g_listBlob.size(), nullptr, &listCs);
  drep::ViewState lv;
  const bool listOk = listCs && drep::EnsureList(dev, lv, 150, 113);
  Check(listOk, "DLSS cost: WARP creates the tile list shader and its buffers");
  drep::TileDispatch td{};
  D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2{};
  dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2));
  D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs{DXGI_FORMAT_R16G16B16A16_FLOAT, 0};
  dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs, sizeof(fs));
  const bool inOk = drep::InPlaceBlendOk(DXGI_FORMAT_R16G16B16A16_FLOAT, o2.TypedUAVLoadAdditionalFormats != 0, fs.OutFormatSupport2, blendIn != nullptr);
  Check(made, "DLSS cost: WARP creates the age and blend shaders");
  if (!inOk) QvSkip("DLSS cost: WARP does not load RGBA16F from a UAV (the in-place blend not compared)\n");
  ID3D11Buffer* cb = nullptr;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = sizeof(drep::Params), bd.Usage = D3D11_USAGE_DYNAMIC, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  dev->CreateBuffer(&bd, nullptr, &cb);
  // A view: 100x75 render (not a multiple of 8), 150x113 output at 8,4 in a larger texture, subrect bases elsewhere; a
  // strut moving 3 px a frame against a slowly moving world, random colour with a few bright texels.
  const UINT w = 100, h = 75, outW = 150, outH = 113, CW = w + 12, CH = h + 10, OW = outW + 16, OH = outH + 8;
  const int bx = 6, by = 3, mx = 2, my = 5, dx = 4, dy = 1, ox = 8, oy = 4;
  WTex dz[2], ages[2], tiles, copy, light;
  ID3D11Buffer* cutB[2] = {};
  ID3D11ShaderResourceView* cutS[2] = {};
  ID3D11UnorderedAccessView* cutU[2] = {};
  bool ok = made && cb && listOk;
  for (int k = 0; k < 2 && ok; ++k)
    ok = MakeTex(w, h, DXGI_FORMAT_R16_FLOAT, nullptr, 0, true, dz[k]) && MakeTex(w, h, DXGI_FORMAT_R16_UINT, nullptr, 0, true, ages[k]);
  for (int k = 0; k < 2 && ok; ++k) {
    D3D11_BUFFER_DESC b4{};
    b4.ByteWidth = 4, b4.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    D3D11_SHADER_RESOURCE_VIEW_DESC bs{};
    bs.Format = DXGI_FORMAT_R32_UINT, bs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, bs.Buffer.NumElements = 1;
    D3D11_UNORDERED_ACCESS_VIEW_DESC bu{};
    bu.Format = DXGI_FORMAT_R32_UINT, bu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, bu.Buffer.NumElements = 1;
    ok = SUCCEEDED(dev->CreateBuffer(&b4, nullptr, &cutB[k])) && SUCCEEDED(dev->CreateShaderResourceView(cutB[k], &bs, &cutS[k])) &&
         SUCCEEDED(dev->CreateUnorderedAccessView(cutB[k], &bu, &cutU[k]));
  }
  ok = ok && MakeTex(drep::TileCount(w), drep::TileCount(h), DXGI_FORMAT_R8_UINT, nullptr, 0, true, tiles) &&
       MakeTex(outW, outH, DXGI_FORMAT_R16G16B16A16_FLOAT, nullptr, 0, false, copy);
  {  // an emitter mask (flag 32 on some frames): a few lit texels at the colour's origin
    std::vector<uint8_t> lm((w + 12) * (h + 10), 0);
    for (size_t i = 0; i < lm.size(); i += 97) lm[i] = 255;
    ok = ok && MakeTex(w + 12, h + 10, DXGI_FORMAT_R8_UNORM, lm.data(), w + 12, false, light);
  }
  uint32_t seed = 99;
  auto rnd = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / 16777216.f;
  };
  int cur = 0, blendDiff = 0, tileErr = 0, tilesOn = 0, tilesAll = 0, changedPx = 0, emitterTiles = 0;
  auto run = [&](ID3D11ComputeShader* cs, std::initializer_list<ID3D11ShaderResourceView*> s,
                 std::initializer_list<ID3D11UnorderedAccessView*> u, UINT gx, UINT gy) {
    std::vector<ID3D11ShaderResourceView*> sv(s);
    std::vector<ID3D11UnorderedAccessView*> uv(u);
    c->CSSetShader(cs, nullptr, 0);
    c->CSSetConstantBuffers(0, 1, &cb);
    c->CSSetShaderResources(0, static_cast<UINT>(sv.size()), sv.data());
    c->CSSetUnorderedAccessViews(0, static_cast<UINT>(uv.size()), uv.data(), nullptr);
    if (gx) {
      c->Dispatch(gx, gy, 1);
    } else {  // the blend: over its tile list (u1, its count t8), built from the tiles just before
      ID3D11UnorderedAccessView* l = td.blendList;
      c->CSSetUnorderedAccessViews(1, 1, &l, nullptr);
      c->CSSetShaderResources(8, 1, &td.counts);
      c->DispatchIndirect(td.args, 0);
    }
    ID3D11ShaderResourceView* ns[9] = {};
    ID3D11UnorderedAccessView* nu[4] = {};
    c->CSSetShaderResources(0, 9, ns);
    c->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
  };
  for (int frame = 0; frame < 6 && ok; ++frame) {
    std::vector<float> depth(CW * CH);
    std::vector<uint32_t> mv(CW * CH);
    std::vector<uint16_t> color(CW * CH * 4), out(OW * OH * 4);
    const int strut = 30 + 3 * frame;
    for (UINT y = 0; y < CH; ++y)
      for (UINT x = 0; x < CW; ++x) {
        const bool s = static_cast<int>(x) - dx >= strut && static_cast<int>(x) - dx < strut + 9 && static_cast<int>(y) - dy > 10;
        depth[y * CW + x] = s ? 0.05f : (rnd() < 0.03f ? 0.f : std::exp2(-6.f - 8.f * rnd()));
        const bool sm = static_cast<int>(x) - mx >= strut && static_cast<int>(x) - mx < strut + 9;
        mv[y * CW + x] = ToHalf(sm ? -3.f : -0.4f + 0.2f * rnd()) | (static_cast<uint32_t>(ToHalf(sm ? 0.f : 0.1f * rnd())) << 16);
      }
    for (auto& v : color) v = ToHalf(rnd() < 0.01f ? 40.f * rnd() : rnd());
    for (auto& v : out) v = ToHalf(rnd() < 0.01f ? 50.f * rnd() : rnd());
    WTex tD, tMv, tC, outA, outB;
    ok = MakeTex(CW, CH, DXGI_FORMAT_R32_FLOAT, depth.data(), CW * 4, false, tD) &&
         MakeTex(CW, CH, DXGI_FORMAT_R16G16_FLOAT, mv.data(), CW * 4, false, tMv) &&
         MakeTex(CW, CH, DXGI_FORMAT_R16G16B16A16_FLOAT, color.data(), CW * 8, false, tC) &&
         MakeTex(OW, OH, DXGI_FORMAT_R16G16B16A16_FLOAT, out.data(), OW * 8, true, outA) &&
         MakeTex(OW, OH, DXGI_FORMAT_R16G16B16A16_FLOAT, out.data(), OW * 8, true, outB);
    if (!ok) break;
    const int nx = cur ^ 1, pv = cur;
    drep::Params prm{};
    prm.size[0] = w, prm.size[1] = h, prm.mvBase[0] = mx, prm.mvBase[1] = my, prm.mvScale[0] = 1.f, prm.mvScale[1] = 1.f;
    const bool lit = frame >= 3;  // the emitter mask (flag::kEmitterAges: the emitter ages, the gated light clamp)
    prm.flags = drep::AfterFlags(frame >= 2, 1, lit, lit, false);
    prm.frames = kFrames, prm.flatFrames = kLongFlatFrames;
    prm.ratio[0] = static_cast<float>(w) / outW, prm.ratio[1] = static_cast<float>(h) / outH;
    prm.jitter[0] = 0.31f - 0.07f * frame, prm.jitter[1] = -0.23f + 0.05f * frame;
    prm.colorBase[0] = bx, prm.colorBase[1] = by, prm.outBase[0] = ox, prm.outBase[1] = oy;
    prm.outSize[0] = outW, prm.outSize[1] = outH, prm.strength = 1.f, prm.depthBase[0] = dx, prm.depthBase[1] = dy;
    prm.zRatio = kZRatio, prm.lightRatio = (frame & 1) ? 0.f : 2.f;  // the light clamp on and off
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, &prm, sizeof(prm)), c->Unmap(cb, 0);
    const UINT zero[4] = {};
    c->ClearUnorderedAccessViewUint(cutU[nx], zero);
    run(age, {tD.srv, dz[pv].srv, ages[pv].srv, tMv.srv, lit ? light.srv : nullptr, cutS[pv], tC.srv}, {ages[nx].uav, cutU[nx], dz[nx].uav, tiles.uav},
        drep::TileCount(w), drep::TileCount(h));
    if (frame > 0) {  // (the first frame only seeds the depth, as After without history)
      const D3D11_BOX box = {static_cast<UINT>(ox), static_cast<UINT>(oy), 0, ox + outW, oy + outH, 1};
      c->CopySubresourceRegion(copy.t, 0, 0, 0, 0, outA.t, 0, &box);
      c->CSSetConstantBuffers(0, 1, &cb);
      td = drep::BuildTileLists(c, lv, listCs, nullptr, tiles.srv, outW, outH, drep::EveryTile(prm));  // (frames 0-2: the clamp ungated)
      run(blend, {copy.srv, tC.srv, ages[nx].srv, dz[nx].srv, lit ? light.srv : nullptr, cutS[nx], tiles.srv}, {outA.uav}, 0, 0);
      if (inOk)
        run(blendIn, {nullptr, tC.srv, ages[nx].srv, dz[nx].srv, lit ? light.srv : nullptr, cutS[nx], tiles.srv}, {outB.uav}, 0, 0);
      const auto a = ReadBytes(outA, 8), b = ReadBytes(outB, 8);
      for (size_t i = 0; i + 8 <= a.size() && i + 8 <= b.size(); i += 8) {
        if (inOk) blendDiff += memcmp(&a[i], &b[i], 8) != 0;
        changedPx += memcmp(&a[i], &out[i / 2], 8) != 0;
      }
      const auto ag8 = ReadBytes(ages[nx], 2), ti = ReadBytes(tiles, 1);
      dlssgold::AddV("cost.warp", a), dlssgold::AddV("cost.warp", b), dlssgold::AddV("cost.warp", ag8), dlssgold::AddV("cost.warp", ti);
      std::vector<uint16_t> ag(ag8.size() / 2);
      if (!ag8.empty()) memcpy(ag.data(), ag8.data(), ag8.size());
      for (UINT ty = 0; ty < drep::TileCount(h); ++ty)
        for (UINT tx = 0; tx < drep::TileCount(w); ++tx) {
          bool anyAge = false, anyEm = false;
          for (UINT y = ty * 8; y < std::min(h, ty * 8 + 8); ++y)
            for (UINT x = tx * 8; x < std::min(w, tx * 8 + 8); ++x)
              anyAge = anyAge || (ag[y * w + x] & 255u) < static_cast<uint32_t>(std::max(kFrames, kLongFlatFrames)), anyEm = anyEm || (ag[y * w + x] >> 8) < drep::kEmitterWindow;
          const uint8_t bits = ti[ty * drep::TileCount(w) + tx];
          tileErr += anyAge != ((bits & drep::kTileAge) != 0) || anyEm != ((bits & drep::kTileEmitter) != 0);
          tilesOn += (bits & drep::kTileAge) != 0, emitterTiles += (bits & drep::kTileEmitter) != 0, ++tilesAll;
        }
    }
    tD.Free(), tMv.Free(), tC.Free(), outA.Free(), outB.Free();
    cur = nx;
  }
  dlssgold::Print("cost.");
  printf("  DLSS cost: WARP: %d tiles of %d marked for the repair, %d for the light clamp, %d output pixels changed, in-place vs copy %d differ\n",
         tilesOn, tilesAll, emitterTiles, changedPx, blendDiff);
  Check(ok, "DLSS cost: WARP textures made");
  Check(ok && tileErr == 0 && tilesAll > 0 && tilesOn > 0 && tilesOn < tilesAll,
        "DLSS cost: the age pass marks exactly the tiles with an age below max(frames, flat frames) / an emitter age below 32");
  Check(ok && emitterTiles > 0 && emitterTiles < tilesAll, "DLSS cost: the emitter tiles mark some of the view (flag 32 frames)");
  Check(ok && changedPx > 0, "DLSS cost: the blend acts (the moving strut uncovers world)");
  if (inOk) Check(ok && blendDiff == 0, "DLSS cost: the blend in place (typed UAV load) gives the same output as over the copy");
  for (auto& t : dz) t.Free();
  for (auto& t : ages) t.Free();
  tiles.Free(), copy.Free(), light.Free();
  for (int k = 0; k < 2; ++k) drep::Rel(cutU[k]), drep::Rel(cutS[k]), drep::Rel(cutB[k]);
  drep::Rel(cb), drep::Rel(age), drep::Rel(blend), drep::Rel(blendIn), drep::Rel(listCs);
  drep::FreeList(lv);
  dlssrig::CloseWarp();
}

void Run() {
  printf("-- DLSS cost round: tiles, in-place read, depth precision, shaders on WARP --\n");
  Pure();
  DepthPrecision();
  Warp();
}

}  // namespace dlsscosttest
