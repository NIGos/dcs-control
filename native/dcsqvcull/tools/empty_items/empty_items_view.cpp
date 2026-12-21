// EmptyItemsView.exe <session folder> [...]: the offline count of notes/empty-items-view.md. Reads only; one JSON object a line on stdout.
// The lever's own list (empty_item_proof.h MakeList, 250 m, with its view part) held against each recorded chain's own frustum:
//   {"k":"view",...}  items a frame by pass: all, empty, proven by distance, and left out besides by the view; wrong = a draw with a count called hidden.
//                     again: the masks made from the first recording alone, asked of the others (another direction); us: Touched and the masks of a chain
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include "count.h"
using namespace eitems;

namespace {
double Ms(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
}  // namespace
int main(int argc, char** argv) {
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  for (int a = 1; a < argc; ++a) {
    Session s;
    if (!s.Open(argv[a])) continue;
    std::vector<std::unique_ptr<Chain>> ch;
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA((s.dir + "\\c*_*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      auto c = std::make_unique<Chain>();
      if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Load(s, fd.cFileName, *c).empty()) ch.push_back(std::move(c));
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    const std::string name = std::string(argv[a]).substr(std::string(argv[a]).find_last_of("\\/") + 1);
    std::map<int, int> per;
    for (const auto& c : ch) ++per[c->chain];
    Made m;
    auto t0 = std::chrono::steady_clock::now();
    const std::string why = MakeList(s, ch, m, 250);
    const double msList = Ms(t0);
    t0 = std::chrono::steady_clock::now();
    if (why.empty()) MakeView(s, ch, m);
    const double msView = Ms(t0);
    eilist::List l;
    if (!why.empty() || ListOf(m, l)) {
      printf("{\"k\":\"bad\",\"session\":\"%s\",\"why\":\"%s\"}\n", name.c_str(), why.c_str());
      continue;
    }
    double items[kPasses] = {}, empty[kPasses] = {}, far1[kPasses] = {}, hid[kPasses] = {}, us = 0, chain[16] = {};
    uint64_t wrong = 0, judged = 0;
    int n = 0;
    volatile uint64_t sink = 0;
    for (const auto& c : ch) {
      eiview::Mask see;
      std::vector<uint8_t> out(l.view.places.size());
      if (!c->cam.ortho && l.view.On()) {
        t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < 20; ++r) {
          eiview::Touched(c->cam.planes, c->cam.lodZero, see);
          for (size_t i = 0; i < out.size(); ++i) out[i] = !l.view.mask[i].Meets(see);
          sink = sink + see.w[r % eiview::kWords];
        }
        us += Ms(t0) * 1000 / 20, ++n;
      }
      const double w = 1.0 / per[c->chain];
      auto hidden = [&](uint32_t off) {
        const uint32_t i = l.view.At(off / 4);
        return i && out[i - 1];
      };
      for (const Draw& d : c->draws) judged += d.pass < kPasses && hidden(d.off), wrong += d.count && hidden(d.off);
      for (const Item& it : c->items) {
        if (!it.n || static_cast<size_t>(it.draw0) + it.n > c->draws.size() || c->draws[it.draw0].pass >= kPasses) continue;
        const uint32_t p = c->draws[it.draw0].pass;
        bool e = true, f = true, v = true;
        for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k) {
          const Draw& d = c->draws[k];
          e = e && !d.count, f = f && l.Proven(d.off / 4), v = v && (l.Proven(d.off / 4) || hidden(d.off));
        }
        items[p] += w, empty[p] += e * w, far1[p] += f * w, hid[p] += (v && !f) * w;
        if (c->chain < 16) chain[c->chain] += (v && !f) * w;
      }
    }
    auto P = [](const double* p) {
      double sum = 0;
      std::string o;
      for (int i = 0; i < kPasses; ++i) sum += p[i], o += std::to_string(static_cast<int>(p[i] + 0.5)) + ",";
      return "[" + o + std::to_string(static_cast<int>(sum + 0.5)) + "]";
    };
    printf("{\"k\":\"view\",\"session\":\"%s\",\"items\":%s,\"empty\":%s,\"distance\":%s,\"view\":%s,\"chains5to8\":[%.0f,%.0f,%.0f,%.0f],\"judged\":%llu,\"wrong\":%llu,\"places\":%zu,\"cams\":%zu,\"sunLen\":%.2f,\"us\":%.1f,\"list_ms\":%.0f,\"view_ms\":%.0f,\"no\":\"%s\"}\n",
           name.c_str(), P(items).c_str(), P(empty).c_str(), P(far1).c_str(), P(hid).c_str(), chain[5], chain[6], chain[7], chain[8], static_cast<unsigned long long>(judged), static_cast<unsigned long long>(wrong), l.view.places.size(),
           l.view.cams.size(), l.view.sunLen, n ? us / n : 0, msList, msView, m.noView.c_str());
    fflush(stdout);
  }
  return 0;
}
