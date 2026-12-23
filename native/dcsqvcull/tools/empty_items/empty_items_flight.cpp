// empty_items_flight.exe <session folder> [...]: the offline study of notes/empty-items-flight.md. Reads only; one JSON object a line on stdout.
//   {"k":"why",...}     why the proof calls an item empty (per pass, items a frame), at the recorded camera and 25 m around it
//   {"k":"ladder",...}  items a frame proven for a sphere of radius R around the recorded camera, one list for all chains (as the lever's list)
//   {"k":"tier",...}    the same, each place with its own largest radius (the tiered list): the share left at a distance d from the centre
//   {"k":"alt",...}     the ladder with the camera raised by h metres (same blocks: an estimate, DCS loads other far blocks up there)
//   {"k":"capsule",...} items a frame proven along a straight path of length L (radius 50 m), from the recorded camera, two directions
//   {"k":"path",...}    --path: the lever's own list along a path (empty_item_proof.h MakeList with a Path: tiers, blocks of all recordings, origin slack), items a
//                       frame left out for a camera on the path and 50 / 100 / 250 m beside it, by speed (15 or 30 s ahead), height and direction
//   {"k":"stream",...}  --stream: 300 kt; a part of the blocks nobody listed is taken out of the recordings and comes back while the list is in use, as DCS
//                       streams them (eilist::Fits, Lower): places whose reach then differs from a list made with all of them (must be 0), items a frame
//                       before and after, ms a block for the judge thread, us a chain for the render thread's question (eilist::Usable)
//   {"k":"turn",...}    --turn: a whole flight in circles, by turn rate and frame rate, with lists for the way straight on and along the turn: the lever's own steps
//                       (a look a second, WayAhead, a list due, its check, the camera leaving its way), items a frame left out, lists a minute
//   --fly <file>        the same along a flown way: lines "seconds x y z" (metres from the recorded camera), e.g. from a round's orbit.tsv
// One recording per chain (the first); --all: every recording. The proof is empty_item_proof.h's (the CPU's object list refused, as MakeList).
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <functional>
#include <set>
#include "count.h"
#include "../../src/empty_item_way.h"
using namespace eitems;

