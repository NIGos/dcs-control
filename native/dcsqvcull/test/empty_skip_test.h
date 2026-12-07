// Empty terrain buckets, region proof and skip gate (src/empty_region.h, src/empty_skip.h; REVIEW-2 2026-12-07 §1.1).
//   1. Soundness: random scenes run through a per-instance model of DCS's Parse rule (empty_oracle.h's header) for
//      cameras drawn inside the region: every bucket an instance reaches is "possible" in the region proof (0
//      violations), the proof is not vacuous, and the region with zero margins equals empty_oracle.h's point proof.
//   2. Inside(): what moves a camera out of the region.
//   3. Gate: arm reasons, skip answers, list / block / tables checks, verify latch, off and latched states.
//   4. Live dumps (Saved Games\DCS\Scripts\DcsQvCull\empty_oracle_dump, read only; SKIP when absent): the region proof
//      of every aux-free cascade chain gives 0 false empties against DCS's own counts and Parse records.
#pragma once
#include "../src/empty_skip.h"
#include <random>

namespace eskiptest {
using namespace eoracle;

struct TInst {
  int32_t type;
  float pos[3];  // relative to the block
  float X[3], Y[3], Z[3];
  uint32_t options;
};
struct TScene {
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  std::vector<Block> blk;
  std::vector<std::vector<TInst>> inst;
  Tables T() const {
    Tables t;
    t.obj = obj.data(), t.nObj = obj.size(), t.lod = lod.data(), t.nLod = lod.size();
    return t;
  }
};
inline double Len(const float* v) { return std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]); }

// The Parse rule for one instance (empty_oracle.h header), in double: the buckets it writes.
inline void KernelInst(const TScene& s, const Cam& c, const Block& b, const TInst& in, std::vector<uint32_t>& out) {
  if (in.type < 0 || static_cast<size_t>(in.type) >= s.obj.size()) return;
  const Obj& o = s.obj[in.type];
  double p[3];
  for (int k = 0; k < 3; ++k) p[k] = in.pos[k] + (double(b.pos[k]) - c.origin[k]);
  const double sc = Len(in.X);
  double dist;
  if (c.ortho == 1) dist = c.orthoDist;
  else {
    double d2 = 0;
    for (int k = 0; k < 3; ++k) d2 += (c.lodZero[k] - p[k]) * (c.lodZero[k] - p[k]);
    dist = std::sqrt(d2);
  }
  const double f = c.factor;
  if (!(o.distOff * (std::max)(sc, 1.0) + sc * o.lodsMaxFar * f >= dist)) return;
  if (c.rtLights && o.lightIndex >= 0) return;
  double ctr[3];
  for (int k = 0; k < 3; ++k) ctr[k] = p[k] + o.bs[0] * in.X[k] + o.bs[1] * in.Y[k] + o.bs[2] * in.Z[k];
  double R;
  if (c.ortho == 1) R = o.bs[3];
  else {
    const double a = std::fabs(o.maxY / (std::max)(std::fabs(double(c.sun[1])), 0.2));
    R = (std::max)(double(o.bs[3]), a * std::sqrt(double(c.sun[0]) * c.sun[0] + double(c.sun[2]) * c.sun[2]));
  }
  const double r = sc * R;
  for (int i = 0; i < 6; ++i) {
    const double d = c.planes[i][0] * ctr[0] + c.planes[i][1] * ctr[1] + c.planes[i][2] * ctr[2] + c.planes[i][3];
    if (d < -r) return;
  }
  const double q = dist / ((std::min)((std::max)(sc, 1e-4), 1.0) * f);
  const uint32_t opts = in.options | 2u | static_cast<uint32_t>(o.modelOptions);
  for (int l = 0; l < (std::min)(o.lodCount, kMaxLods); ++l) {
    const Lod& L = s.lod[o.lodStart + l];
    if ((opts & 8) && !L.last) continue;
    const double lo = ((opts & 8) && L.last) ? 0.0 : L.d[0];
    if (lo < q && q < L.d[3] && (opts & static_cast<uint32_t>(L.mask))) out.push_back(static_cast<uint32_t>(L.iFragment));
  }
}
// The records empty_oracle.h's BuildBlockW would make from these instances.
inline void Recs(const std::vector<TInst>& in, std::vector<Rec>& out) {
  out.clear();
  for (const TInst& i : in) {
    Rec* r = nullptr;
    for (Rec& x : out)
      if (x.type == i.type) r = &x;
    const float s = static_cast<float>(Len(i.X)), z = static_cast<float>(Len(i.Z));
    if (!r) {
      out.push_back(Rec{});
      r = &out.back();
      r->type = i.type, r->sMin = r->sMax = s, r->zMax = z;
      for (int k = 0; k < 3; ++k) r->pMin[k] = r->pMax[k] = i.pos[k];
    } else {
      r->sMin = (std::min)(r->sMin, s), r->sMax = (std::max)(r->sMax, s), r->zMax = (std::max)(r->zMax, z);
      for (int k = 0; k < 3; ++k) r->pMin[k] = (std::min)(r->pMin[k], i.pos[k]), r->pMax[k] = (std::max)(r->pMax[k], i.pos[k]);
    }
    r->optOr |= i.options;
    (i.options & 8) ? (r->any8 = true) : (r->anyNo8 = true);
  }
}

