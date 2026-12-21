// [RtMeasure] EmptyItemsCount=N, with EmptyOracle=1 and EmptyItemsCountDir=<folder> (developer ini, default 0; notes/empty-items.md step 0): N recordings of every
// culling chain of a frame, written for the offline count of whole terrain items a proof could call empty
// (tools/empty_items/empty_items_count.cpp). Measure only: it writes files, DCS draws everything.
//
// What EmptyOracleDump (empty_live.h) lacks and this one has: which draws belong to which item, the flat shadow draws that follow a view's
// chain, the objects of the producers without blocks (S15 / S71: the CPU's list of 52 bytes each; S125: its pattern), and the blocks
// around the camera that were not in this view's list (behind it): a proof that lets the head turn needs them.
//
// Around: every entry of DCS's block table with instances, up to the farthest listed block's distance x 1.05 + 100 m. Entries DCS has freed
// may still stand in the table: they can only make the proof weaker, and a lever could not tell them apart either.
//
// Files, in <EmptyItemsCountDir, else the module's folder\empty_items_count>\<time>\:
//   t_<hash>.bin   tables (objects, levels, blocks, sub-objects), each content once
//   nodraws.bin    per place in the frame (64): captures of a chain that drew nothing (it adds no item)
//   pool.bin       [block, fetch id low, high, words, words...]: instances, each fetch once
//   c<chain>_<n>\  meta.txt, t9, cb10, cb11, near [block, fetch id low, high], items [draw0, n, ticks], draws [pass, count, bucket, args offset],
//                  recs [bucket of each record], aux<k> [kind, groups, first record, stride, cb0 bytes, list bytes, cb0..., list...]
// meta.txt is written last: a folder without it is not complete.
//
// Included by empty_live.h inside namespace eolive. Worker thread; g_countOn is read by the render thread.
std::atomic<int> g_countN{0};
std::wstring g_countBase, g_countDir;         // worker
std::string g_countSays;                      // worker: the write watch's state as logged last
uint32_t g_countWatch = 0;                    // worker: the folder's number of the write watch (empty_item_guard.h); 0 = recorded without it
std::unordered_map<int, int> g_countDone;     // worker: recordings written, by chain
std::unordered_set<uint64_t> g_countPool, g_countTabs;  // worker
std::vector<uint32_t> g_countNoDrawSaid;      // worker: nodraws.bin as written last
uint64_t g_countNoLayout = 0, g_countFailed = 0, g_countWritten = 0;
constexpr size_t kNearMax = 48000;            // 192 MB of instances