namespace {
// Reasons a record does not mark a bucket (bits), the same arithmetic as eregion::EvalRecRegion with the frustum off.
enum : uint8_t { kTouched = 1, kGate = 2, kFar = 4, kNear = 8, kOpt = 16, kRt = 32, kSubFar = 64 };
struct Why {
  std::vector<uint8_t> bits;  // by bucket
  void Add(int32_t f, uint8_t b) {
    const size_t i = static_cast<uint32_t>(f) & 0xffffffu;
    if (i >= bits.size()) bits.resize(i + 1, 0);
    bits[i] |= b;
  }
};
void AllLods(const Tables& t, int32_t type, Why& w, uint8_t b) {
  if (type < 0 || static_cast<size_t>(type) >= t.nObj) return;
  const Obj& o = t.obj[type];
  for (int l = 0; l < (std::min)(o.lodCount, kMaxLods); ++l) {
    const int64_t li = static_cast<int64_t>(o.lodStart) + l;
    if (li >= 0 && static_cast<size_t>(li) < t.nLod) w.Add(t.lod[li].iFragment, b);
  }
}
void Children(const Tables& t, int32_t type, Why& w, uint8_t b) {
  const Obj& o = t.obj[type];
  for (int32_t k = 0; k < o.subCount; ++k) {
    const int64_t si = static_cast<int64_t>(o.subStart) + k;
    if (si < 0 || static_cast<size_t>(si) >= t.nSub) continue;
    AllLods(t, t.sub[si].subobject, w, b);
  }
}
void EvalWhy(const Tables& t, const Cam& c, double move, const Block& blk, const Rec& r, Why& w) {
  if (r.type < 0 || static_cast<size_t>(r.type) >= t.nObj) return;
  const Obj& o = t.obj[r.type];
  if (c.rtLights != 0 && o.lightIndex >= 0) return AllLods(t, r.type, w, kTouched | kRt);
  if (r.bad || !std::isfinite(c.factor) || c.factor <= 0) return;
  double lo[3], hi[3], mag = 0;
  for (int k = 0; k < 3; ++k) {
    const double rel = static_cast<double>(blk.pos[k]) - c.origin[k];
    lo[k] = r.pMin[k] + rel, hi[k] = r.pMax[k] + rel;
    mag = (std::max)(mag, std::fabs(static_cast<double>(blk.pos[k])) + std::fabs(c.origin[k]) +
                              (std::max)(std::fabs(static_cast<double>(r.pMin[k])), std::fabs(static_cast<double>(r.pMax[k]))) + std::fabs(c.lodZero[k]) + move);
  }
  const double padP = mag * 4e-7 + 1e-4;
  for (int k = 0; k < 3; ++k) lo[k] -= padP, hi[k] += padP;
  double dMin, dMax;
  if (c.ortho == 1) dMin = dMax = c.orthoDist;
  else {
    double n2 = 0, f2 = 0;
    for (int k = 0; k < 3; ++k) {
      const double z = c.lodZero[k];
      const double dn = z < lo[k] ? lo[k] - z : (z > hi[k] ? z - hi[k] : 0.0);
      const double df = (std::max)(std::fabs(z - lo[k]), std::fabs(z - hi[k]));
      n2 += dn * dn, f2 += df * df;
    }
    dMin = (std::max)(std::sqrt(n2) - move, 0.0), dMax = std::sqrt(f2) + move;
  }
  dMin = dMin * (1 - kRel) - kAbs, dMax = dMax * (1 + kRel) + kAbs;
  const double f = c.factor, sLo = r.sMin, sHi = r.sMax;
  auto gateAt = [&](double s) { return o.distOff * (std::max)(s, 1.0) + s * o.lodsMaxFar * f; };
  double gMax = (std::max)(gateAt(sLo), gateAt(sHi));
  if (sLo < 1 && sHi > 1) gMax = (std::max)(gMax, gateAt(1.0));
  if (std::isfinite(gMax) && gMax + std::fabs(gMax) * kRel + kAbs < dMin) {
    AllLods(t, r.type, w, kTouched | kGate);
    if (o.subCount > 0) Children(t, r.type, w, kTouched | kSubFar);
    return;
  }
  const double cLo = (std::min)((std::max)(sLo, 1e-4), 1.0) * f, cHi = (std::min)((std::max)(sHi, 1e-4), 1.0) * f;
  const double qMin = (std::max)(dMin, 0.0) / cHi * (1 - kRel) - 1e-6, qMax = dMax / cLo * (1 + kRel) + 1e-6;
  const uint32_t opts = r.optOr | 2u | static_cast<uint32_t>(o.modelOptions);
  const bool mod8 = (o.modelOptions & 8) != 0;
  const bool canNo8 = r.anyNo8 && !mod8, can8 = r.any8 || mod8;
  for (int l = 0; l < (std::min)(o.lodCount, kMaxLods); ++l) {
    const int64_t li = static_cast<int64_t>(o.lodStart) + l;
    if (li < 0 || static_cast<size_t>(li) >= t.nLod) continue;
    const Lod& L = t.lod[li];
    uint8_t b = kTouched;
    if ((opts & static_cast<uint32_t>(L.mask)) == 0) b |= kOpt;
    else {
      bool any = false;
      if (canNo8) any = true, b |= qMin >= L.d[3] ? kFar : (qMax <= L.d[0] ? kNear : 0);
      if (can8 && L.last != 0) any = true, b |= qMin >= L.d[3] ? kFar : (qMax <= 0 ? kNear : 0);
      if (!any) b |= kOpt;
    }
    w.Add(L.iFragment, b);
  }
  if (o.subCount > 0) Children(t, r.type, w, kTouched | kSubFar);
}

std::vector<std::unique_ptr<Chain>> LoadAll(Session& s, bool all) {
  std::vector<std::unique_ptr<Chain>> ch;
  std::map<int, int> seen;
  WIN32_FIND_DATAA fd{};
  HANDLE h = FindFirstFileA((s.dir + "\\c*_*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return ch;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    auto c = std::make_unique<Chain>();
    if (!Load(s, fd.cFileName, *c).empty()) continue;
    if (!all && seen[c->chain]++) continue;
    ch.push_back(std::move(c));
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  return ch;
}
// The proof of chain c for camera `cam` and radius `move` (empty_item_proof.h Prove, with the camera given).
Result ProveAt(Session& s, const Chain& c, const Cam& cam, double move) {
  Result r;
  Tables t;
  const Block* t8 = nullptr;
  size_t n8 = 0;
  if (!s.TabsOf(c, t, t8, n8) || c.num("foreign")) {
    r.all = true;
    return r;
  }
  eregion::Tests band;
  band.frustum = false;
  for (const auto& e : c.near3) {
    if (e.first >= n8) continue;
    const std::vector<Rec>* recs = s.Recs(c.layout, e.second, t8[e.first]);
    if (!recs) {
      r.all = true;
      return r;
    }
    for (const Rec& rec : *recs) eregion::EvalRecRegion(t, cam, eregion::Region{move, 0, 0}, t8[e.first], rec, r, band);
  }
  Use u;
  u.list52 = false, u.rest = true, u.move = move;
  FromAux(c, cam, t, u, r);
  if (!r.all) CloseChildren(t, r);
  return r;
}
// Items a frame (per pass) whose every draw's bucket none of the proofs can fill: one list for all chains, as MakeList makes it.
struct Frame {
  double p[kPasses] = {}, all = 0, items[kPasses] = {}, empty[kPasses] = {};
};
Frame CountFrame(const std::vector<std::unique_ptr<Chain>>& ch, const std::vector<Result>& r) {
  Frame o;
  std::map<int, int> per;
  for (const auto& c : ch) ++per[c->chain];
  for (size_t i = 0; i < ch.size(); ++i) {
    const Chain& c = *ch[i];
    const double w = 1.0 / per[c.chain];
    for (const Item& it : c.items) {
      if (!it.n || static_cast<size_t>(it.draw0) + it.n > c.draws.size()) continue;
      const uint32_t pass = c.draws[it.draw0].pass;
      if (pass >= kPasses) continue;
      bool proven = true, empty = true;
      for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) {
        empty = empty && !c.draws[k].count;
        for (const Result& x : r) proven = proven && !x.Possible(c.draws[k].bucket);
      }
      o.items[pass] += w, o.empty[pass] += w * empty;
      if (proven) o.p[pass] += w, o.all += w;
    }
  }
  return o;
}
std::string Passes(const double (&p)[kPasses]) {
  char b[256];
  snprintf(b, sizeof b, "[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f]", p[0], p[1], p[2], p[3], p[4], p[5]);
  return b;
}
std::vector<Result> ProveAll(Session& s, const std::vector<std::unique_ptr<Chain>>& ch, double dx, double dy, double dz, double move) {
  std::vector<Result> r;
  for (const auto& c : ch) {
    Cam cam = c->cam;
    cam.lodZero[0] += static_cast<float>(dx), cam.lodZero[1] += static_cast<float>(dy), cam.lodZero[2] += static_cast<float>(dz);
    r.push_back(ProveAt(s, *c, cam, move));
  }
  return r;
}
// The lever's steps of a flight at `at` (metres from the recorded camera), without DCS: what empty_item_lever.h Tick does with a list along the way.
struct Flown {
  double items = 0, most = 0, off = 0, dist = 0;  // items a frame, the share of frames without any, the mean distance from the way of the list in use
  int lists = 0, left = 0;                        // begun; left behind before their check was through
  double makeMs = 0, sec = 0;
  double point = 0;                               // items a frame by lists for the places themselves, every 5 s: what no way ahead can be better than
};
constexpr double kCheckFrames = 235;  // of a later list's check, 31 calls (round 20261223-0230, lists 2 to 40)
Flown FlyOn(Session& s, const std::vector<std::unique_ptr<Chain>>& every, const std::function<void(double, double*)>& at, double from, double to, double fps, bool turns) {
  const std::vector<double> tiers = {25, 50, 100, 250, 500, 1000};
  struct One {
    eilist::List l;
    double items[6] = {};
  };
  std::map<int, int> per;
  for (const auto& c : every) ++per[c->chain];
  const Cam& c0 = every[0]->cam;
  const auto key = [&](double t) {
    double p[3];
    at(t, p);
    eilist::CamKey k;
    memcpy(k.origin, c0.origin, 12);
    for (int i = 0; i < 3; ++i) k.lodZero[i] = static_cast<float>(c0.lodZero[i] + p[i]);
    return k;
  };
  const auto count = [&](One& o) {
    for (const auto& c : every)
      for (const Item& it : c->items) {
        if (!it.n || static_cast<size_t>(it.draw0) + it.n > c->draws.size() || c->draws[it.draw0].pass >= kPasses) continue;
        for (int q = 0; q < 6; ++q) {
          bool ok = true;
          for (uint32_t j = it.draw0; j < it.draw0 + it.n; ++j) ok = ok && o.l.ProvenAt(c->draws[j].off / 4, tiers[static_cast<size_t>(q)]);
          o.items[q] += ok ? 1.0 / per[c->chain] : 0.0;
        }
      }
  };
  std::unique_ptr<One> use, next;
  std::vector<eiway::Pos> pos;
  const double took = kCheckFrames / fps, ahead = (std::max)(15.0, (std::min)(60.0, 2.5 * took + 2));
  double last = -1e9, ready = 0, behind = 0, tick = from;
  Flown f;
  uint64_t frames = 0;
  for (double t = from; t < to; t += 0.05) {
    const eilist::CamKey k = key(t);
    if (next && !(eilist::CamDist(k, next->l.cams[0]) <= next->l.move)) behind += 0.05;
    else behind = 0;
    if (next && behind * fps >= 30) next.reset(), ++f.left;
    if (next && t >= ready) use = std::move(next);
    if (t >= tick) {
      tick += 1;
      eiway::Pos p{t, {}};
      at(t, p.p), pos.push_back(p);
      while (t - pos.front().t > 4.5) pos.erase(pos.begin());
      eiway::Way w;
      if (!next && t - last >= 3 && (!use || !(eilist::CamDist(k, use->l.cams[0]) <= 250) || eilist::WayGone(k, use->l.cams[0]) > 0.5) && eiway::WayAhead(pos, ahead, 8000, 1, w, turns)) {
        last = t;
        Path p1;
        static_cast<eregion::Way&>(p1) = w, p1.tiers = tiers;
        memcpy(p1.origin, k.origin, 12), memcpy(p1.lodZero, k.lodZero, 12);
        Made m;
        auto n = std::make_unique<One>();
        const auto t0 = std::chrono::steady_clock::now();
        const std::string why = MakeList(s, every, m, 250, &p1);
        f.makeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), ++f.lists;
        if (!why.empty() || ListOf(m, n->l)) continue;
        count(*n);
        next = std::move(n), ready = t + 0.15 + took, behind = 0;
      }
    }
    if (t - from < 25) continue;  // the first lists are the start's
    ++frames;
    const double d = use ? eilist::CamDist(k, use->l.cams[0]) : 1e9;
    int q = 0;
    while (q < 6 && !(d <= tiers[static_cast<size_t>(q)])) ++q;
    const double n = q < 6 ? use->items[q] : 0;
    f.items += n, f.off += n == 0, f.dist += (std::min)(d, 5000.0), f.most = (std::max)(f.most, n);
  }
  int at5 = 0;
  for (double t = from + 25; turns && t < to; t += 5) {
    const eilist::CamKey k = key(t);
    Path p1;
    p1.tiers = tiers, memcpy(p1.origin, k.origin, 12), memcpy(p1.lodZero, k.lodZero, 12);
    Made m;
    One o;
    if (!MakeList(s, every, m, 250, &p1).empty() || ListOf(m, o.l)) continue;
    count(o), f.point += o.items[0], ++at5;
  }
  if (at5) f.point /= at5;
  f.sec = to - from;
  if (frames) f.items /= frames, f.off /= frames, f.dist /= frames;
  return f;
}
void SayFlown(const char* name, const char* what, double fps, bool turns, const Flown& f) {
  printf("{\"k\":\"turn\",\"session\":\"%s\",\"way\":\"%s\",\"fps\":%.0f,\"lists\":\"%s\",\"items\":%.1f,\"point\":%.1f,\"most\":%.1f,\"none\":%.3f,\"off_m\":%.0f,\"lists_a_minute\":%.1f,\"left_behind\":%d,\"make_ms\":%.0f}\n", name, what, fps,
         turns ? "turn" : "straight", f.items, f.point, f.most, f.off, f.dist, f.lists * 60 / f.sec, f.left, f.lists ? f.makeMs / f.lists : 0);
  fflush(stdout);
}
}  // namespace

