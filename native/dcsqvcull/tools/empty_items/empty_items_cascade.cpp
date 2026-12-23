// EmptyItemsCascade.exe <session folder> [...]: the offline count of notes/empty-items-cascade.md. Reads only; one JSON object a line on stdout.
// The lever's own list (empty_item_proof.h MakeList, 250 m, with its view and cascade parts) held against each recorded chain's own planes:
//   {"k":"cascade",...}  items a frame by pass: all, empty, proven by distance, left out besides by the view, and by the cascade part; wrong = a draw with a count called hidden.
//                        ahead: the same cascade items of a list along 1,000 m of way; us: boxes and buckets of one chain; cells_ms: what the part adds to making the list
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include "count.h"
using namespace eitems;

namespace {
double Ms(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
struct Sum {
  double items[kPasses] = {}, empty[kPasses] = {}, far1[kPasses] = {}, view[kPasses] = {}, casc[kPasses] = {}, chain[16] = {}, us = 0;
  uint64_t wrong = 0, judged = 0;
  int n = 0, off = 0;
};
Sum CountIt(const std::vector<std::unique_ptr<Chain>>& ch, const eilist::List& l) {
  Sum o;
  std::map<int, int> per;
  for (const auto& c : ch) ++per[c->chain];
  volatile uint64_t sink = 0;
  for (const auto& c : ch) {
    std::vector<uint8_t> out;
    const bool ortho = c->cam.ortho != 0;
    int tier = 0;
    if (ortho && l.cells.On()) {
      if (eicell::Holds(l.cells, c->cam, &tier)) ++o.off;
      else {
        eicell::Set see;
        out.resize(l.cells.buckets.size());
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < 20; ++r) {
          eicell::Seen(l.cells, c->cam, see);
          for (size_t i = 0; i < out.size(); ++i) out[i] = eicell::Hides(l.cells, tier, i, see);
          sink = sink + out[static_cast<size_t>(r) % out.size()];
        }
        o.us += Ms(t0) * 1000 / 20, ++o.n;
      }
    } else if (!ortho && l.view.On() && !eiview::Holds(l.view, c->cam)) {
      eiview::Mask see;
      eiview::Touched(c->cam.planes, c->cam.lodZero, see);
      out.resize(l.view.places.size());
      for (size_t i = 0; i < out.size(); ++i) out[i] = !l.view.mask[i].Meets(see);
    }
    const auto hidden = [&](uint32_t off) {
      const uint32_t i = out.empty() ? 0 : ortho ? l.cells.At(off / 4) : l.view.At(off / 4);
      return i && out[i - 1];
    };
    const double w = 1.0 / per[c->chain];
    for (const Draw& d : c->draws) o.judged += d.pass < kPasses && hidden(d.off), o.wrong += d.count && hidden(d.off);
    for (const Item& it : c->items) {
      if (!it.n || static_cast<size_t>(it.draw0) + it.n > c->draws.size() || c->draws[it.draw0].pass >= kPasses) continue;
      const uint32_t p = c->draws[it.draw0].pass;
      bool e = true, f = true, v = true;
      for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) {
        const Draw& d = c->draws[k];
        e = e && !d.count, f = f && l.Proven(d.off / 4), v = v && (l.Proven(d.off / 4) || hidden(d.off));
      }
      o.items[p] += w, o.empty[p] += e * w, o.far1[p] += f * w, (ortho ? o.casc : o.view)[p] += (v && !f) * w;
      if (ortho && c->chain >= 0 && c->chain < 16) o.chain[c->chain] += (v && !f) * w;
    }
  }
  return o;
}
std::string P(const double* p) {
  double sum = 0;
  std::string o;
  for (int i = 0; i < kPasses; ++i) sum += p[i], o += std::to_string(static_cast<int>(p[i] + 0.5)) + ",";
  return "[" + o + std::to_string(static_cast<int>(sum + 0.5)) + "]";
}
}  // namespace
int main(int argc, char** argv) {
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  for (int a = 1; a < argc; ++a) {
    Session s;
    const std::string arg = argv[a], name = arg.substr(arg.find_last_of("\\/") + 1);
    if (!s.Open(arg)) {
      printf("{\"k\":\"bad\",\"session\":\"%s\",\"why\":\"no pool\"}\n", name.c_str());
      continue;
    }
    std::vector<std::unique_ptr<Chain>> ch;
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA((s.dir + "\\c*_*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      auto c = std::make_unique<Chain>();
      if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Load(s, fd.cFileName, *c).empty()) ch.push_back(std::move(c));
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    Made m;
    auto t0 = std::chrono::steady_clock::now();
    std::string why = MakeList(s, ch, m, 250, nullptr, true);
    const double msList = Ms(t0);
    t0 = std::chrono::steady_clock::now();
    if (why.empty()) MakeCells(s, ch, m);
    const double msCells = Ms(t0);
    eilist::List l;
    if (const char* w = why.empty() ? ListOf(m, l) : nullptr) why = w;
    if (!why.empty()) {
      printf("{\"k\":\"bad\",\"session\":\"%s\",\"why\":\"%s\"}\n", name.c_str(), why.c_str());
      continue;
    }
    const Sum o = CountIt(ch, l);
    // a list for the way ahead, from the first recording's place
    Path path;
    memcpy(path.origin, ch[0]->cam.origin, 12), memcpy(path.lodZero, ch[0]->cam.lodZero, 12);
    path.seg[0] = 1000, path.tiers = {25, 50, 100, 250, 500, 1000};
    Made mp;
    eilist::List lp;
    t0 = std::chrono::steady_clock::now();
    const std::string whyP = MakeList(s, ch, mp, 250, &path, false, nullptr, true);
    const double msPath = Ms(t0);
    const Sum p = whyP.empty() && !ListOf(mp, lp) ? CountIt(ch, lp) : Sum{};
    size_t bits = 0;
    for (const auto& b : l.cells.bits) bits += b.size();
    printf("{\"k\":\"cascade\",\"session\":\"%s\",\"recordings\":%zu,\"items\":%s,\"empty\":%s,\"distance\":%s,\"view\":%s,\"cascade\":%s,\"chains\":[%.0f,%.0f,%.0f,%.0f,%.0f,%.0f],\"judged\":%llu,\"wrong\":%llu,\"asked\":%d,\"not_asked\":%d,"
           "\"places\":%zu,\"buckets\":%zu,\"boxes\":%zu,\"words\":%zu,\"cams\":%zu,\"us\":%.1f,\"list_ms\":%.0f,\"cells_ms\":%.0f,\"none\":\"%s\",\"ahead\":%s,\"ahead_distance\":%s,\"ahead_wrong\":%llu,\"ahead_ms\":%.0f,\"ahead_none\":\"%s\"}\n",
           name.c_str(), ch.size(), P(o.items).c_str(), P(o.empty).c_str(), P(o.far1).c_str(), P(o.view).c_str(), P(o.casc).c_str(), o.chain[0], o.chain[1], o.chain[2], o.chain[3], o.chain[4], o.chain[5], static_cast<unsigned long long>(o.judged),
           static_cast<unsigned long long>(o.wrong), o.n, o.off, l.cells.places, l.cells.buckets.size(), l.cells.cell.size(), bits, l.cells.cams.size(), o.n ? o.us / o.n : 0, msList, msCells, m.noCells.c_str(), P(p.casc).c_str(), P(p.far1).c_str(),
           static_cast<unsigned long long>(p.wrong), msPath, whyP.empty() ? mp.noCells.c_str() : whyP.c_str());
    fflush(stdout);
  }
  return 0;
}
