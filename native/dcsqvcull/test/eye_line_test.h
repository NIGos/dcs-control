// "Fast head-turn compensation" (docs/EDGE_LEAD.md) in the dual camera: DCS draws with views turned ahead by another turn in every frame,
// and the layer sends the line between the eyes with each record (src/cockpit_ipd/eye_line.inc). The render thread's own
// steps of a frame (Poll's push, LatchFrame, VerifyFrame, ComputeDw) over the looks around of tests/edge-lead/looks.h:
//   L1 the cockpit's cameras stand on the runtime's eyes, to 0.05 mm in 99.9 % of the views, at x1.25 and x1.4, however the
//      records arrive: in step, one too early now and then, always one ahead; with the pupil shift on too;
//   L2 without a measurement before the frame, a record that is not the frame's own is noticed at view 1: views 1-3 are
//      right in the same frame, view 0 from the next one on;
//   L3 the axis learnt as without the option is not good enough (why the line is sent), and a flight with turned views
//      leaves it as it was;
//   L4 without lines the shifts are the ones of before, to the bit (a hash of a whole flight).
#pragma once

#include "../../../tests/edge-lead/looks.h"

namespace eyelinetest {

namespace ck = ::fixdepth::ckipd;
using edge_looks::Dir;
using edge_looks::Quat;

struct Flight {
  double scale = 1.4;
  bool turned = true, lines = true, measured = true, pupil = false;
  int arrival = 0;  // 0 in step; 1 now and then the next record is already there; 2 it always is
};
struct Result {
  std::vector<double> off[2];  // metres from the runtime's eye: view 0, views 1-3
  uint64_t hash = 0xcbf29ce484222325ull;
  double axisDeg = 0;
};

constexpr double kBase = 0.0655;
constexpr int kSettle = 130;  // frames until the culling line counts as precise, and more than that

Result Fly(const std::vector<edge_looks::Moment>& looks, const Flight& how) {
  ck::ResetRender();
  ck::Configure(1, true, true, 0, 0, false, 0, true, true, 0, 0, std::wstring(), false, 0x0C, ck::kOvlPathCpu);
  ck::g_userOff = false;
  ck::g_cullSeqLatched = ck::g_cullSeq.load();
  ck::g_cullDevEma = ck::g_cullDevMax = ck::g_cullLineEma = 0;
  ck::g_cullDevN = ck::g_cullLineN = 0;
  ck::g_lineBehind = 0;
  Result out;
  const int frames = static_cast<int>(looks.size());
  const Quat cant[2] = {edge_looks::Facing(3, 0), edge_looks::Facing(-3, 0)};
  std::vector<uint8_t> bytes(2048);  // no projection in it: the records are not told apart by their field of view
  const auto drawn = [&](int i, int eye) {
    const Quat head = edge_looks::FromFloats(looks[i].head);
    return (how.turned ? head * looks[i].turn : head) * cant[eye];
  };
  // Where the runtime has frame i's eye with the pupil shift's part in it, and where DCS draws from.
  const auto place = [&](int i, int e, double (&real)[3], double (&eye)[3]) {
    const Quat head = edge_looks::FromFloats(looks[i].head);
    const Dir x = edge_looks::Rotate(head, {1, 0, 0});
    const double side = (e ? 0.5 : -0.5) * kBase;
    Dir pupil{0, 0, 0};
    if (how.pupil) {  // the eye turned to something 0.7 m away
      const Dir g = edge_looks::Rotate(edge_looks::FromFloats(looks[i].gaze), {0, 0, -1});
      const Dir to{g.x * 0.7 - side, g.y * 0.7, g.z * 0.7};
      const double n = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
      pupil = edge_looks::Rotate(head, {0.0105 * to.x / n, 0.0105 * to.y / n, 0.0105 * (to.z / n + 1)});
    }
    const double at[3] = {1.25 + pupil.x, 0.8 + pupil.y, -0.6 + pupil.z}, dir[3] = {x.x, x.y, x.z};
    for (int k = 0; k < 3; ++k) {
      real[k] = at[k] + side * dir[k];
      eye[k] = static_cast<float>(at[k] + side * how.scale * dir[k]);
    }
  };
  uint32_t sent = 0;
  const auto send = [&](int i) {
    ck::Rec r;
    r.frame = ++sent;
    r.displayTime = i * edge_looks::Step;
    r.flags = ck::psh::boost_flags::enabled | ck::psh::boost_flags::applied;
    r.scale = static_cast<float>(how.scale);
    r.base = static_cast<float>(kBase);
    r.rendered = static_cast<float>(kBase * how.scale);
    if (how.lines) {
      const Dir l = edge_looks::Rotate(edge_looks::Inverse(drawn(i, 0)) * edge_looks::FromFloats(looks[i].head), {1, 0, 0});
      r.line[0] = float(l.x), r.line[1] = float(l.y), r.line[2] = float(l.z);
      double real[2][3], eye[2][3];
      for (int e = 0; e < 2; ++e) place(i, e, real[e], eye[e]);
      const Dir s = edge_looks::Rotate(edge_looks::Inverse(drawn(i, 0)), {eye[1][0] - eye[0][0], eye[1][1] - eye[0][1], eye[1][2] - eye[0][2]});
      const double n = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
      r.seen[0] = float(s.x / n), r.seen[1] = float(s.y / n), r.seen[2] = float(s.z / n);
    }
    ck::g_match.Push(r, ck::g_frame);
  };
  for (int i = 1; i + 1 < frames; ++i) {
    while (static_cast<int>(sent) < i + (how.arrival == 2 || (how.arrival == 1 && i % 5 == 2) ? 1 : 0)) send(static_cast<int>(sent) + 1);
    double eye[2][3], real[2][3];
    for (int e = 0; e < 2; ++e) place(i, e, real[e], eye[e]);
    const double d[3] = {eye[1][0] - eye[0][0], eye[1][1] - eye[0][1], eye[1][2] - eye[0][2]};
    if (how.measured) ck::NoteCullSep(ck::Norm3(d), d);
    ck::Frame& f = ck::g_f;
    for (int t = 0; t < 4; ++t) {
      ck::ViewFrame& vf = f.v[t];
      const Quat q = drawn(i, t & 1);
      const Dir rows[3] = {edge_looks::Rotate(q, {1, 0, 0}), edge_looks::Rotate(q, {0, 1, 0}), edge_looks::Rotate(q, {0, 0, -1})};
      for (int r = 0; r < 3; ++r) vf.R[r][0] = float(rows[r].x), vf.R[r][1] = float(rows[r].y), vf.R[r][2] = float(rows[r].z);
      for (int k = 0; k < 3; ++k) vf.C[k] = eye[t & 1][k];
      vf.haveOrig = true;
      if (t == 0) ck::LatchFrame(bytes.data());
      if (t == 1) ck::VerifyFrame();
      ck::ComputeDw(t);
      double miss = 0;
      for (int k = 0; k < 3; ++k) {
        const double at = eye[t & 1][k] + vf.dw[k] - real[t & 1][k];
        miss += at * at;
      }
      if (i > kSettle) out.off[t ? 1 : 0].push_back(std::sqrt(miss));
      for (size_t b = 0; b < sizeof(vf.dw); ++b) out.hash = (out.hash ^ reinterpret_cast<const uint8_t*>(vf.dw)[b]) * 0x100000001b3ull;
    }
    f = ck::Frame{};
    ++ck::g_frame;
  }
  out.axisDeg = ck::g_axis.Learned() ? ck::g_axis.AngleToRightDeg() : -1;
  ck::ResetRender();
  return out;
}

double Share(std::vector<double> v, double p) {
  std::sort(v.begin(), v.end());
  return v.empty() ? 1e9 : v[std::min(v.size() - 1, static_cast<size_t>(p * static_cast<double>(v.size())))];
}

// A recorded head instead of the made-up one: QV_EYELINE_LOOKS names a file of eight floats a frame, the head and its turn.
std::vector<edge_looks::Moment> Looks() {
  std::vector<edge_looks::Moment> looks = edge_looks::Looks();
  char name[MAX_PATH]{};
  FILE* f = nullptr;
  if (!GetEnvironmentVariableA("QV_EYELINE_LOOKS", name, MAX_PATH) || fopen_s(&f, name, "rb") || !f) return looks;
  const std::vector<edge_looks::Moment> madeUp = looks;
  looks.clear();
  float v[8];
  while (fread(v, sizeof(v), 1, f) == 1) {
    edge_looks::Moment m = madeUp[looks.size() % madeUp.size()];
    std::copy(v, v + 4, m.head);
    m.turn = edge_looks::FromFloats(v + 4);
    looks.push_back(m);
  }
  fclose(f);
  return looks;
}

void Run() {
  printf("-- cockpit_ipd: the eye line of \"Fast head-turn compensation\" --\n");
  const std::vector<edge_looks::Moment> looks = Looks();
  char text[260];
  const char* arrivals[] = {"in step", "one early now and then", "always one ahead"};
  for (const double scale : {1.25, 1.4})
    for (int arrival = 0; arrival < 3; ++arrival)
      for (const bool pupil : {false, true}) {
        Flight how;
        how.scale = scale, how.arrival = arrival, how.pupil = pupil;
        const Result r = Fly(looks, how);
        std::vector<double> all = r.off[0];
        all.insert(all.end(), r.off[1].begin(), r.off[1].end());
        const double most = Share(all, 0.999);
        snprintf(text, sizeof(text), "eye line L1: x%.2f, records %s%s: cockpit eyes within %.4f mm of the runtime's in 99.9 %% (0.05 allowed), %.4f at most",
                 scale, arrivals[arrival], pupil ? ", pupil shift on" : "", most * 1e3, Share(all, 1) * 1e3);
        Check(most <= 0.05e-3, text);
      }
  {
    Flight how;
    how.measured = false, how.arrival = 2;
    const uint64_t late0 = ck::g_st.lineLate;
    const Result r = Fly(looks, how);
    const auto wrong = [](const std::vector<double>& v) { return std::count_if(v.begin(), v.end(), [](double m) { return m > 0.05e-3; }); };
    snprintf(text, sizeof(text), "eye line L2: always one record ahead and nothing measured before the frame: noticed %llu time(s), views 1-3 off in %lld, view 0 in %lld of %zu frames",
             static_cast<unsigned long long>(ck::g_st.lineLate - late0), static_cast<long long>(wrong(r.off[1])), static_cast<long long>(wrong(r.off[0])), r.off[0].size());
    Check(ck::g_st.lineLate > late0 && ck::g_st.lineLate - late0 < 5 && wrong(r.off[1]) == 0 && wrong(r.off[0]) < 5, text);
  }
  {
    Flight how;
    how.lines = false;
    const Result learnt = Fly(looks, how);
    snprintf(text, sizeof(text), "eye line L3: with the learnt axis the turned views' cockpit is up to %.2f mm off, 90 %% within %.2f mm: the line is needed",
             Share(learnt.off[1], 1) * 1e3, Share(learnt.off[1], 0.9) * 1e3);
    Check(Share(learnt.off[1], 1) > 0.3e-3, text);
    how.lines = true;
    Check(Fly(looks, how).axisDeg < 0, "eye line L3: nothing is learnt from turned views");
  }
  {
    Flight how;
    how.turned = how.lines = false, how.arrival = 1;
    const Result r = Fly(looks, how);
    printf("     (without the option: %.4f mm at most, shifts %016llx)\n", Share(r.off[1], 1) * 1e3, static_cast<unsigned long long>(r.hash));
    Check(Share(r.off[1], 0.999) < 0.05e-3 && std::fabs(r.axisDeg - 3) < 0.05, "eye line L4: without the option the learnt axis serves, as before");
  }
}

}  // namespace eyelinetest