int main(int argc, char** argv) {
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  bool all = false, quick = false, pathMode = false, stream = false, turn = false;
  std::string fly;
  for (int a = 1; a < argc; ++a) {
    if (!strcmp(argv[a], "--all")) {
      all = true;
      continue;
    }
    if (!strcmp(argv[a], "--path")) {
      pathMode = true;
      continue;
    }
    if (!strcmp(argv[a], "--turn")) {
      turn = true;
      continue;
    }
    if (!strcmp(argv[a], "--fly") && a + 1 < argc) {
      fly = argv[++a];
      continue;
    }
    if (!strcmp(argv[a], "--stream")) {
      stream = true;
      continue;
    }
    if (!strcmp(argv[a], "--quick")) {
      quick = true;
      continue;
    }
    Session s;
    if (!s.Open(argv[a])) {
      printf("{\"k\":\"bad\",\"dir\":\"%s\"}\n", argv[a]);
      continue;
    }
    const auto ch = LoadAll(s, all);
    if (ch.empty()) continue;
    const std::string name = std::string(argv[a]).substr(std::string(argv[a]).find_last_of("\\/") + 1);
    if (turn || !fly.empty()) {
      const std::vector<std::unique_ptr<Chain>> every = LoadAll(s, true);
      for (double fps : {30.0, 45.0, 90.0}) {
        for (double deg : {0.0, 1.0, 2.0, 3.0, 4.0, 6.0, 8.0, 10.0}) {
          if (!turn) break;
          const double w = deg * 3.14159265358979323846 / 180, v = 250;
          const auto at = [&](double t, double* p) { p[1] = 0, p[0] = w > 0 ? v / w * std::sin(w * t) : v * t, p[2] = w > 0 ? v / w * (1 - std::cos(w * t)) : 0; };
          for (const bool turns : {false, true}) SayFlown(name.c_str(), (std::to_string(static_cast<int>(deg)) + " deg/s").c_str(), fps, turns, FlyOn(s, every, at, 0, 85, fps, turns));
        }
        if (!fly.empty()) {
          std::vector<eiway::Pos> way;
          if (FILE* f = nullptr; !fopen_s(&f, fly.c_str(), "r") && f) {
            for (eiway::Pos p; fscanf_s(f, "%lf %lf %lf %lf", &p.t, &p.p[0], &p.p[1], &p.p[2]) == 4;) way.push_back(p);
            fclose(f);
          }
          if (way.size() < 2) break;
          const auto at = [&](double t, double* p) {
            auto i = std::lower_bound(way.begin() + 1, way.end() - 1, t, [](const eiway::Pos& x, double y) { return x.t < y; });
            const eiway::Pos &a1 = *(i - 1), &b1 = *i;
            const double u = b1.t > a1.t ? (t - a1.t) / (b1.t - a1.t) : 0;
            for (int k = 0; k < 3; ++k) p[k] = a1.p[k] + u * (b1.p[k] - a1.p[k]);
          };
          for (const bool turns : {false, true}) SayFlown(name.c_str(), "flown", fps, turns, FlyOn(s, every, at, way.front().t, way.back().t, fps, turns));
        }
      }
      continue;
    }
    if (stream) {
      using Clock = std::chrono::steady_clock;
      const auto since = [](Clock::time_point t) { return std::chrono::duration<double, std::micro>(Clock::now() - t).count(); };
      std::vector<std::unique_ptr<Chain>> every = LoadAll(s, true);
      Path p;
      memcpy(p.origin, every[0]->cam.origin, 12), memcpy(p.lodZero, every[0]->cam.lodZero, 12);
      p.seg[0] = 300 * 0.514444 * 15, p.tiers = {25, 50, 100, 250, 500, 1000};
      const auto make = [&](eilist::List& l) {
        Made m;
        std::string why = MakeList(s, every, m, 250, &p);
        if (why.empty() && ListOf(m, l)) why = "no list";
        l.lower = true, l.tiers.assign(p.tiers.begin(), p.tiers.end());
        return why;
      };
      const auto items = [&](const eilist::List& l) {
        std::map<int, int> per;
        for (const auto& c : every) ++per[c->chain];
        double n = 0;
        for (const auto& c : every)
          for (const Item& it : c->items) {
            if (!it.n || static_cast<size_t>(it.draw0) + it.n > c->draws.size() || c->draws[it.draw0].pass >= kPasses) continue;
            bool ok = true;
            for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) ok = ok && l.ProvenAt(c->draws[k].off / 4, 0);
            n += ok ? 1.0 / per[c->chain] : 0.0;
          }
        return n;
      };
      eilist::List whole, part;
      std::string why = make(whole);
      if (!why.empty()) {
        printf("{\"k\":\"stream\",\"session\":\"%s\",\"why\":\"%s\"}\n", name.c_str(), why.c_str());
        continue;
      }
      std::set<uint32_t> listed, out;
      for (const auto& c : every) listed.insert(c->t9.begin(), c->t9.end());
      std::map<uint32_t, std::pair<uint64_t, Block>> gone;
      size_t near0 = every[0]->near3.size();
      for (auto& c : every) {
        Tables t;
        const Block* t8 = nullptr;
        size_t n8 = 0;
        if (!s.TabsOf(*c, t, t8, n8)) continue;
        for (size_t i = 0; i < c->near3.size();) {
          const auto e = c->near3[i];
          if (listed.count(e.first) || (e.first * 2654435761u >> 24) >= 10 || e.first >= n8 || !s.pool.count(e.second)) {  // 4 % of them
            ++i;
            continue;
          }
          gone[e.first] = {e.second, t8[e.first]};
          c->near3[i] = c->near3.back(), c->near3.pop_back();
        }
      }
      why = make(part);
      if (!why.empty()) {
        printf("{\"k\":\"stream\",\"session\":\"%s\",\"why\":\"%s\"}\n", name.c_str(), why.c_str());
        continue;
      }
      const double before = items(part);
      double most = 0, sum = 0;
      size_t lowered = 0, refused = 0;
      for (const auto& e : gone) {
        const std::vector<uint32_t>& w = s.pool[e.second.first];
        const auto t0 = Clock::now();
        if (!eilist::Fits(part, e.second.second, w.data(), w.size())) eilist::Lower(part, e.second.second, w.data(), w.size()) ? ++lowered : ++refused;
        const double us = since(t0);
        sum += us, most = (std::max)(most, us);
      }
      std::map<uint32_t, float> a, b;
      for (size_t i = 0; i < part.reach.size(); ++i)
        if (part.reach[i] > 0) a[static_cast<uint32_t>(i)] = part.reach[i];
      for (size_t i = 0; i < whole.reach.size(); ++i)
        if (whole.reach[i] > 0) b[static_cast<uint32_t>(i)] = whole.reach[i];
      size_t more = 0, less = 0;
      for (const auto& e : a) more += !b.count(e.first) || b[e.first] < e.second;
      for (const auto& e : b) less += !a.count(e.first) || a[e.first] < e.second;
      // the render thread's question at a chain's start: every block of its list written to and judged, the dearest case
      double ask = 0;
      size_t asked = 0, okays = 0, blocks = 0;
      std::vector<uint32_t> bad(8192, ~0u), fits(8192, ~0u);
      for (const auto& c : every) {
        eilist::CamKey k;
        memcpy(k.origin, c->cam.origin, 12), memcpy(k.lodZero, c->cam.lodZero, 12);
        k.rtLights = c->cam.rtLights, k.ortho = c->cam.ortho, k.orthoDist = c->cam.orthoDist, k.factor = c->cam.factor;
        double d = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < 100; ++i) okays += eilist::Usable(whole, k, c->layout, c->t9.data(), c->t9.size(), bad, fits, &d) == eilist::kOk;
        ask += since(t0) / 100, ++asked, blocks += c->t9.size();
      }
      printf("{\"k\":\"stream\",\"session\":\"%s\",\"near\":%zu,\"streamed\":%zu,\"places\":%zu,\"more\":%zu,\"less\":%zu,\"lowered\":%zu,\"not\":%zu,\"items\":[%.1f,%.1f,%.1f],\"judge_us\":%.0f,\"judge_us_most\":%.0f,\"cams\":%zu,\"usable_us\":%.2f,\"list\":%zu,\"ok\":%.2f}\n",
             name.c_str(), near0, gone.size(), b.size(), more, less, lowered, refused, before, items(part), items(whole), gone.empty() ? 0.0 : sum / gone.size(), most, whole.cams.size(), ask / asked, blocks / asked,
             okays / 100.0 / asked);
      fflush(stdout);
      continue;
    }
    if (pathMode) {
      std::vector<std::unique_ptr<Chain>> every = LoadAll(s, true);  // as the lever: every recording
      for (double h : {0.0, 150.0, 600.0, 3000.0})
        for (double ahead : {15.0, 30.0})
          for (double kt : {0.0, 150.0, 300.0, 500.0})
            for (int dir = 0; dir < 2; ++dir) {
              if (kt == 0 && (dir || ahead > 15)) continue;
              const double v = kt * 0.514444, len = (std::min)(v * ahead, 8000.0);
              Path p;
              memcpy(p.origin, every[0]->cam.origin, 12), memcpy(p.lodZero, every[0]->cam.lodZero, 12);
              p.lodZero[1] += static_cast<float>(h);
              p.seg[dir ? 2 : 0] = len;
              p.tiers = {25, 50, 100, 250, 500, 1000};
              Made m;
              const auto t0 = std::chrono::steady_clock::now();
              const std::string why = MakeList(s, every, m, 250, &p);
              const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
              eilist::List l;
              if (!why.empty() || ListOf(m, l)) {
                printf("{\"k\":\"path\",\"session\":\"%s\",\"why\":\"%s\"}\n", name.c_str(), why.c_str());
                continue;
              }
              double at[4] = {};  // items a frame left out at 0 / 50 / 100 / 250 m from the path
              const double off[4] = {0, 50, 100, 250};
              std::map<int, int> per;
              for (const auto& c : every) ++per[c->chain];
              for (const auto& c : every)
                for (const Item& it : c->items) {
                  if (!it.n || static_cast<size_t>(it.draw0) + it.n > c->draws.size() || c->draws[it.draw0].pass >= kPasses) continue;
                  for (int q = 0; q < 4; ++q) {
                    bool ok = true;
                    for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) ok = ok && l.ProvenAt(c->draws[k].off / 4, off[q]);
                    at[q] += ok ? 1.0 / per[c->chain] : 0.0;
                  }
                }
              printf("{\"k\":\"path\",\"session\":\"%s\",\"h\":%.0f,\"kt\":%.0f,\"ahead\":%.0f,\"dir\":\"%s\",\"length\":%.0f,\"ms\":%.0f,\"proven\":%u,\"items\":[%.1f,%.1f,%.1f,%.1f]}\n",
                     name.c_str(), h, kt, ahead, dir ? "z" : "x", len, ms, l.proven, at[0], at[1], at[2], at[3]);
              fflush(stdout);
            }
      continue;
    }
    // 1. why, at 0 and 25 m: per item a frame, the class of its draws' buckets
    for (double move : {0.0, 25.0}) {
      std::map<std::string, double> cls[kPasses];
      std::vector<Result> rs;
      std::vector<Why> ws;
      for (const auto& c : ch) {
        rs.push_back(ProveAt(s, *c, c->cam, move));
        Why w;
        Tables t;
        const Block* t8 = nullptr;
        size_t n8 = 0;
        if (s.TabsOf(*c, t, t8, n8))
          for (const auto& e : c->near3)
            if (e.first < n8)
              if (const auto* recs = s.Recs(c->layout, e.second, t8[e.first]))
                for (const Rec& rec : *recs) EvalWhy(t, c->cam, move, t8[e.first], rec, w);
        ws.push_back(std::move(w));
      }
      std::map<int, int> per;
      for (const auto& c : ch) ++per[c->chain];
      for (size_t i = 0; i < ch.size(); ++i) {
        const Chain& c = *ch[i];
        for (const Item& it : c.items) {
          if (!it.n || static_cast<size_t>(it.draw0) + it.n > c.draws.size()) continue;
          const uint32_t pass = c.draws[it.draw0].pass;
          if (pass >= kPasses) continue;
          bool proven = true;
          uint8_t bits = 0;
          for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) {
            const uint32_t b = c.draws[k].bucket;
            for (const Result& x : rs) proven = proven && !x.Possible(b);
            for (const Why& w : ws) bits |= b < w.bits.size() ? w.bits[b] : 0;
          }
          if (!proven) continue;
          std::string k;
          if (!(bits & kTouched)) k = "absent";
          else {
            const char* n[] = {"gate", "far", "near", "opt", "rt", "subfar"};
            for (int q = 0; q < 6; ++q)
              if (bits & (2 << q)) k += (k.empty() ? "" : "+") + std::string(n[q]);
          }
          cls[pass][k] += 1.0 / per[c.chain];
        }
      }
      printf("{\"k\":\"why\",\"session\":\"%s\",\"move\":%.0f,\"pass\":[", name.c_str(), move);
      for (int p = 0; p < kPasses; ++p) {
        printf("%s{", p ? "," : "");
        bool c1 = false;
        for (const auto& e : cls[p]) printf("%s\"%s\":%.1f", c1 ? "," : "", e.first.c_str(), e.second), c1 = true;
        printf("}");
      }
      printf("]}\n");
      fflush(stdout);
    }
    // 2. the ladder of radii, one list for all chains; the tiered list falls out of it (a place's tier = its largest radius)
    const double radii[] = {0, 25, 50, 100, 250, 500, 1000, 2000, 4000, 8000, 16000, 32000};
    const auto t0 = std::chrono::steady_clock::now();
    for (double h : {0.0, 150.0, 600.0, 1500.0, 3000.0, 6000.0}) {
      if (quick && h > 0) break;
      for (double R : radii) {
        const auto r = ProveAll(s, ch, 0, h, 0, R);
        const Frame f = CountFrame(ch, r);
        printf("{\"k\":\"%s\",\"session\":\"%s\",\"h\":%.0f,\"move\":%.0f,\"items\":%.1f,\"pass\":%s,\"all_items\":%s,\"empty_items\":%s}\n", h ? "alt" : "ladder", name.c_str(), h, R, f.all,
               Passes(f.p).c_str(), Passes(f.items).c_str(), Passes(f.empty).c_str());
        fflush(stdout);
      }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // one proof's time (all chains of a frame, 25 m), for the cost of proving anew in flight
    const auto t1 = std::chrono::steady_clock::now();
    (void)ProveAll(s, ch, 0, 0, 0, 25);
    const double one = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    printf("{\"k\":\"time\",\"session\":\"%s\",\"chains\":%zu,\"ladder_ms\":%.0f,\"one_frame_proof_ms\":%.1f}\n", name.c_str(), ch.size(), ms, one);
    fflush(stdout);
    if (quick) continue;
    // 3. capsules: the path from the recorded camera, along +x and +z, length L, radius 50: proven where every sphere of radius 100 at 100 m steps proves
    for (double h : {0.0, 600.0, 3000.0}) {
      for (int dir = 0; dir < 2; ++dir) {
        std::vector<std::vector<Result>> at;
        for (int k = 0; k <= 40; ++k) at.push_back(ProveAll(s, ch, dir ? 0 : 100.0 * k, h, dir ? 100.0 * k : 0, 100));
        for (int L : {0, 500, 1000, 2000, 4000}) {
          std::vector<Result> r;
          for (int k = 0; k <= L / 100; ++k) r.insert(r.end(), at[k].begin(), at[k].end());
          const Frame f = CountFrame(ch, r);
          printf("{\"k\":\"capsule\",\"session\":\"%s\",\"h\":%.0f,\"dir\":\"%s\",\"length\":%d,\"items\":%.1f,\"pass\":%s}\n", name.c_str(), h, dir ? "z" : "x", L, f.all, Passes(f.p).c_str());
          fflush(stdout);
        }
      }
    }
  }
  return 0;
}
