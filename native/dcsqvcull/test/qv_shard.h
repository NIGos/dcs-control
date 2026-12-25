// Shards: the suite split over processes that ctest runs side by side (CMakeLists.txt, DcsQvCullTests_s<k>).
// Every block of main() after the *_ONLY switches is a group (QvGroup). The shard comes from the command line (--shard
// <spec>, how ctest names it), else from QV_SHARD in the environment (by hand: it never changes what a ctest entry runs):
//   (none) or all  every group, in main()'s order (the suite as it always ran);
//   k/n            the groups without a wall-clock verdict that the balance below puts in shard k of n;
//   gpu            only the groups marked kGpu: they open a device on the real GPU, without a wall-clock verdict. One
//                  process at a time (ctest RESOURCE_LOCK gpu; gpu_lock.h across worktrees), beside the shards. A
//                  hardware device opened in a k/n shard is refused and fails the run (test_main.cpp gpuguard);
//   sources        only the groups marked kSources: long shader compiles, then for a moment a device on the real GPU that
//                  creates the results. It runs beside everything, the gpu process too: it takes the machine's GPU lock
//                  for that moment only (gpuguard::Done gives it back);
//   timing         only the groups marked kTiming (wall-clock verdicts, the real GPU's timestamps or completion):
//                  they keep the machine to themselves (ctest label alone, run after the shards);
//   only:<name>    that one group (by hand; a group that needs another one's state: not with this).
// A process runs its groups in main()'s order; the statements between groups (the suite's setup) run in every process.
// Every group belongs to exactly one shard of a split: k/n for k = 1..n plus gpu, sources and timing is the whole suite.
// The submit variant (DCSQV_TEST_SUBMIT=1) runs the suite a second time with the submission thread on every device the
// tests create. A group that creates no such device is the same run twice: the groups of kOnce below run in the plain
// variant only. The list is proved on every run: a kOnce group that creates a device the variant would put the thread
// on (any device outside subvar::NoWrap) fails (gpuguard::Create in test_main.cpp), in either variant.
// QV_GROUP_TIMES=1 prints each group's wall time (the costs below were measured that way); a split prints it always.
// The switches that run a part of the suite and return (QV_*_ONLY, QV_*_PERF ...; Subset() below) are for runs by hand:
// with --shard on the command line they fail the run, and a run they shorten says so in its last lines, never
// "N of M groups ran".
namespace qvshard {
enum Kind { kAny = 0, kTiming = 1, kGpu = 2, kSources = 3 };
struct Cost {
  const char* name;
  int ms;
};
// Wall time per group in ms (the long ones from a split run beside 7 other programs, the others from the whole suite in
// one process, 2026-12-14). Only the balance reads it: a group missing here (a new one) is placed by its name's hash.
// The timing and gpu groups are not here (each kind has its own process).
const Cost kCosts[] = {
    {"lptest", 611}, {"fnvtest", 0}, {"iktest", 288}, {"scdtest", 10}, {"r142test", 21}, {"frustum", 0},
    {"frame heap", 52}, {"allocator slabs", 15}, {"shadow caster", 29}, {"saccade", 0}, {"scene dll", 0},
    {"shadow tex pure", 7}, {"gbbtest build", 11}, {"shadow tex ngmodel", 0},
    {"sitest 1", 44000}, {"sitest cache", 52000}, {"sitest prewarm", 31000}, {"sttest", 11000}, {"sbtest", 3}, {"putest", 33},
    {"audiotest", 24000}, {"audiotest stress", 20000}, {"benchmark", 12000}, {"cktest", 8300}, {"cmtest", 10000},
    {"r97test", 9500}, {"vbsptest", 100},
    {"dutest", 85}, {"gbbtest", 10}, {"ctxguardtest", 485},
    {"wmtest", 0},
    {"d2933test", 41}, {"rstest", 1000}, {"rs1test", 357}, {"rs2test", 568}, {"s3test", 64}, {"rs45test", 130},
    {"rw1btest", 134}, {"rw2test", 187}, {"rwmtest", 425}, {"rs6test", 578}, {"rs7test", 1225}, {"rreport", 34},
    {"frctest", 0}, {"fstest", 0}, {"fxstest", 51}, {"swtest", 8},
    {"plodtest", 3}, {"rbtest", 3360}, {"govtest", 549}, {"extest", 52}, {"writerstest", 12500}, {"fdtest", 650}, {"sctest", 96},
    {"fartest", 614}, {"tvtest", 1279}, {"mask65test", 7000}, {"cktest::r128t", 1547},
    {"potest", 99}, {"cctest", 26}, {"cdtest", 4}, {"asubtest", 2300},
    {"nttest", 1}, {"cgtest", 0}, {"r122test", 60}, {"r130test", 3}, {"r132test", 13}, {"dlsspartstest", 0},
    {"dlssbench", 6500}, {"drqtest", 3400}, {"dlsscosttest", 3500}, {"dlsslifetest", 4000}, {"dlssval", 2740},
    {"rtlean", 348}, {"srt2test", 361}, {"pleantest", 1000}, {"treestest", 1}, {"ipdsparsetest", 0}, {"diagtest", 148}, {"cculltest", 900}, {"alltest", 75000}, {"spsttest", 60}, {"fbtest", 0},
    {"contracttest", 1107}, {"dlssperf", 18000}, {"r133test", 28}, {"peptest", 86}, {"shelvedtest", 4},
    {"vfxtest", 2002}, {"tptest", 480}, {"ftltest", 227}, {"r59stop", 0}, {"r59map", 129}, {"r59helmet", 0},
    {"r59tls", 0}, {"r59xr", 217}, {"r59pflog", 2}, {"r62dev", 6}, {"r62log", 0}, {"r62gbl", 0}, {"r62fx", 20},
    {"r62nt", 0}, {"r63scene", 0}, {"r63sr", 0}, {"r63tick", 0}, {"r63big", 4}, {"r63lua", 33}, {"r63env", 0},
    {"r77", 8375}, {"r79", 0}, {"agltest", 0}, {"r83", 1979}, {"r10xr", 11}, {"regress07test", 4}, {"r94", 38},
    {"r95test", 20000}, {"r101test", 7000}, {"r64test", 0}, {"r144test", 20}, {"mktest", 0}, {"bsgate", 0},
    {"pctest", 111}, {"gatest", 0}, {"gaptest", 14}, {"estest", 302}, {"vfixtest", 300}, {"vbsptest", 80},
    {"vbpintest", 6}, {"vbpinhw", 0}, {"eskiptest", 75}, {"eskiplivetest", 5}, {"sx2test", 697}, {"bbpktest", 444},
    {"bbflattest", 238}, {"eotest", 8000}, {"shcattest", 5}, {"rtmtest", 9}, {"invtest", 429}, {"suite", 12700},
};
// No device for the submission thread, and worth leaving out of the second run (about 50 ms or more); checked as above.
// The NoWrap groups (their devices run direct in both variants) are here too.
const char* const kOnce[] = {
    // the shards
    "frame heap", "iktest", "audiotest", "audiotest stress", "benchmark", "sitest 1", "sitest cache", "sitest prewarm",
    "sttest", "dutest", "ctxguardtest", "d2933test", "rs1test", "rs2test", "s3test", "rs45test", "rw1btest", "rw2test",
    "rwmtest", "rs6test", "rs7test", "fxstest", "govtest", "extest", "writerstest", "grtex", "sctest", "cktest", "potest", "diagtest", "cculltest", "alltest", "spsttest",
    "contracttest", "tptest", "r59map", "r59xr", "r77", "r101test", "estest", "vfixtest", "eskiptest", "eotest", "invtest", "suite",
    // the sources and GPU groups (their device only creates shaders, or they check d3d11's own tables)
    "sitest model", "gbtest sources", "r146test",
    // the timing groups
    "audiotest clock", "pose sweep", "pacer mwaitx", "profiler", "timer cache", "pfxtest", "cktest clock", "r126test",
    "ohtest", "phygtest", "fabtest", "r59pre", "r93", "eskip2test", "r97test clock",
};
bool IsOnce(const char* name) {
  for (const char* o : kOnce)
    if (strcmp(o, name) == 0) return true;
  return false;
}
bool g_submit = false;  // the submit variant: the kOnce groups are left out
int g_left = 0;         // ... how many this process would have run
int g_k = 0, g_n = 0;  // 0 / 0: no split
bool g_timingOnly = false, g_gpuOnly = false, g_sourcesOnly = false, g_times = false, g_bad = false;
bool g_explicit = false;  // --shard on the command line
std::string g_spec = "all", g_only, g_subset;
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
// The first variable in the environment that makes main() run a part of the suite and return, or "".
std::string Subset() {
  static const char* const kOthers[] = {"QV_SF_STRESS", "QV_DEFREC_BENCH", "QV_RESOLVE_REPORT"};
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
  }
  if (all) FreeEnvironmentStringsW(all);
  return found;
}
// Longest processing time first: the costliest group to the least loaded shard (ties: the lower shard), the same in
// every process of the split.
void Balance() {
  const int n = static_cast<int>(sizeof(kCosts) / sizeof(kCosts[0]));
  auto cost = [](int i) { return g_submit && IsOnce(kCosts[i].name) ? 0 : kCosts[i].ms; };  // the submit variant's own balance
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
  const int n = static_cast<int>(sizeof(kCosts) / sizeof(kCosts[0]));
  for (int i = 0; i < n; ++i)
    if (strcmp(kCosts[i].name, name) == 0) return g_shardOfCost[i];
  return static_cast<int>(NameHash(name) % static_cast<uint64_t>(g_n)) + 1;
}
void Init(int argc, char** argv) {
  g_times = getenv("QV_GROUP_TIMES") != nullptr;
  g_submit = getenv("DCSQV_TEST_SUBMIT") != nullptr;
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
  if (g_submit && with && IsOnce(with) && !IsOnce(name)) {
    printf("FAIL shard: group '%s' needs '%s', which the submit variant leaves out (kOnce)\n", name, with);
    ++g_fail;
  }
  if (run && g_submit && g_only.empty() && IsOnce(name)) {
    ++g_left;
    run = false;
  }
  if (!run) return false;
  ++g_ran;
  g_cur = name;
  QueryPerformanceCounter(&g_t0);
  return true;
}
void Report() {
  Finish();
  if (!g_only.empty() && !g_ran) printf("FAIL shard: no group is named '%s'\n", g_only.c_str()), ++g_fail;
  // Every kOnce name is a group of main(): a renamed group never falls off the list unnoticed.
  for (const char* o : kOnce)
    if (std::find(g_seen.begin(), g_seen.end(), o) == g_seen.end()) printf("FAIL shard: kOnce names no group: '%s'\n", o), ++g_fail;
  if (g_spec != "all") printf("shard %s: %d of %d groups ran", g_spec.c_str(), g_ran, g_total);
  else printf("%d of %d groups ran", g_ran, g_total);
  if (g_left) printf(" (submit variant: %d without a device of their own run in the plain variant only)", g_left);
  printf("\n");
}
}  // namespace qvshard
#define QvGroup(name) qvshard::Group(name, qvshard::kAny)
#define QvTimingGroup(name) qvshard::Group(name, qvshard::kTiming)
#define QvGroupWith(name, with) qvshard::Group(name, qvshard::kAny, with)
#define QvGpuGroup(name) qvshard::Group(name, qvshard::kGpu)
#define QvSourcesGroup(name) qvshard::Group(name, qvshard::kSources)