inline void RandUnit(std::mt19937& g, double* v) {
  std::normal_distribution<double> n(0, 1);
  double l = 0;
  do {
    for (int k = 0; k < 3; ++k) v[k] = n(g);
    l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  } while (l < 1e-6);
  for (int k = 0; k < 3; ++k) v[k] /= l;
}
// Rodrigues rotation of v about unit axis a by angle t
inline void Rot(const double* a, double t, const float* v, double* out) {
  const double c = std::cos(t), s = std::sin(t);
  const double d = a[0] * v[0] + a[1] * v[1] + a[2] * v[2];
  const double x[3] = {a[1] * v[2] - a[2] * v[1], a[2] * v[0] - a[0] * v[2], a[0] * v[1] - a[1] * v[0]};
  for (int k = 0; k < 3; ++k) out[k] = v[k] * c + x[k] * s + a[k] * d * (1 - c);
}

inline TScene MakeScene(std::mt19937& g, int ortho) {
  std::uniform_real_distribution<float> u(0, 1);
  TScene s;
  const int nT = 24;
  for (int t = 0; t < nT; ++t) {
    Obj o{};
    o.lodsMaxFar = 40 + 400 * u(g), o.lodsMaxFarBlend = 0, o.distOff = 5 * u(g);
    o.bs[0] = u(g) - 0.5f, o.bs[1] = u(g) - 0.5f, o.bs[2] = u(g), o.bs[3] = 1 + 6 * u(g);
    o.maxY = 3 + 15 * u(g);
    o.lodCount = 1 + static_cast<int>(u(g) * 4), o.lodStart = static_cast<int>(s.lod.size());
    o.lightIndex = (t % 7 == 3) ? 1 : -1, o.modelOptions = 0;
    float lo = 0;
    for (int l = 0; l < o.lodCount; ++l) {
      Lod L{};
      const float hi = lo + 10 + 120 * u(g);
      L.d[0] = lo, L.d[3] = hi, L.iFragment = static_cast<int32_t>(t * 8 + l), L.mask = (l == 0 && t % 5 == 0) ? 4 : 0xff;
      L.last = l == o.lodCount - 1;
      s.lod.push_back(L);
      lo = hi;
    }
    s.obj.push_back(o);
  }
  for (int b = 0; b < 30; ++b) {
    Block bl{};
    bl.pos[0] = 1000.f + 64.f * (b % 6), bl.pos[1] = 0, bl.pos[2] = 2000.f + 64.f * (b / 6), bl.count = 0;
    std::vector<TInst> in;
    const int n = 1 + static_cast<int>(u(g) * 30);
    for (int i = 0; i < n; ++i) {
      TInst x{};
      x.type = static_cast<int32_t>(u(g) * nT) % nT;
      x.pos[0] = 64 * u(g), x.pos[1] = 30 * u(g), x.pos[2] = 64 * u(g);
      double a[3];
      RandUnit(g, a);
      const float sc = 0.3f + 1.4f * u(g);
      // an orthogonal frame: X horizontal, Y up, Z = X x Y; |X| = |Y| = sc, |Z| = sc * (0.5..1.5)
      const double yaw = 6.283 * u(g);
      x.X[0] = static_cast<float>(sc * std::cos(yaw)), x.X[2] = static_cast<float>(sc * std::sin(yaw));
      x.Y[1] = sc;
      const float zl = sc * (0.5f + u(g));
      x.Z[0] = static_cast<float>(-zl * std::sin(yaw)), x.Z[2] = static_cast<float>(zl * std::cos(yaw));
      x.options = (u(g) < 0.2f) ? 8u : 1u;
      in.push_back(x);
    }
    bl.count = static_cast<uint32_t>(in.size());
    s.blk.push_back(bl);
    s.inst.push_back(std::move(in));
  }
  (void)ortho;
  return s;
}
inline Cam MakeCam(std::mt19937& g, int ortho) {
  std::uniform_real_distribution<float> u(0, 1);
  Cam c{};
  c.origin[0] = 1024, c.origin[1] = 0, c.origin[2] = 2048;
  c.lodZero[0] = 100 + 100 * u(g), c.lodZero[1] = 5, c.lodZero[2] = 50 + 100 * u(g);
  c.sun[0] = -0.3f, c.sun[1] = 0.8f, c.sun[2] = 0.5f;
  c.ortho = ortho, c.orthoDist = 0, c.factor = 1.5f + u(g);
  // a box around lodZero (a cascade): +-w on two axes perpendicular to the sun, depth along it
  double sn[3] = {c.sun[0], c.sun[1], c.sun[2]};
  const double l = std::sqrt(sn[0] * sn[0] + sn[1] * sn[1] + sn[2] * sn[2]);
  for (double& x : sn) x /= l;
  double a[3] = {sn[1], -sn[0], 0};
  double al = std::sqrt(a[0] * a[0] + a[1] * a[1]);
  for (double& x : a) x /= al;
  double b[3] = {sn[1] * a[2] - sn[2] * a[1], sn[2] * a[0] - sn[0] * a[2], sn[0] * a[1] - sn[1] * a[0]};
  const double w = 20 + 80 * u(g), dep = 150;
  const double* ax[3] = {a, b, sn};
  const double half[3] = {w, w, dep};
  for (int i = 0; i < 3; ++i) {
    const double cd = ax[i][0] * c.lodZero[0] + ax[i][1] * c.lodZero[1] + ax[i][2] * c.lodZero[2];
    for (int sgn = 0; sgn < 2; ++sgn) {
      float* P = c.planes[i * 2 + sgn];
      const double s = sgn ? -1.0 : 1.0;  // n.p + d >= 0 inside [cd - half, cd + half]
      for (int k = 0; k < 3; ++k) P[k] = static_cast<float>(s * ax[i][k]);
      P[3] = static_cast<float>(sgn ? cd + half[i] : -(cd - half[i]));
    }
  }
  return c;
}
// A camera inside region g of c (each bound at 95 %).
inline Cam Perturb(std::mt19937& g, const Cam& c, const eregion::Region& r) {
  std::uniform_real_distribution<double> u(0, 1);
  Cam n = c;
  double v[3];
  RandUnit(g, v);
  const double m = r.move * 0.95 * u(g);
  for (int k = 0; k < 3; ++k) n.lodZero[k] = static_cast<float>(c.lodZero[k] + v[k] * m);
  RandUnit(g, v);
  const double ss = r.sunEps * 0.9 * u(g);
  for (int k = 0; k < 3; ++k) n.sun[k] = static_cast<float>(c.sun[k] + v[k] * ss);
  double ax[3];
  RandUnit(g, ax);
  const double t = r.rot * 0.95 * u(g);
  for (int i = 0; i < 6; ++i) {
    double nn[3];
    Rot(ax, t, c.planes[i], nn);
    double dot = 0;
    for (int k = 0; k < 3; ++k) n.planes[i][k] = static_cast<float>(nn[k]), dot += (nn[k] - c.planes[i][k]) * c.lodZero[k];
    const double shift = r.move * 0.9 * (2 * u(g) - 1);
    n.planes[i][3] = static_cast<float>(c.planes[i][3] - dot + shift);
  }
  return n;
}

