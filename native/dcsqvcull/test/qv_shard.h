// Shards: a part of the suite (part_<name>.cpp, one program each) split over processes that ctest runs side by side
// (CMakeLists.txt, DcsQvCullTests_<part>). Every block of the part's Groups() is a group (QvGroup). The shard comes from the command line (--shard
// <spec>, how ctest names it), else from QV_SHARD in the environment (by hand: it never changes what a ctest entry runs):
//   (none) or all  every group, in Groups()' order;
//   k/n            the groups without a wall-clock verdict that the balance below puts in shard k of n;
//   gpu            only the groups marked kGpu: they open a device on the real GPU, without a wall-clock verdict. One
//                  process at a time (ctest RESOURCE_LOCK gpu; gpu_lock.h across worktrees), beside the shards. A
//                  hardware device opened in a k/n shard is refused and fails the run (qv_test.h gpuguard);
//   sources        only the groups marked kSources: long shader compiles, then for a moment a device on the real GPU that
//                  creates the results. It runs beside everything, the gpu process too: it takes the machine's GPU lock
//                  for that moment only (gpuguard::Done gives it back);
//   timing         only the groups marked kTiming (wall-clock verdicts, the real GPU's timestamps or completion):
//                  they keep the machine to themselves (ctest label alone, run after the shards);
//   only:<name>    that one group (by hand; a group that needs another one's state: not with this).
// A process runs its groups in Groups()' order; the statements between groups (the suite's setup) run in every process.
// Every group belongs to exactly one shard of a split: k/n for k = 1..n plus gpu, sources and timing is the whole part.
// QV_GROUP_TIMES=1 prints each group's wall time (the costs below were measured that way); a split prints it always.
// The switches that run a part of the suite and return (QV_*_ONLY, QV_*_PERF ...; Subset() below) are for runs by hand:
// with --shard on the command line they fail the run, and a run they shorten says so in its last lines, never
// "N of M groups ran". Each belongs to one part (its Switches()); another part refuses it and runs nothing (qv_main.h).
namespace qvshard {
enum Kind { kAny = 0, kTiming = 1, kGpu = 2, kSources = 3 };
struct Cost {
  const char* name;
  int ms;
};
// Wall time per group in ms: each part's own table (part_<name>.cpp), from two split runs of 2026-12-25 (the "(group ...)"
// lines in ctest's LastTest.log). Only the balance reads it: a group missing there (a new one) is placed by its name's
// hash, so a long new group belongs there. The timing and gpu groups are not in it (each kind has its own process).
const Cost* g_costs = nullptr;
int g_nCosts = 0;
int g_k = 0, g_n = 0;  // 0 / 0: no split
bool g_timingOnly = false, g_gpuOnly = false, g_sourcesOnly = false, g_times = false, g_bad = false;
bool g_list = false;      // --list
bool g_explicit = false;  // --shard on the command line
std::string g_spec = "all", g_only, g_subset;
int g_ran = 0, g_total = 0;
const char* g_cur = nullptr;
LARGE_INTEGER g_t0 = {};
std::vector<std::string> g_seen;
std::vector<int> g_shardOfCost;  // per g_costs entry: its shard (1..n)

uint64_t NameHash(const char* s) {
  uint64_t h = 1469598103934665603ull;
  for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 1099511628211ull;
  return h;
}
// The first variable in the environment that makes main() run a part of the suite and return, or "". addOns: also those that
// only change what one group does.
std::string Subset(bool addOns = true) {
  static const char* const kOthers[] = {"QV_SF_STRESS", "QV_DEFREC_BENCH", "QV_RESOLVE_REPORT", "QV_TCULL_GPU", "QV_TCULL_REAL", "QV_EIF_BENCH", "QV_DLSS_INJECT_CAND"};
  static const char* const kAddOns[] = {"QV_MASK_HANDLES_PERF", "QV_VBSP_FAST_PERF"};
  std::string found;
  wchar_t* all = GetEnvironmentStringsW();
  for (const wchar_t* p = all; p && *p && found.empty(); p += wcslen(p) + 1) {
    const wchar_t* eq = wcschr(p + 1, L'=');
    if (!eq) continue;
    std::string name;
    for (const wchar_t* ch = p; ch < eq; ++ch) name += *ch < 128 ? static_cast<char>(toupper(static_cast<int>(*ch))) : '?';  // any case names it
    auto ends = [&](const char* tail) { return name.size() > strlen(tail) && name.compare(name.size() - strlen(tail), std::string::npos, tail) == 0; };
    if (name.compare(0, 3, "QV_") == 0 && (ends("_ONLY") || ends("_PERF"))) found = name;
    for (const char* o : kOthers)
      if (name == o) found = name;
    for (const char* o : kAddOns)
      if (!addOns && name == o) found.clear();
  }
  if (all) FreeEnvironmentStringsW(all);
  return found;
}
// Longest processing time first: the costliest group to the least loaded shard (ties: the lower shard), the same in
// every process of the split.
void Balance() {
  const int n = g_nCosts;
  auto cost = [](int i) { return g_costs[i].ms; };
  std::vector<int> order(n);
  for (int i = 0; i < n; ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cost(a) > cost(b); });
  std::vector<int64_t> load(g_n, 0);
  g_shardOfCost.assign(n, 0);
  for (int i : order) {
    int best = 0;
    for (int s = 1; s < g_n; ++s)
      if (load[s] < load[best]) best = s;
    load[best] += cost(i);
    g_shardOfCost[i] = best + 1;
  }
}
int ShardOf(const char* name) {
  const int n = g_nCosts;
  for (int i = 0; i < n; ++i)
    if (strcmp(g_costs[i].name, name) == 0) return g_shardOfCost[i];
  return static_cast<int>(NameHash(name) % static_cast<uint64_t>(g_n)) + 1;
}
void Init(int argc, char** argv) {
  g_times = getenv("QV_GROUP_TIMES") != nullptr;
  const char* spec = nullptr;
  for (int i = 1; !spec && i < argc; ++i)
    if (strcmp(argv[i], "--shard") == 0) spec = i + 1 < argc ? argv[i + 1] : "(missing)";
  g_explicit = spec != nullptr;
  const char* env = getenv("QV_SHARD");
  if (!spec) spec = env;
  else if (env && *env && strcmp(env, spec) != 0) printf("     (QV_SHARD=%s ignored: --shard %s is on the command line)\n", env, spec);
  // Set but empty (--shard ""): an empty name is no shard, never the whole suite.
  if (g_explicit && !*spec) spec = "(empty)";
  g_subset = Subset();
  if (g_explicit && !g_subset.empty()) {
    printf("FAIL shard: %s is set: it replaces the groups of --shard %s by a part of the suite. Remove it from the environment\n", g_subset.c_str(), spec);
    ++g_fail;
    g_bad = true;
    return;
  }
  if (!spec || !*spec || strcmp(spec, "all") == 0) return;
  g_spec = spec;
  g_times = true;
  if (strcmp(spec, "timing") == 0) {
    g_timingOnly = true;
  } else if (strcmp(spec, "gpu") == 0) {
    g_gpuOnly = true;
  } else if (strcmp(spec, "sources") == 0) {
    g_sourcesOnly = true;
  } else if (strncmp(spec, "only:", 5) == 0) {
    g_only = spec + 5;
  } else if (sscanf_s(spec, "%d/%d", &g_k, &g_n) != 2 || g_n < 1 || g_k < 1 || g_k > g_n) {
    printf("FAIL shard: QV_SHARD / --shard '%s' is not all, timing, gpu, sources, only:<name> or k/n with 1 <= k <= n: no group runs\n", spec);
    ++g_fail;
    g_bad = true;
    g_k = g_n = 0;
    return;
  } else {
    Balance();
  }
  printf("     (shard %s)\n", spec);
}
// The running group's wall time (QV_GROUP_TIMES=1 or a split).
void Finish() {
  if (!g_cur) return;
  LARGE_INTEGER t1, f;
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  if (g_times) printf("     (group %s: %.0f ms)\n", g_cur, double(t1.QuadPart - g_t0.QuadPart) * 1000.0 / double(f.QuadPart));
  g_cur = nullptr;
}
// with: the group whose process this one needs (state that group leaves behind): the same shard, run after it.
bool Group(const char* name, Kind kind, const char* with = nullptr) {
  if (g_list) {  // --list: the part's groups, nothing runs (groups.cmake compares them with groups.txt)
    static const char* const kKinds[] = {"any", "timing", "gpu", "sources"};
    printf("group\t%s\t%s\n", kKinds[kind], name);
    return false;
  }
  Finish();
  ++g_total;
  for (const std::string& s : g_seen)
    if (s == name) {
      printf("FAIL shard: group name '%s' used twice (each group needs its own name)\n", name);
      ++g_fail;
    }
  g_seen.push_back(name);
  bool run = true;
  if (g_bad) run = false;
  else if (!g_only.empty()) run = ("," + g_only + ",").find(std::string(",") + name + ",") != std::string::npos;  // only:a,b: together in one process
  else if (g_timingOnly) run = kind == kTiming;
  else if (g_gpuOnly) run = kind == kGpu;
  else if (g_sourcesOnly) run = kind == kSources;
  else if (g_n) run = kind == kAny && ShardOf(with ? with : name) == g_k;
  if (!run) return false;
  ++g_ran;
  g_cur = name;
  QueryPerformanceCounter(&g_t0);
  return true;
}
void Report() {
  Finish();
  if (!g_only.empty() && !g_ran) printf("FAIL shard: no group is named '%s'\n", g_only.c_str()), ++g_fail;
  // Every name of the cost table is a group of this part: a renamed group never falls off it unnoticed.
  auto named = [](const char* n) { return std::find(g_seen.begin(), g_seen.end(), n) != g_seen.end(); };
  for (int i = 0; i < g_nCosts; ++i)
    if (!named(g_costs[i].name)) printf("FAIL shard: kCosts names no group: '%s'\n", g_costs[i].name), ++g_fail;
  if (g_spec != "all") printf("shard %s: %d of %d groups ran", g_spec.c_str(), g_ran, g_total);
  else printf("%d of %d groups ran", g_ran, g_total);
  printf("\n");
}
}  // namespace qvshard
#define QvGroup(name) qvshard::Group(name, qvshard::kAny)
#define QvTimingGroup(name) qvshard::Group(name, qvshard::kTiming)
#define QvGroupWith(name, with) qvshard::Group(name, qvshard::kAny, with)
#define QvGpuGroup(name) qvshard::Group(name, qvshard::kGpu)
#define QvSourcesGroup(name) qvshard::Group(name, qvshard::kSources)