// Worker. A change of N starts a new folder; 0 stops.
void CountKey(int n, const std::wstring& base) {
  if (n == g_countN.load()) return;
  g_countN = n, g_countBase = base, g_countDir.clear();
  g_countDone.clear(), g_countPool.clear(), g_countTabs.clear();
  g_countNoLayout = g_countFailed = g_countWritten = 0;
  for (auto& x : g_countNoDraw) x = 0;
  g_countNoDrawSaid.clear();
  const bool watched = g_countWatch && eiguard::g_gen.load() == g_countWatch;
  g_countSays.clear(), g_countWatch = 0;
  if (n <= 0) {
    g_countOn = false;
    if (watched) Log("empty items count: off, rewritten=%llu ended=%d", static_cast<unsigned long long>(eiguard::c_blocks.load() + eiguard::c_tables.load()), eiguard::Broken().empty() ? 0 : 1);
    else Log("empty items count: off");
    return;
  }
  const std::string why = eiguard::g_install();
  if (!why.empty()) Log("empty items count: recorded without the write watch, no list from it can be used: %s", why.c_str());
  else {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    g_countWatch = static_cast<uint32_t>(q.QuadPart >> 10) | 1u;  // another one for each folder and each start of DCS
    eiguard::g_req.store(g_countWatch, std::memory_order_release);
  }
  g_countOn = true;
}
void CountTick() {
  if (g_countN.load() <= 0) return;
  if (g_countWatch && eiguard::g_gen.load() == g_countWatch)
    if (const std::string s = eiguard::Says(); !s.empty() && s != g_countSays) Log("empty items count: the write watch %s", s.c_str()), g_countSays = s;
  if (!g_countDir.empty()) {
    std::vector<uint32_t> v;
    for (auto& x : g_countNoDraw) v.push_back(x.load(std::memory_order_relaxed));
    if (v != g_countNoDrawSaid && WriteBin(g_countDir, L"nodraws.bin", v.data(), v.size() * 4)) g_countNoDrawSaid = v;
    return;
  }
  if (g_countWatch && eiguard::g_gen.load() != g_countWatch) return;  // the render thread begins it
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t t[64];
  swprintf_s(t, L"%04u%02u%02u_%02u%02u%02u\\", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  CreateDirectoryW(g_countBase.c_str(), nullptr);
  g_countDir = g_countBase + t;
  CreateDirectoryW(g_countDir.c_str(), nullptr);
  Log("empty items count: on, measure only, n=%d folder=%ls rewritten_before=%llu build=%s", g_countN.load(), t, static_cast<unsigned long long>(g_countWatch ? eiguard::g_before.load() : 0), DCSQV_COMMIT);
}
inline bool CountWants(int chain) {
  auto it = g_countDone.find(chain);
  return chain >= 0 && (it == g_countDone.end() || it->second < g_countN.load());
}
// The blocks around the camera are chosen once per job and fetched; true when all are there, or the chain needs no more recordings.
bool NearReady(Job& j) {
  if (!CountWants(j.chainIx) || j.prods.empty() || j.prods[0].kind != kParseBlocks) return true;
  JProd& q = j.prods[0];
  size_t n8 = 0;
  const eoracle::Block* t8 = T8(q, n8);
  eoracle::Cam cam;
  if (!t8 || !q.bc || !eoracle::CamFrom(q.cb10.data(), q.cb10.size(), q.cb11.data(), q.cb11.size(), cam)) return true;
  if (!j.nearDone) {
    auto dist = [&](const eoracle::Block& b) {
      double s = 0;
      for (int k = 0; k < 3; ++k) {
        const double v = static_cast<double>(b.pos[k]) - cam.origin[k] - cam.lodZero[k];
        s += v * v;
      }
      return std::sqrt(s);
    };
    std::unordered_set<uint32_t> listed;
    for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g)
      if (q.t9[g] < n8 && t8[q.t9[g]].count && listed.insert(q.t9[g]).second) j.farListed = (std::max)(j.farListed, dist(t8[q.t9[g]]));
    const double r = j.farListed * 1.05 + 100;
    std::vector<std::pair<double, uint32_t>> v;
    for (uint32_t b = 0; b < n8; ++b)
      if (t8[b].count && !listed.count(b)) {
        const double s = dist(t8[b]);
        if (!(s > r)) v.push_back({s, b});  // a position that is no number counts as near
      }
    std::sort(v.begin(), v.end());
    j.nearB.assign(listed.begin(), listed.end());
    j.nearAll = listed.size() + v.size();
    for (const auto& e : v)
      if (j.nearB.size() < kNearMax) j.nearB.push_back(e.second);
    j.nearDone = true;
  }
  std::vector<Req> want;
  bool all = true;
  for (uint32_t b : j.nearB) {
    if (Cached(q.bc, b, t8[b])) continue;
    all = false;
    if (q.bc->asked.insert(b).second) want.push_back(Req{q.bc, b, t8[b].count, t8[b]});
  }
  if (!want.empty()) {
    std::lock_guard<std::mutex> lock(g_reqMu);
    g_req.insert(g_req.end(), want.begin(), want.end());
  }
  return all;
}

