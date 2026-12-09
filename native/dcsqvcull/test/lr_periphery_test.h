// [Views] LrPeriphery (dev, research build): step 0 of the left+right periphery one-pass lever, the CEILING. On a fake
// CollectionInfo array (two periphery views 64 mm apart with DCS's mirrored frusta, two focus views, and three more
// collections of the right periphery: world, cockpit shading model 4, cockpit tag 600):
//   - mode 1 culls the right periphery's world collections to its outer strip and keeps the cockpit's volume;
//   - mode 2 culls the cockpit collections too; the left periphery and the focus views are never touched;
//   - the strip keeps the outer side (away from the left eye) and drops the inner side;
//   - tviews::Tick engages with the key alone (no hotkey, no Quad Views request), follows 1 <-> 2 live, disengages on 0
//     and with the kill switch, and [Views] ThreeViews alone still needs the layer's request.
#pragma once

namespace lrptest {

void Run() {
  printf("-- [Views] LrPeriphery: the left+right periphery one-pass ceiling (strip culling, live key) --\n");
  const Vec3 eye{1000.0, 50.0, -2000.0}, fwd{0, 0, 1}, up{0, 1, 0};
  const Vec3 right{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};  // MakeFrustum's
  const Vec3 eyeR = eye + right * 0.064;
  alignas(64) static uint8_t vols[4][0x700];
  MakeFrustum(vols[0], eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);   // left periphery (outer side = -right)
  MakeFrustum(vols[1], eyeR, fwd, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);  // right periphery, mirrored
  MakeFrustum(vols[2], eye, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  MakeFrustum(vols[3], eyeR, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  // The right periphery's pyramid (+0x1b0): what edterrainGraphics41 rebuilds the terrain parse's planes from.
  {
    uint8_t* v = vols[1];
    v[0x1b0] = 1;
    const double ap[3] = {eyeR.x, eyeR.y, eyeR.z};
    memcpy(v + 0x1b8, ap, sizeof(ap));
    const double nf[2] = {0.05, 20000.0};
    memcpy(v + 0x1e8, nf, sizeof(nf));
    const uint32_t n = 4;
    memcpy(v + 0x1f8, &n, 4);
    const double xy[4][2] = {{-1.0, -1.1}, {1.2, -1.1}, {1.2, 1.0}, {-1.0, 1.0}};
    for (int k = 0; k < 4; ++k) {
      const Vec3 c = eyeR + (fwd + right * xy[k][0] + up * xy[k][1]) * 100.0;
      const double d[3] = {c.x, c.y, c.z};
      memcpy(v + 0x200 + k * 0x18, d, sizeof(d));
    }
  }
  static uint8_t infos[7 * kCollectionInfoStride];
  auto fill = [&]() {
    memset(infos, 0, sizeof(infos));
    for (int i = 0; i < 4; ++i) *reinterpret_cast<uint8_t**>(infos + i * kCollectionInfoStride + kCiClipVolume) = vols[i];
    const uint16_t sm[3] = {8, 4, 9};
    for (int i = 0; i < 3; ++i) {
      uint8_t* ci = infos + (4 + i) * kCollectionInfoStride;
      *reinterpret_cast<uint16_t*>(ci + kCiShadingModel) = sm[i];
      *reinterpret_cast<uint8_t**>(ci + kCiClipVolume) = vols[1];
    }
    *reinterpret_cast<uint32_t*>(infos + 6 * kCollectionInfoStride + kCiViewportTag) = 600;
  };
  auto vol = [&](int i) { return *reinterpret_cast<uint8_t**>(infos + i * kCollectionInfoStride + kCiClipVolume); };
  const double ndc0 = tvc::g_stripNdc.load();
  tvc::g_stripNdc = 0.55;
  for (int mode = 1; mode <= 2; ++mode) {
    fill();
    std::vector<ViewInfo> views;
    const int pairs = Classify(7, infos, views);
    tvc::g_lrp = mode;
    const uint64_t kept0 = tvc::g_ckKept.load(), culled0 = tvc::g_ckCulled.load();
    Patch patches[16];
    int n = 0;
    const int rightN = TvPatch(7, infos, patches, 16, &n, views);
    uint8_t* strip = vol(1);
    const bool others = vol(0) == vols[0] && vol(2) == vols[2] && vol(3) == vols[3];
    const bool world = rightN == 1 && strip != vols[1] && vol(4) == strip;
    const bool cockpit = mode == 1 ? (vol(5) == vols[1] && vol(6) == vols[1] && tvc::g_ckKept.load() - kept0 == 2 &&
                                      tvc::g_ckCulled.load() == culled0 && n == 2)
                                   : (vol(5) == strip && vol(6) == strip && tvc::g_ckCulled.load() - culled0 == 2 &&
                                      tvc::g_ckKept.load() == kept0 && n == 4);
    // The strip: a point near the right periphery's outer edge stays, the centre and the inner side go.
    const bool outer = InsideBlock(strip, eyeR + (fwd + right * 1.1) * 50.0, 0.0);
    const bool centre = InsideBlock(strip, eyeR + fwd * 50.0, 0.0);
    const bool inner = InsideBlock(strip, eyeR + (fwd + right * -0.9) * 50.0, 0.0);
    char what[200];
    snprintf(what, sizeof(what),
             "lr periphery: mode %d culls the right periphery's world to its outer strip, %s; the left periphery and the "
             "focus views untouched", mode, mode == 1 ? "the cockpit keeps DCS's volume" : "the cockpit too");
    Check(pairs == 2 && others && world && cockpit && outer && !centre && !inner, what);
    if (!(pairs == 2 && others && world && cockpit && outer && !centre && !inner))
      printf("     pairs %d right %d n %d others %d world %d cockpit %d outer %d centre %d inner %d\n", pairs, rightN, n,
             others, world, cockpit, outer, centre, inner);
    for (int i = n - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
  }
  tvc::g_stripNdc = ndc0;
  tvc::g_lrp = 0;

  // The worker's decision.
  tvc::g_engaged = false;
  tvc::g_layerMask = 0;
  StartReportCapture();
  tviews::Tick(false, 0.55, 0, 0, false, true, false, 2);
  const bool on2 = tvc::g_engaged.load() && tvc::g_lrp.load() == 2 && tvc::g_cfgOn.load() && tvc::g_onPass.load() != nullptr;
  tviews::Tick(false, 0.55, 0, 0, false, true, false, 1);
  const bool on1 = tvc::g_engaged.load() && tvc::g_lrp.load() == 1;
  tviews::Tick(false, 0.55, 0, 0, false, true, false, 0);
  const bool off = !tvc::g_engaged.load() && tvc::g_lrp.load() == 0 && !tvc::g_cfgOn.load() && tvc::g_onPass.load() == nullptr;
  tviews::Tick(false, 0.55, 0, 0, true, true, false, 2);  // kill switch
  const bool killed = !tvc::g_engaged.load() && tvc::g_lrp.load() == 0;
  tviews::Tick(false, 0.55, 0, 0, false, false, false, 2);  // fixation depth's pass hooks absent
  const bool noFix = !tvc::g_engaged.load() && tvc::g_lrp.load() == 0;
  tviews::Tick(true, 0.55, 0, 0, false, true, false, 0);  // [Views] ThreeViews alone: the layer must ask
  const bool tvAlone = !tvc::g_engaged.load() && tvc::g_lrp.load() == 0;
  tviews::Tick(false, 0.55, 0, 0, false, true, false, 0);
  tviews::Tick(false, 0.55, 0, 0, false, true, false, 0);
  const std::string log = StopReportCapture();
  Check(on2 && on1 && off && killed && noFix && tvAlone && !tvc::g_engaged.load() && !tviews::vstrip::CbOnTable(),
        "lr periphery: the key engages by itself (no hotkey, no Quad Views request), 2 -> 1 live, 0 disengages; not with "
        "the kill switch or without fixation depth; [Views] ThreeViews alone still waits for the layer");
  Check(log.find("lr periphery: ENGAGED mode 2") != std::string::npos && log.find("lr periphery: mode 1") != std::string::npos &&
            log.find("lr periphery: off ([Views] LrPeriphery=0)") != std::string::npos &&
            log.find("lr periphery: not engaged (engine optimizations off") != std::string::npos,
        "lr periphery: the read-out's log lines (ENGAGED mode N, mode N, off, not engaged with the reason)");
  if (log.find("lr periphery: ENGAGED mode 2") == std::string::npos) printf("%s\n", log.c_str());
}

}  // namespace lrptest