inline void Soundness() {
  std::mt19937 g(20261207);
  size_t violations = 0, writes = 0, provenBuckets = 0, insideFail = 0, pointMismatch = 0, scenes = 0;
  const eregion::Region regions[] = {{0.5, 5 * 3.14159265 / 180, 0.01}, {5, 15 * 3.14159265 / 180, 0.02}};
  for (int sc = 0; sc < 40; ++sc) {
    const int ortho = sc % 2 ? 2 : 0;
    TScene s = MakeScene(g, ortho);
    Cam c = MakeCam(g, ortho);
    const Tables T = s.T();
    // zero margins = the point proof
    {
      Result a, b;
      std::vector<Rec> rs;
      for (size_t bi = 0; bi < s.blk.size(); ++bi) {
        Recs(s.inst[bi], rs);
        for (const Rec& r : rs) EvalRec(T, c, s.blk[bi], r, a), eregion::EvalRecRegion(T, c, eregion::Region{}, s.blk[bi], r, b);
      }
      const size_t nb = (std::max)(a.bucket.size(), b.bucket.size());
      for (size_t k = 0; k < nb; ++k) pointMismatch += a.Possible(static_cast<uint32_t>(k)) != b.Possible(static_cast<uint32_t>(k));
    }
    for (const eregion::Region& rg : regions) {
      ++scenes;
      std::vector<eskip::BlockIn> bin;
      std::vector<uint32_t> list;
      for (size_t bi = 0; bi < s.blk.size(); ++bi) {
        eskip::BlockIn x;
        x.id = static_cast<uint32_t>(bi), x.blk = s.blk[bi], x.sig = 1 + bi;
        Recs(s.inst[bi], x.recs);
        bin.push_back(std::move(x));
        list.push_back(static_cast<uint32_t>(bi));
      }
      auto p = eskip::MakeProof(T, 7, c, rg, list, bin, 1);
      for (uint32_t b = 0; b < s.obj.size() * 8; ++b) provenBuckets += !p->res.Possible(b) && (b % 8) < static_cast<uint32_t>(s.obj[b / 8].lodCount);
      for (int k = 0; k < 60; ++k) {
        const Cam n = Perturb(g, c, rg);
        insideFail += !eregion::Inside(c, n, rg);
        std::vector<uint32_t> out;
        for (size_t bi = 0; bi < s.blk.size(); ++bi)
          for (const TInst& in : s.inst[bi]) KernelInst(s, n, s.blk[bi], in, out);
        writes += out.size();
        for (uint32_t b : out) violations += !p->res.Possible(b);
      }
    }
  }
  char m[256];
  snprintf(m, sizeof m, "empty skip: region proof sound on %zu random scene/regions (%zu kernel writes from cameras inside, %zu outside "
           "the proof)", scenes, writes, violations);
  Check(violations == 0 && writes > 1000, m);
  snprintf(m, sizeof m, "empty skip: region proof not vacuous (%zu bucket proofs over the scenes)", provenBuckets);
  Check(provenBuckets > 100, m);
  Check(insideFail == 0, "empty skip: Inside() accepts every camera drawn inside the region");
  Check(pointMismatch == 0, "empty skip: zero margins give empty_oracle.h's point proof exactly");
}