inline bool AppendBin(const std::wstring& p, const std::vector<uint32_t>& v) {
  FILE* f = nullptr;
  if (_wfopen_s(&f, p.c_str(), L"ab") || !f) return false;
  const bool ok = v.empty() || fwrite(v.data(), 4, v.size(), f) == v.size();
  return !fclose(f) && ok;
}
// A table by its content: its name, or 0 when it could not be written.
uint64_t CountTable(const void* p, size_t n) {
  if (!p || !n) return 0;
  uint64_t h = 1469598103934665603ull ^ n;
  for (size_t i = 0; i + 4 <= n; i += 4) {
    uint32_t w;
    memcpy(&w, static_cast<const uint8_t*>(p) + i, 4);
    h = (h ^ w) * 1099511628211ull;
  }
  h |= 1;  // never 0
  if (g_countTabs.count(h)) return h;
  wchar_t name[40];
  swprintf_s(name, L"t_%016llx.bin", static_cast<unsigned long long>(h));
  if (!WriteBin(g_countDir, name, p, n)) return 0;
  g_countTabs.insert(h);
  return h;
}
void CountJob(const Job& j, int parV) {
  if (!CountWants(j.chainIx) || j.odd || g_countDir.empty() || j.prods.empty() || !j.nearDone || (g_countWatch && j.frame <= g_countFrom.load())) return;
  const JProd& q = j.prods[0];
  const JProd* asub = nullptr;
  for (const JProd& p : j.prods)
    if (p.kind == kAsub && p.mSub && p.mSub->ready.load()) asub = &p;
  size_t n8 = 0;
  const eoracle::Block* t8 = T8(q, n8);
  if (parV < 0 || !q.m3 || !q.m4 || !t8 || !q.bc || q.t9.empty()) {
    ++g_countNoLayout;
    return;
  }
  const int nth = g_countDone[j.chainIx];
  wchar_t sub[40];
  swprintf_s(sub, L"c%d_%d\\", j.chainIx, nth);
  const std::wstring dir = g_countDir + sub;
  CreateDirectoryW(dir.c_str(), nullptr);
  bool ok = true;
  std::vector<uint32_t> near3, pool;
  std::vector<uint64_t> fresh;
  for (uint32_t b : j.nearB) {
    auto it = q.bc->blocks.find(b);
    auto id = q.bc->fetchId.find(b);
    if (it == q.bc->blocks.end() || id == q.bc->fetchId.end() || !Cached(q.bc, b, t8[b])) {
      ok = false;  // fetched again with another content since
      break;
    }
    const uint32_t lo = static_cast<uint32_t>(id->second), hi = static_cast<uint32_t>(id->second >> 32);
    near3.insert(near3.end(), {b, lo, hi});
    if (g_countPool.count(id->second)) continue;
    fresh.push_back(id->second);
    pool.insert(pool.end(), {b, lo, hi, static_cast<uint32_t>(it->second.size())});
    pool.insert(pool.end(), it->second.begin(), it->second.end());
  }
  ok = ok && AppendBin(g_countDir + L"pool.bin", pool);
  if (ok) g_countPool.insert(fresh.begin(), fresh.end());
  const uint64_t h3 = CountTable(q.m3->bytes.data(), q.m3->bytes.size()), h4 = CountTable(q.m4->bytes.data(), q.m4->bytes.size());
  const uint64_t h8 = CountTable(t8, n8 * 20), hs = asub ? CountTable(asub->mSub->bytes.data(), asub->mSub->bytes.size()) : 0;
  ok = ok && h3 && h4 && h8 && hs;
  std::vector<uint32_t> items, draws, recs;
  for (const ItemRec& it : j.items) items.insert(items.end(), {it.draw0, it.n, it.ticks});
  for (size_t k = 0; k < j.draws.size() && k * 8 + 7 < j.args.size(); ++k)
    draws.insert(draws.end(), {j.draws[k].pass, j.args[k * 8 + 1], j.args[k * 8 + 7], j.draws[k].off});
  for (uint32_t r = 0; r < j.end; ++r) recs.push_back(j.main[static_cast<size_t>(r) * 16] & 0xffffff);
  const std::vector<uint32_t> open(j.open.begin(), j.open.end());
  auto wr = [&](const wchar_t* n, const std::vector<uint32_t>& v) { ok = ok && WriteBin(dir, n, v.data(), v.size() * 4); };
  wr(L"near.bin", near3), wr(L"items.bin", items), wr(L"draws.bin", draws), wr(L"recs.bin", recs), wr(L"t9.bin", q.t9), wr(L"open.bin", open);
  ok = ok && WriteBin(dir, L"cb10.bin", q.cb10.data(), q.cb10.size()) && WriteBin(dir, L"cb11.bin", q.cb11.data(), q.cb11.size());
  int nAux = 0;
  uint32_t snapAsub = j.end;
  for (size_t i = 1; i < j.prods.size(); ++i) {
    const JProd& p = j.prods[i];
    if (p.kind == kAsub) snapAsub = (std::min)(snapAsub, p.snap);
    if (p.kind != kParseAux) continue;
    std::vector<uint8_t> v(24);
    uint32_t h[6] = {p.kind, p.x, p.snap, p.a7stride, static_cast<uint32_t>(p.acb0.size()), static_cast<uint32_t>(p.a7.size())};
    eoracle::Cam ca, cp;  // a producer with another camera than the Parse's: no proof is made from it (stride 0)
    if (!eoracle::CamFrom(p.cb10.data(), p.cb10.size(), p.cb11.data(), p.cb11.size(), ca) ||
        !eoracle::CamFrom(q.cb10.data(), q.cb10.size(), q.cb11.data(), q.cb11.size(), cp) || memcmp(ca.origin, cp.origin, 12) || memcmp(ca.lodZero, cp.lodZero, 12) ||
        memcmp(&ca.factor, &cp.factor, 4) || ca.ortho != cp.ortho || memcmp(&ca.orthoDist, &cp.orthoDist, 4) || ca.rtLights != cp.rtLights)
      h[3] = 0;
    memcpy(v.data(), h, 24);
    v.insert(v.end(), p.acb0.begin(), p.acb0.end());
    v.insert(v.end(), p.a7.begin(), p.a7.end());
    wchar_t n[24];
    swprintf_s(n, L"aux%d.bin", nAux++);
    ok = ok && WriteBin(dir, n, v.data(), v.size());
  }
  char meta[512];
  const int mn = snprintf(meta, sizeof(meta),
                          "v=1 watch=%u chain=%d chains=%d frame=%llu day_ms=%u layout=%d x=%u records=%u parse=%u asub=%u aux=%d foreign=%d items=%zu draws=%zu listed=%zu "
                          "open=%zu near=%zu near_all=%zu far_m=%.0f t3=%016llx t4=%016llx t8=%016llx sub=%016llx build=%s\n",
                          g_countWatch, j.chainIx, j.chains, static_cast<unsigned long long>(j.frame), j.dayMs, parV, q.x, j.end,
                          (std::min)(j.prods.size() > 1 ? j.prods[1].snap : j.end, j.end), snapAsub, nAux, j.foreign ? 1 : 0, j.items.size(), draws.size() / 4,
                          q.t9.size(), open.size(), j.nearB.size(), j.nearAll, j.farListed, static_cast<unsigned long long>(h3), static_cast<unsigned long long>(h4),
                          static_cast<unsigned long long>(h8), static_cast<unsigned long long>(hs), DCSQV_COMMIT);
  ok = ok && mn > 0 && mn < static_cast<int>(sizeof(meta)) && WriteBin(dir, L"meta.txt", meta, static_cast<size_t>(mn));
  if (!ok) {
    ++g_countFailed;
    return;
  }
  ++g_countWritten;
  if (++g_countDone[j.chainIx] >= g_countN.load() || g_countWritten % 10 == 0)
    Log("empty items count: written=%llu chains_seen=%zu chain=%d n=%d no_layout=%llu failed=%llu", static_cast<unsigned long long>(g_countWritten),
        g_countDone.size(), j.chainIx, g_countDone[j.chainIx], static_cast<unsigned long long>(g_countNoLayout), static_cast<unsigned long long>(g_countFailed));
}
