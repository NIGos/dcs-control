// empty_items_count.exe <session folder of [RtMeasure] EmptyItemsCount>: one JSON object a line on stdout, judged by
// tools/live/readers/readout_emptyitems.py. Reads only. count.h has the proof and what it leaves out.
//   {"k":"chain",...}  one recording: what it holds, and per way of counting (see kWays) per pass the numbers of PassCount
//   {"k":"pairs",...}  the proof of one recording asked for another one (another time, another view), used only where a lever could
// --list <file>: writes the list for [RtMeasure] EmptyItemsSkip instead; --check <file>: asks these recordings whether it still holds. One line each.
//   {"k":"bad",...}    a recording that could not be read
#define NOMINMAX
#include <windows.h>
#include "count.h"
using namespace eitems;

struct Way {
  const char* name;
  Use u;
};
static Use U(bool around, bool list52, bool aux, bool ground) {
  Use u;
  u.around = around, u.list52 = list52, u.aux = aux, u.ground = ground;
  return u;
}

// The view's direction in degrees: the first side plane turns with it. 0 for a shadow cascade, whose planes follow the sun.
static double Yaw(const Cam& c) { return c.ortho ? 0 : std::atan2(c.planes[0][0], c.planes[0][2]) * 57.29577951; }

static std::string Per(const std::map<int, int>& m) {
  std::string s;
  for (const auto& e : m) s += (s.empty() ? "\"" : ",\"") + std::to_string(e.first) + "\":" + std::to_string(e.second);
  return "{" + s + "}";
}
int main(int argc, char** argv) {
  if (argc < 2) return fprintf(stderr, "usage: empty_items_count <folder>\n"), 2;
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  const Way ways[] = {{"proof", U(true, true, true, true)},          // what a lever could skip
                      {"upper", U(false, true, false, true)},        // the view's own blocks, no other producer: no proof, the most there could be
                      {"list_refused", U(true, false, true, true)},  // the CPU list's types count as never empty
                      {"no_ground", U(true, true, true, false)}};    // without the ground details: what their missing bound costs, no proof
  Session s;
  if (!s.Open(argv[1])) return fprintf(stderr, "no whole pool.bin in this folder\n"), 2;
  std::vector<std::unique_ptr<Chain>> ch;
  int unread = 0;
  WIN32_FIND_DATAA fd{};
  HANDLE h = FindFirstFileA((s.dir + "\\c*_*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
      auto c = std::make_unique<Chain>();
      const std::string why = Load(s, fd.cFileName, *c);
      if (why.empty()) ch.push_back(std::move(c));
      else ++unread, printf("{\"k\":\"bad\",\"name\":\"%s\",\"why\":\"%s\"}\n", fd.cFileName, why.c_str());
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  if (argc == 4 && !strcmp(argv[2], "--list")) {
    Made m;
    const std::string why = MakeList(s, ch, m);
    const auto proven = std::count_if(m.places.begin(), m.places.end(), [](const eilist::Place& p) { return p.proven != 0; });
    std::map<int, int> per;
    for (const auto& c : ch) ++per[c->chain];
    printf("{\"k\":\"list\",\"chains\":%zu,\"per\":%s,\"places\":%zu,\"proven\":%lld,\"cams\":%zu,\"types\":%zu,\"harmless\":%lld,\"watch\":%u,\"bad\":%d,\"why\":\"%s\"}\n", ch.size(), Per(per).c_str(),
           m.places.size(), static_cast<long long>(proven), m.cams.size(), m.harmless.size(), static_cast<long long>(std::count(m.harmless.begin(), m.harmless.end(), 1)), m.gen, unread, why.c_str());
    if (!why.empty()) return 1;
    const std::vector<uint32_t> w = eilist::Write(m.gen, m.places, m.cams, m.harmless, m.roles, m.tab);
    FILE* f = nullptr;
    if (fopen_s(&f, argv[3], "wb") || !f) return 2;
    const bool ok = fwrite(w.data(), 4, w.size(), f) == w.size();
    return fclose(f) || !ok ? 2 : 0;
  }
  if (argc == 4 && !strcmp(argv[2], "--check")) {
    std::vector<uint8_t> b;
    eilist::List l;
    const char* why = ReadBin(argv[3], b) ? eilist::Read(Words(b), l) : "cannot be read";
    const ListCheck o = why ? ListCheck{} : CheckList(s, ch, l);
    printf("{\"k\":\"check\",\"chains\":%llu,\"draws\":%llu,\"unproven\":%llu,\"wrong\":%llu,\"unknown\":%llu,\"other_bucket\":%llu,\"per\":%s,\"usable\":%s,\"refused_unproven\":%llu,\"refused_wrong\":%llu,\"bad\":%d,\"why\":\"%s\"}\n", static_cast<unsigned long long>(o.chains),
           static_cast<unsigned long long>(o.draws), static_cast<unsigned long long>(o.unproven), static_cast<unsigned long long>(o.wrong), static_cast<unsigned long long>(o.unknown),
           static_cast<unsigned long long>(o.otherBucket), Per(o.per).c_str(), Per(o.perUsable).c_str(), static_cast<unsigned long long>(o.refusedUnproven),
           static_cast<unsigned long long>(o.refusedWrong), unread + static_cast<int>(o.bad), why ? why : "");
    return why ? 1 : 0;
  }
  std::vector<uint8_t> nd;  // captures that drew nothing, by place in the frame
  if (ReadBin(s.dir + "\\nodraws.bin", nd)) {
    const std::vector<uint32_t> w = Words(nd);
    printf("{\"k\":\"nodraws\",\"chains\":{");
    bool c1 = false;
    for (size_t i = 0; i < w.size(); ++i)
      if (w[i]) printf("%s\"%zu\":%u", c1 ? "," : "", i, w[i]), c1 = true;
    printf("}}\n");
  }
  std::vector<Result> blocks(ch.size());  // the proof's part that comes from the blocks, for the pairs
  for (size_t i = 0; i < ch.size(); ++i) {
    const Chain& c = *ch[i];
    printf("{\"k\":\"chain\",\"name\":\"%s\",\"chain\":%d,\"chains\":%lld,\"day_ms\":%lld,\"layout\":%d,\"foreign\":%lld,\"near\":%lld,\"near_all\":%lld,"
           "\"factor\":%.6f,\"ortho\":%d,\"yaw\":%.1f,\"aux52\":%d,\"aux32\":%d,\"aux_other\":%d,\"ways\":{",
           c.name.c_str(), c.chain, c.num("chains"), c.num("day_ms"), c.layout, c.num("foreign"), c.num("near"), c.num("near_all"), c.cam.factor, c.cam.ortho,
           Yaw(c.cam),
           static_cast<int>(std::count_if(c.aux.begin(), c.aux.end(), [](const Aux& a) { return a.stride == 52; })),
           static_cast<int>(std::count_if(c.aux.begin(), c.aux.end(), [](const Aux& a) { return a.stride == 32; })),
           static_cast<int>(std::count_if(c.aux.begin(), c.aux.end(), [](const Aux& a) { return a.stride != 52 && a.stride != 32; })));
    uint32_t badCount = 0;
    for (size_t w = 0; w < std::size(ways); ++w) {
      const Count o = CountOf(c, Prove(s, c, ways[w].u));
      badCount = o.badCount;
      printf("%s\"%s\":{\"all\":%d,\"pass\":[", w ? "," : "", ways[w].name, o.all ? 1 : 0);
      for (int p = 0; p < kPasses; ++p) {
        const PassCount& q = o.p[p];
        printf("%s[%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu]", p ? "," : "", q.draws, q.emptyDraws, q.provenDraws, q.items, q.emptyItems, q.provenItems,
               q.wrong, q.wrongAux, q.wrongChild, q.full, static_cast<unsigned long long>(q.emptyTicks), static_cast<unsigned long long>(q.provenTicks));
      }
      printf("]}");
    }
    printf("},\"bad_count\":%u}\n", badCount);
    Tables t;
    const Block* t8 = nullptr;
    size_t n8 = 0;
    if (s.TabsOf(c, t, t8, n8)) FromBlocks(s, c, t, t8, n8, ways[0].u, blocks[i]);
    else blocks[i].all = true;
  }
  std::map<std::string, uint64_t> no;
  uint64_t pairs = 0, used = 0, turned = 0, turnedFull = 0, proven = 0, full = 0, wrong = 0;
  std::string first;
  for (size_t i = 0; i < ch.size(); ++i)
    for (size_t j = 0; j < ch.size(); ++j) {
      if (i == j) continue;
      ++pairs;
      const char* why = blocks[i].all || ch[j]->num("foreign") ? "no proof" : Usable(s, *ch[i], *ch[j], ways[0].u.move);
      if (*why) {
        ++no[why];
        continue;
      }
      Tables t;
      const Block* t8 = nullptr;
      size_t n8 = 0;
      if (!s.TabsOf(*ch[j], t, t8, n8)) continue;
      Result r = blocks[i], a;
      FromAux(*ch[j], ch[j]->cam, t, ways[0].u, a);  // the other producers' inputs are tested as they are uploaded
      Join(r, a);
      if (!r.all) CloseChildren(t, r);
      const Count o = CountOf(*ch[j], r);
      ++used;
      uint32_t said = 0;
      for (const PassCount& q : o.p) said += q.provenDraws;
      const bool turn = said && std::abs(std::remainder(Yaw(ch[i]->cam) - Yaw(ch[j]->cam), 360.0)) >= 10;  // another view direction
      turned += turn;
      for (const PassCount& q : o.p) turnedFull += turn ? q.full : 0;
      for (const PassCount& q : o.p) proven += q.provenDraws, full += q.full, wrong += q.wrong;
      for (const PassCount& q : o.p)
        if (q.wrong && first.empty()) first = ch[i]->name + " for " + ch[j]->name;
    }
  printf("{\"k\":\"pairs\",\"pairs\":%llu,\"used\":%llu,\"turned\":%llu,\"turned_full\":%llu,\"proven\":%llu,\"full\":%llu,\"wrong\":%llu,\"first\":\"%s\",\"no\":{", static_cast<unsigned long long>(pairs),
         static_cast<unsigned long long>(used), static_cast<unsigned long long>(turned), static_cast<unsigned long long>(turnedFull), static_cast<unsigned long long>(proven), static_cast<unsigned long long>(full), static_cast<unsigned long long>(wrong),
         first.c_str());
  bool c0 = false;
  for (const auto& e : no) printf("%s\"%s\":%llu", c0 ? "," : "", e.first.c_str(), static_cast<unsigned long long>(e.second)), c0 = true;
  printf("}}\n");
  return 0;
}