inline void InsideCases() {
  std::mt19937 g(5);
  const Cam c = MakeCam(g, 2);
  const eregion::Region r{0.5, 5 * 3.14159265 / 180, 0.01};
  Check(eregion::Inside(c, c, r), "empty skip: Inside(same camera)");
  Cam n = c;
  n.lodZero[0] += 0.6f;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects lodZeroPos moved past the margin");
  n = c;
  n.origin[0] += 64;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects a new origin");
  n = c;
  n.factor *= 1.0001f;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects another instancerFactor");
  n = c;
  n.ortho = 1;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects another orthoCamera");
  n = c;
  {
    double ax[3] = {0, 1, 0}, out[3];
    Rot(ax, 6 * 3.14159265 / 180, c.planes[0], out);
    for (int k = 0; k < 3; ++k) n.planes[0][k] = static_cast<float>(out[k]);
  }
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects a plane turned past the angle");
  n = c;
  n.planes[2][3] += 0.6f;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects a plane moved past the margin");
  n = c;
  n.sun[1] += 0.02f;
  Check(!eregion::Inside(c, n, r), "empty skip: Inside rejects the sun moved past its margin");
}

inline void GateCases() {
  std::mt19937 g(11);
  TScene s = MakeScene(g, 2);
  Cam c = MakeCam(g, 2);
  const Tables T = s.T();
  std::vector<eskip::BlockIn> bin;
  std::vector<uint32_t> list;
  for (size_t bi = 0; bi < s.blk.size(); ++bi) {
    eskip::BlockIn x;
    x.id = static_cast<uint32_t>(100 + bi), x.blk = s.blk[bi], x.sig = 1000 + bi;
    Recs(s.inst[bi], x.recs);
    bin.push_back(std::move(x));
    list.push_back(static_cast<uint32_t>(100 + bi));
  }
  const eregion::Region r{0.5, 5 * 3.14159265 / 180, 0.01};
  auto p = eskip::MakeProof(T, 42, c, r, list, bin, 1);
  uint32_t imp = 0xffffffff, pos = 0xffffffff;
  for (uint32_t b = 0; b < s.obj.size() * 8; ++b) {
    if ((b % 8) >= static_cast<uint32_t>(s.obj[b / 8].lodCount)) continue;
    if (!p->res.Possible(b) && imp == 0xffffffff) imp = b;
    if (p->res.Possible(b) && pos == 0xffffffff) pos = b;
  }
  Check(imp != 0xffffffff && pos != 0xffffffff, "empty skip gate: the fixture has proven and possible buckets");
  auto sig = [](uint32_t id) { return static_cast<uint64_t>(id) + 900; };
  eskip::Gate gt;
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig) == eskip::kOff && !gt.Skip(0, imp), "empty skip gate: off by default, never skips");
  gt.SetOn(true);
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig) == eskip::kNoProof, "empty skip gate: no proof published: not armed");
  gt.Publish(0, p);
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig) == eskip::kArmed, "empty skip gate: same camera, list, blocks, tables: armed");
  Check(gt.Skip(0, imp) && !gt.Skip(0, pos), "empty skip gate: skips a proven bucket, keeps a possible one");
  Check(!gt.Skip(1, imp), "empty skip gate: another cascade without its proof never skips");
  std::vector<uint32_t> sub(list.begin() + 3, list.begin() + 10);
  Check(gt.Arm(0, c, sub.data(), sub.size(), 42, sig) == eskip::kArmed, "empty skip gate: a subset of the proved blocks arms");
  std::vector<uint32_t> extra = list;
  extra.push_back(999);
  Check(gt.Arm(0, c, extra.data(), extra.size(), 42, sig) == eskip::kListNew && !gt.Skip(0, imp),
        "empty skip gate: a block outside the proof disarms");
  auto sig2 = [](uint32_t id) { return id == 105 ? 7ull : static_cast<uint64_t>(id) + 900; };
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig2) == eskip::kBlockChanged, "empty skip gate: a changed block disarms");
  auto sig0 = [](uint32_t) { return 0ull; };
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig0) == eskip::kBlockChanged, "empty skip gate: an unknown block signature disarms");
  Check(gt.Arm(0, c, list.data(), list.size(), 43, sig) == eskip::kTables, "empty skip gate: changed static tables disarm");
  Cam away = c;
  away.lodZero[2] += 3;
  Check(gt.Arm(0, away, list.data(), list.size(), 42, sig) == eskip::kOutside && !gt.Skip(0, imp), "empty skip gate: camera outside disarms");
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig) == eskip::kArmed, "empty skip gate: back inside: armed again");
  gt.SetVerifyEvery(30);
  Check(gt.VerifyDue(60) && !gt.VerifyDue(61), "empty skip gate: verify every 30th frame");
  gt.OnCount(0, imp, 0);
  Check(!gt.Latched() && gt.Skip(0, imp), "empty skip gate: a zero count keeps the skip");
  gt.OnCount(0, imp, 3);
  Check(gt.Latched() && !gt.Skip(0, imp) && gt.LatchBucket() == imp, "empty skip gate: a count > 0 latches off at once");
  Check(gt.Arm(0, c, list.data(), list.size(), 42, sig) == eskip::kLatched, "empty skip gate: latched stays off");
  eskip::Gate g2;
  g2.SetOn(true);
  g2.Publish(0, p);
  g2.Arm(0, c, list.data(), list.size(), 42, sig);
  g2.OnInputMismatch(0);
  Check(g2.Latched() && !g2.Skip(0, imp), "empty skip gate: an input mismatch latches off");
  // a listed block without summaries gives no proof
  std::vector<eskip::BlockIn> few(bin.begin(), bin.begin() + 5);
  auto p2 = eskip::MakeProof(T, 42, c, r, list, few, 2);
  Check(p2->res.all, "empty skip: a listed block without its instances proves nothing");
}

