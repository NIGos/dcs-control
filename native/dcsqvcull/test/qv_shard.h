// Shards: the suite split over processes that ctest runs side by side (CMakeLists.txt, DcsQvCullTests_s<k>).
// Every block of main() after the *_ONLY switches is a group (QvGroup). The shard comes from QV_SHARD in the environment,
// else from the command line (--shard <spec>, how ctest names it):
//   (none) or all  every group, in main()'s order (the suite as it always ran);
//   k/n            the groups without a wall-clock verdict that the balance below puts in shard k of n;
//   gpu            only the groups marked kGpu: they open a device on the real GPU, without a wall-clock verdict. One
//                  process at a time (ctest RESOURCE_LOCK gpu; gpu_lock.h across worktrees), beside the shards. A
//                  hardware device opened in a k/n shard is refused and fails the run (test_main.cpp gpuguard);
//   timing         only the groups marked kTiming (wall-clock verdicts, the real GPU's timestamps or completion):
//                  they keep the machine to themselves (ctest label alone, run after the shards);
//   only:<name>    that one group (by hand; a group that needs another one's state: not with this).
// A process runs its groups in main()'s order; the statements between groups (the suite's setup) run in every process.
// Every group belongs to exactly one shard of a split: k/n for k = 1..n plus gpu plus timing is the whole suite.
// QV_GROUP_TIMES=1 prints each group's wall time (the costs below were measured that way); a split prints it always.
// The *_ONLY switches return before the first group: with one of them set the shard is ignored.
namespace qvshard {
enum Kind { kAny = 0, kTiming = 1, kGpu = 2 };
struct Cost {
  const char* name;
  int ms;
};
// Wall time per group in ms (QV_GROUP_TIMES=1, the whole suite in one process, 2026-12-14). Only the balance reads it:
// a group missing here (a new one) is placed by its name's hash. "sitest 1" / "sitest 2": the unsplit group's 146 s
// shared by the compile times it prints. The timing and gpu groups are not here (each kind has its own process).
const Cost kCosts[] = {
    {"lptest", 611}, {"fnvtest", 0}, {"iktest", 288}, {"scdtest", 10}, {"r142test", 21}, {"frustum", 0},
    {"frame heap", 52}, {"allocator slabs", 15}, {"shadow caster", 29}, {"saccade", 0}, {"scene dll", 0},
    {"shadow tex pure", 7}, {"gbbtest build", 11}, {"shadow tex ngmodel", 0},
    {"sitest 1", 70000}, {"sttest", 8184}, {"sbtest", 3}, {"putest", 33},
    {"dutest", 85}, {"gbbtest", 10}, {"ctxguardtest", 485},
    {"wmtest", 0},
    {"d2933test", 41}, {"rstest", 1000}, {"rs1test", 357}, {"rs2test", 568}, {"s3test", 64}, {"rs45test", 130},
    {"rw1btest", 134}, {"rw2test", 187}, {"rwmtest", 425}, {"rs6test", 578}, {"rs7test", 1225}, {"rreport", 34},
    {"frctest", 0}, {"fstest", 0}, {"fxstest", 51}, {"swtest", 8},
    {"plodtest", 3}, {"rbtest", 3360}, {"govtest", 549}, {"extest", 52}, {"fdtest", 650}, {"sctest", 96},
    {"fartest", 614}, {"tvtest", 1279}, {"mask65test", 6715}, {"cktest::r128t", 1547},
    {"potest", 99}, {"cctest", 26}, {"cftest", 1313}, {"cdtest", 4}, {"shfasttest", 595}, {"asubtest", 1851},
    {"nttest", 1}, {"cgtest", 0}, {"r122test", 60}, {"r130test", 3}, {"r132test", 13}, {"dlsspartstest", 0},
    {"dlssbench", 4475}, {"drqtest", 128}, {"dlsscosttest", 123}, {"dlsslifetest", 2426}, {"dlssval", 2740},
    {"rtlean", 348}, {"srt2test", 361}, {"treestest", 1}, {"ipdsparsetest", 0}, {"diagtest", 148}, {"fbtest", 0},
    {"contracttest", 1107}, {"dlssperf", 13822}, {"r133test", 28}, {"peptest", 86}, {"shelvedtest", 4},
    {"vfxtest", 2002}, {"tptest", 480}, {"ftltest", 227}, {"r59stop", 0}, {"r59map", 129}, {"r59helmet", 0},
    {"r59tls", 0}, {"r59xr", 217}, {"r59pflog", 2}, {"r62dev", 6}, {"r62log", 0}, {"r62gbl", 0}, {"r62fx", 20},
    {"r62nt", 0}, {"r63scene", 0}, {"r63sr", 0}, {"r63tick", 0}, {"r63big", 4}, {"r63lua", 33}, {"r63env", 0},
    {"r77", 8375}, {"r79", 0}, {"agltest", 0}, {"r83", 1979}, {"r10xr", 11}, {"regress07test", 4}, {"r94", 38},
    {"r95test", 15548}, {"r101test", 5660}, {"r64test", 0}, {"r144test", 20}, {"mktest", 0}, {"bsgate", 0},
    {"pctest", 111}, {"gatest", 0}, {"gaptest", 14}, {"estest", 302}, {"vbsptest", 80},
    {"vbpintest", 6}, {"vbpinhw", 0}, {"eskiptest", 75}, {"eskiplivetest", 5}, {"sx2test", 697}, {"bbpktest", 444},
    {"bbflattest", 238}, {"eotest", 7262}, {"shcattest", 5}, {"rtmtest", 9}, {"invtest", 429}, {"suite", 6659},
};
int g_k = 0, g_n = 0;  // 0 / 0: no split
bool g_timingOnly = false, g_gpuOnly = false, g_times = false, g_bad = false;
std::string g_spec = "all", g_only;
int g_ran = 0, g_total = 0;
const char* g_cur = nullptr;
LARGE_INTEGER g_t0 = {};
std::vector<std::string> g_seen;
std::vector<int> g_shardOfCost;  // per kCosts entry: its shard (1..n)

uint64_t NameHash(const char* s) {
  uint64_t h = 1469598103934665603ull;
  for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 1099511628211ull;
  return h;
}
// Longest processing time first: the costliest group to the least loaded shard (ties: the lower shard), the same in
// every process of the split.
void Balance() {
  const int n = static_cast<int>(sizeof(kCosts) / sizeof(kCosts[0]));
  std::vector<int> order(n);
  for (int i = 0; i < n; ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [](int a, int b) { return kCosts[a].ms > kCosts[b].ms; });
  std::vector<int64_t> load(g_n, 0);
  g_shardOfCost.assign(n, 0);
  for (int i : order) {
    int best = 0;
    for (int s = 1; s < g_n; ++s)
      if (load[s] < load[best]) best = s;
    load[best] += kCosts[i].ms;
    g_shardOfCost[i] = best + 1;
  }
}
int ShardOf(const char* name) {
  const int n = static_cast<int>(sizeof(kCosts) / sizeof(kCosts[0]));
  for (int i = 0; i < n; ++i)
    if (strcmp(kCosts[i].name, name) == 0) return g_shardOfCost[i];
  return static_cast<int>(NameHash(name) % static_cast<uint64_t>(g_n)) + 1;
}
void Init(int argc, char** argv) {
  g_times = getenv("QV_GROUP_TIMES") != nullptr;
  const char* spec = getenv("QV_SHARD");
  for (int i = 1; !spec && i + 1 < argc; ++i)
    if (strcmp(argv[i], "--shard") == 0) spec = argv[i + 1];
  if (!spec || !*spec || strcmp(spec, "all") == 0) return;
  g_spec = spec;
  g_times = true;
  if (strcmp(spec, "timing") == 0) {
    g_timingOnly = true;
  } else if (strcmp(spec, "gpu") == 0) {
    g_gpuOnly = true;
  } else if (strncmp(spec, "only:", 5) == 0) {
    g_only = spec + 5;
  } else if (sscanf_s(spec, "%d/%d", &g_k, &g_n) != 2 || g_n < 1 || g_k < 1 || g_k > g_n) {
    printf("FAIL shard: QV_SHARD / --shard '%s' is not all, timing, gpu, only:<name> or k/n with 1 <= k <= n: no group runs\n", spec);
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
  else if (!g_only.empty()) run = g_only == name;
  else if (g_timingOnly) run = kind == kTiming;
  else if (g_gpuOnly) run = kind == kGpu;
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
  if (g_spec != "all") printf("shard %s: %d of %d groups ran\n", g_spec.c_str(), g_ran, g_total);
}
}  // namespace qvshard
#define QvGroup(name) qvshard::Group(name, qvshard::kAny)
#define QvTimingGroup(name) qvshard::Group(name, qvshard::kTiming)
#define QvGroupWith(name, with) qvshard::Group(name, qvshard::kAny, with)
#define QvGpuGroup(name) qvshard::Group(name, qvshard::kGpu)
