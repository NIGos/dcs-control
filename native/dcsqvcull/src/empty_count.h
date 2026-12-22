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
constexpr size_t kNearLever = 65536;          // the lever's, whose recordings are not files: as many full blocks as the cache holds (kBcMaxWords)
size_t g_nearHave = 0, g_nearOf = 0, g_nearCut = 0;  // worker: the blocks around the camera of the last chain asked: fetched, wanted, left out for the cap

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
std::atomic<bool> g_leverCount{false};       // the recordings go to the lever's memory (LeverJob), not to files: [D3D] EmptyItemSkip
void CountTick() {
  if (g_countN.load() <= 0 || g_leverCount.load()) return;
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
      if (j.nearB.size() < (g_leverCount.load() ? kNearLever : kNearMax)) j.nearB.push_back(e.second);
    j.nearDone = true;
  }
  std::vector<Req> want;
  bool all = true;
  g_nearOf = j.nearB.size(), g_nearHave = 0, g_nearCut = j.nearAll - (std::min)(j.nearAll, j.nearB.size());
  for (uint32_t b : j.nearB) {
    if (Cached(q.bc, b, t8[b])) {
      ++g_nearHave;
      continue;
    }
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
// A table's name by its content; 0 for none.
uint64_t TableHash(const void* p, size_t n) {
  if (!p || !n) return 0;
  uint64_t h = 1469598103934665603ull ^ n;
  for (size_t i = 0; i + 4 <= n; i += 4) {
    uint32_t w;
    memcpy(&w, static_cast<const uint8_t*>(p) + i, 4);
    h = (h ^ w) * 1099511628211ull;
  }
  return h | 1;  // never 0
}
// A table by its content: its name, or 0 when it could not be written.
uint64_t CountTable(const void* p, size_t n) {
  if (!p || !n) return 0;
  const uint64_t h = TableHash(p, n);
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

// ---------------------------------------------------------------------------
// [D3D] EmptyItemSkip (empty_item_lever.h): the same recordings, kept in memory. What CountJob writes into a folder is put here into an
// eitems::Session and its Chains, field by field, so that the list is made by the same code (empty_item_proof.h MakeList) from the same bytes
// (test/empty_oracle_test.h holds a recording read back from its files against the one made here). Worker thread.
// ---------------------------------------------------------------------------
struct LeverRec {
  eitems::Session s;
  std::unordered_map<uint32_t, eitems::NewBlock> news;  // flight: what DCS wrote into the blocks since (empty_item_guard.h Marked), up to newsAt of the writes
  size_t newsAt = 0;
  uint64_t newsSeq = 0;                                 // ... and the guard's count of contents then (empty_item_guard.h Release)
  std::map<uint32_t, eitems::UBlock> carry;             // flight: blocks only the recordings before these had, not written to since (this session's pool has their instances)
  std::map<uint32_t, uint32_t> places;                  // flight: place -> bucket of the recordings before these, made while no list was in use
  std::vector<std::unique_ptr<eitems::Chain>> ch;
  uint64_t written = 0, failed = 0, noLayout = 0;
  uint32_t watch = 0;  // the write watch they were made under: g_countWatch is 0 once the recordings end, the watch stands on
  bool said = false;   // the lever has named the recordings its lists stand without
};
LeverRec g_leverRec;  // worker
inline std::string Hex(uint64_t h) {
  char b[20];
  snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(h));
  return b;
}
// The chain of a job as CountJob records it. False: no recording (the reasons as CountJob's: not wanted, an odd frame, older than the watch, inputs missing).
bool ChainOfJob(const Job& j, int parV, eitems::Session& s, eitems::Chain& c, uint64_t& noLayout) {
  if (!CountWants(j.chainIx)) return false;  // it has one
  if (j.odd) return Lose(kLoOdd), false;
  if (g_countWatch && j.frame <= g_countFrom.load()) return Lose(kLoOld), false;
  if (j.prods.empty() || !j.nearDone) return Lose(kLoCamera), false;  // NearReady found no camera or no tables
  const JProd& q = j.prods[0];
  const JProd* asub = nullptr;
  for (const JProd& p : j.prods)
    if (p.kind == kAsub && p.mSub && p.mSub->ready.load()) asub = &p;
  size_t n8 = 0;
  const eoracle::Block* t8 = T8(q, n8);
  if (parV < 0 || !q.m3 || !q.m4 || !t8 || !q.bc || q.t9.empty()) {
    ++noLayout, Lose(kLoLayout);
    return false;
  }
  for (uint32_t b : j.nearB) {
    auto it = q.bc->blocks.find(b);
    auto id = q.bc->fetchId.find(b);
    if (it == q.bc->blocks.end() || id == q.bc->fetchId.end() || !Cached(q.bc, b, t8[b])) return Lose(kLoAgain), false;  // fetched again with another content since
    c.near3.push_back({b, id->second});
    if (!s.pool.count(id->second)) s.pool[id->second] = it->second;
  }
  const uint64_t h3 = TableHash(q.m3->bytes.data(), q.m3->bytes.size()), h4 = TableHash(q.m4->bytes.data(), q.m4->bytes.size());
  const uint64_t h8 = TableHash(t8, n8 * 20), hs = asub ? TableHash(asub->mSub->bytes.data(), asub->mSub->bytes.size()) : 0;
  if (!h3 || !h4 || !h8 || !hs) return Lose(kLoTable), false;
  const auto tab = [&](uint64_t h, const void* p, size_t n) {
    std::vector<uint8_t>& t = s.tab[Hex(h)];
    if (t.empty()) t.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
  };
  tab(h3, q.m3->bytes.data(), q.m3->bytes.size()), tab(h4, q.m4->bytes.data(), q.m4->bytes.size()), tab(h8, t8, n8 * 20), tab(hs, asub->mSub->bytes.data(), asub->mSub->bytes.size());
  for (const ItemRec& it : j.items) c.items.push_back({it.draw0, it.n, it.ticks});
  for (size_t k = 0; k < j.draws.size() && k * 8 + 7 < j.args.size(); ++k) c.draws.push_back({j.draws[k].pass, j.args[k * 8 + 1], j.args[k * 8 + 7] & 0xffffff, j.draws[k].off});
  c.t9 = q.t9;
  c.open.assign(j.open.begin(), j.open.end());
  if (!eoracle::CamFrom(q.cb10.data(), q.cb10.size(), q.cb11.data(), q.cb11.size(), c.cam)) return Lose(kLoCamera), false;
  uint32_t snapAsub = j.end;
  for (size_t i = 1; i < j.prods.size(); ++i) {
    const JProd& p = j.prods[i];
    if (p.kind == kAsub) snapAsub = (std::min)(snapAsub, p.snap);
    if (p.kind != kParseAux) continue;
    eitems::Aux a;
    a.x = p.x, a.snap = p.snap, a.stride = p.a7stride;
    eoracle::Cam ca;  // a producer with another camera than the Parse's: no proof is made from it (stride 0), as CountJob writes it
    if (!eoracle::CamFrom(p.cb10.data(), p.cb10.size(), p.cb11.data(), p.cb11.size(), ca) || memcmp(ca.origin, c.cam.origin, 12) || memcmp(ca.lodZero, c.cam.lodZero, 12) ||
        memcmp(&ca.factor, &c.cam.factor, 4) || ca.ortho != c.cam.ortho || memcmp(&ca.orthoDist, &c.cam.orthoDist, 4) || ca.rtLights != c.cam.rtLights)
      a.stride = 0;
    a.cb0 = p.acb0, a.list = p.a7;
    c.aux.push_back(std::move(a));
  }
  const uint32_t parse = (std::min)(j.prods.size() > 1 ? j.prods[1].snap : j.end, j.end);
  for (uint32_t r = 0; r < j.end; ++r) {
    const uint32_t b = j.main[static_cast<size_t>(r) * 16] & 0xffffff;
    ++c.recs[b];
    if (r >= parse) (r >= snapAsub ? c.childB : c.auxB).insert(b);
  }
  c.name = "c" + std::to_string(j.chainIx) + "_" + std::to_string(g_countDone[j.chainIx]);
  c.chain = j.chainIx, c.layout = parV;
  c.meta = {{"v", "1"}, {"watch", std::to_string(g_countWatch)}, {"chain", std::to_string(j.chainIx)}, {"chains", std::to_string(j.chains)}, {"frame", std::to_string(j.frame)},
            {"layout", std::to_string(parV)}, {"parse", std::to_string(parse)}, {"asub", std::to_string(snapAsub)}, {"aux", std::to_string(c.aux.size())},
            {"foreign", j.foreign ? "1" : "0"}, {"open", std::to_string(c.open.size())}, {"near", std::to_string(j.nearB.size())}, {"near_all", std::to_string(j.nearAll)},
            {"t3", Hex(h3)}, {"t4", Hex(h4)}, {"t8", Hex(h8)}, {"sub", Hex(hs)}};
  return true;
}
// One more recording for the lever.
void LeverJob(const Job& j, int parV) {
  auto c = std::make_unique<eitems::Chain>();
  if (!ChainOfJob(j, parV, g_leverRec.s, *c, g_leverRec.noLayout)) {
    if (CountWants(j.chainIx) && !j.odd && j.nearDone && !(g_countWatch && j.frame <= g_countFrom.load()) && !j.prods.empty()) ++g_leverRec.failed;
    return;
  }
  ++g_countDone[j.chainIx], ++g_leverRec.written;
  g_leverRec.ch.push_back(std::move(c));
}
constexpr uint32_t kNoDrawSure = 2;  // a chain recorded so often without a draw has none (the height map's)
// The chains that want a recording, for the render thread (NextWanted): those with none, and none on its way.
void LeverWants() {
  if (!g_leverCount.load()) return;
  uint64_t want = 0;
  for (int c = 0; c < kCountChains; ++c)
    if (CountWants(c) && g_countNoDraw[c].load() < kNoDrawSure && std::none_of(g_pend.begin(), g_pend.end(), [&](const Job& j) { return j.chainIx == c && !j.odd && j.frame > g_countFrom.load(); })) want |= 1ull << c;
  g_want.store(want, std::memory_order_release);
}
void LeverStarts(uint32_t watch) {
  for (auto& x : c_lostWhy) x = 0;
  g_oddTotal = 0, g_fetchUsMost = 0, g_stepUsMost = 0, g_nearHave = g_nearOf = g_nearCut = 0;
  g_countWatch = watch;
  g_leverCount = true, g_countOn = true;
  g_want = ~0ull, g_wantOn = true;
}
void LeverForget(int n) {
  g_countN = n, g_countDone.clear(), g_countPool.clear(), g_countTabs.clear();
  g_countNoLayout = g_countFailed = g_countWritten = 0;
  for (auto& x : g_countNoDraw) x = 0;
  g_leverRec = LeverRec{};
}
// The lever's recordings: n of every chain from now on (a new watch, so a new list); 0 stops. "" or why they cannot be made.
std::string LeverRecord(int n) {
  LeverForget(n);
  if (n <= 0) {
    g_countOn = false, g_leverCount = false, g_countWatch = 0, g_wantOn = false, g_want = 0, g_moreReq = false;
    return "";
  }
  if (const std::string why = eiguard::g_install(); !why.empty()) {
    g_countN = 0, g_countOn = false, g_leverCount = false, g_countWatch = 0;
    return "the write watch could not be hooked: " + why;
  }
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  uint32_t watch = static_cast<uint32_t>(t.QuadPart >> 10) | 1u;
  if (watch == eiguard::g_gen.load()) watch += 2;  // another one than the watch that stands
  LeverStarts(watch);
  eiguard::g_lightReq = false;
  eiguard::g_req.store(g_countWatch, std::memory_order_release);
  return "";
}
// The lever rests: the watch goes, and a light one that knows the camera only takes its place. Nothing is recorded, kept or judged.
void LeverRest() {
  LeverForget(0);
  g_countOn = false, g_leverCount = false, g_countWatch = 0, g_wantOn = false, g_want = 0, g_moreReq = false;
  eiguard::g_lightReq = true;
  uint32_t gen = eiguard::g_gen.load() + 2;
  eiguard::g_req.store(gen ? gen : 2, std::memory_order_release);
}
// One more of every chain under the watch that stands (flight: a zoom or a producer the recordings do not know, blocks nobody knows whole). The list in use
// stays. All of it from copies made after this, so a block not written to since is as recorded, whatever was known of it before.
void LeverMore(uint32_t watch) {
  LeverForget(1);
  LeverStarts(watch);
  g_moreReq.store(true, std::memory_order_release);
}
// Has the render thread begun the watch of these recordings?
inline bool LeverBegun() { return g_countWatch && eiguard::g_gen.load() == g_countWatch && !g_moreReq.load(std::memory_order_acquire); }
// The state of the recordings, with every reason one was lost for.
std::string LeverSays() {
  std::string have, none, why;
  const int n = static_cast<int>(g_chainsMost.load());
  for (int i = 0; i < n && i < kCountChains; ++i) {
    const auto it = g_countDone.find(i);
    std::string& to = it != g_countDone.end() && it->second ? have : none;
    to += (to.empty() ? "" : ",") + std::to_string(i);
    if (&to == &none) to += g_noBlocks[i].load() >= kNoBlocksSure ? "(no blocks)" : g_countNoDraw[i].load() ? "(drew nothing)" : "";
  }
  for (int i = 0; i < kLosts; ++i)
    if (const uint32_t c = c_lostWhy[i].load()) why += std::string(" ") + kLostNames[i] + "=" + std::to_string(c);
  if (g_oddTotal.load()) why += " (odd frame of " + std::to_string(g_oddTotal.load()) + " chains)";
  return "chains=" + std::to_string(n) + " recorded=" + (have.empty() ? "-" : have) + " without=" + (none.empty() ? "-" : none) + " waiting=" + std::to_string(g_pend.size()) + " blocks=" + std::to_string(g_nearHave) + "/" +
         std::to_string(g_nearOf) + " cut=" + std::to_string(g_nearCut) + " fetch_us_most=" + std::to_string(g_fetchUsMost.load()) + " step_us_most=" + std::to_string(g_stepUsMost.load()) + " lost:" + (why.empty() ? " none" : why);
}