// ---- live dumps ---------------------------------------------------------------------------------------------------
inline std::vector<uint8_t> ReadFileBytes(const std::wstring& p) {
  std::vector<uint8_t> v;
  FILE* f = nullptr;
  if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return v;
  fseek(f, 0, SEEK_END);
  const long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  v.resize(n > 0 ? n : 0);
  if (n > 0 && fread(v.data(), 1, n, f) != static_cast<size_t>(n)) v.clear();
  fclose(f);
  return v;
}
inline void Dumps() {
  wchar_t prof[MAX_PATH];
  const DWORD pn = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  if (!pn || pn >= MAX_PATH) {
    QvSkip("empty skip dumps: no USERPROFILE\n");
    return;
  }
  const std::wstring root = std::wstring(prof) + L"\\Saved Games\\DCS\\Scripts\\DcsQvCull\\empty_oracle_dump\\";
  std::vector<std::wstring> dirs;
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW((root + L"*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) {
    QvSkip("empty skip dumps: no empty_oracle_dump folder (EmptyOracleDump captures)\n");
    return;
  }
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
    const std::wstring ses = root + fd.cFileName + L"\\";
    WIN32_FIND_DATAW f2{};
    HANDLE h2 = FindFirstFileW((ses + L"p*").c_str(), &f2);
    if (h2 == INVALID_HANDLE_VALUE) continue;
    do
      if (f2.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) dirs.push_back(ses + f2.cFileName + L"\\");
    while (FindNextFileW(h2, &f2));
    FindClose(h2);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  size_t chains = 0, draws = 0, proven = 0, falseEmpty = 0;
  for (const std::wstring& d : dirs) {
    const auto meta = ReadFileBytes(d + L"meta.txt");
    std::string ms(meta.begin(), meta.end());
    unsigned nx = 0, recs = 0, end = 0;
    int var = -1, pass = -1, aux = -1;
    if (sscanf_s(ms.c_str(), "x=%u variant=%d pass=%d parseRecords=%u end=%u aux=%d", &nx, &var, &pass, &recs, &end, &aux) != 6) continue;
    if (pass < 1 || pass > 3 || aux != 0) continue;  // aux-free cascades c0-c2 only (the skip's scope)
    const auto t3 = ReadFileBytes(d + L"t3.bin"), t4 = ReadFileBytes(d + L"t4.bin"), t8 = ReadFileBytes(d + L"t8.bin"),
               t9 = ReadFileBytes(d + L"t9.bin"), sb = ReadFileBytes(d + L"sub.bin"), c10 = ReadFileBytes(d + L"cb10.bin"),
               c11 = ReadFileBytes(d + L"cb11.bin"), mb = ReadFileBytes(d + L"main.bin"), ab = ReadFileBytes(d + L"args.bin"),
               bb = ReadFileBytes(d + L"blocks.bin");
    Tables T;
    T.obj = reinterpret_cast<const Obj*>(t3.data()), T.nObj = t3.size() / 64;
    T.lod = reinterpret_cast<const Lod*>(t4.data()), T.nLod = t4.size() / 48;
    T.sub = sb.empty() ? nullptr : reinterpret_cast<const SubObj*>(sb.data()), T.nSub = sb.size() / 76;
    Cam cam;
    if (!CamFrom(c10.data(), c10.size(), c11.data(), c11.size(), cam)) continue;
    std::vector<eskip::BlockIn> bin;
    for (size_t o = 0; o + 8 <= bb.size();) {
      uint32_t b, n;
      memcpy(&b, &bb[o], 4), memcpy(&n, &bb[o + 4], 4);
      o += 8;
      if (o + n * 4ull > bb.size()) break;
      eskip::BlockIn x;
      x.id = b, x.blk = b < t8.size() / 20 ? reinterpret_cast<const Block*>(t8.data())[b] : Block{};
      x.sig = eskip::Sig(&bb[o], n * 4ull);
      const bool whole = n >= (std::min)(x.blk.count, 128u) * 8ull;  // a short slice = not fetched: leave it out (no proof)
      if (x.blk.count && whole) BuildBlockW(static_cast<Variant>(var), reinterpret_cast<const uint32_t*>(&bb[o]), x.blk, x.recs);
      if (whole) bin.push_back(std::move(x));
      o += n * 4ull;
    }
    std::vector<uint32_t> list(reinterpret_cast<const uint32_t*>(t9.data()),
                               reinterpret_cast<const uint32_t*>(t9.data()) + (std::min<size_t>)(nx, t9.size() / 4));
    // listed blocks with no instances are not in blocks.bin: add them empty
    for (uint32_t b : list) {
      bool have = false;
      for (const auto& q : bin) have = have || q.id == b;
      if (!have) {
        eskip::BlockIn e;
        e.id = b, e.blk = b < t8.size() / 20 ? reinterpret_cast<const Block*>(t8.data())[b] : Block{}, e.sig = 1;
        if (!e.blk.count) bin.push_back(e);
      }
    }
    auto p = eskip::MakeProof(T, 1, cam, eregion::Region{0.5, 5 * 3.14159265 / 180, 0.01}, list, bin, 1);
    ++chains;
    const uint32_t* aw = reinterpret_cast<const uint32_t*>(ab.data());
    for (size_t k = 0; k < ab.size() / 32; ++k) {
      ++draws;
      if (!p->res.Possible(aw[k * 8 + 7])) ++proven, falseEmpty += aw[k * 8 + 1] != 0;
    }
    const uint32_t* mw = reinterpret_cast<const uint32_t*>(mb.data());
    for (unsigned i = 0; i < recs && (i + 1) * 64ull <= mb.size(); ++i) falseEmpty += !p->res.Possible(mw[i * 16] & 0xffffff);
  }
  if (!chains) {
    QvSkip("empty skip dumps: no aux-free cascade chain among the dumps\n");
    return;
  }
  char m[256];
  snprintf(m, sizeof m, "empty skip: live dumps, %zu aux-free c0-c2 chains: region proof (0.5 m, 5 deg) proves %zu of %zu draws empty, "
           "%zu false empties", chains, proven, draws, falseEmpty);
  Check(falseEmpty == 0 && proven > 0, m);
}

inline void Run() {
  printf("-- empty skip (region proof, gate) --\n");
  Soundness();
  InsideCases();
  GateCases();
  Dumps();
}

}  // namespace eskiptest
