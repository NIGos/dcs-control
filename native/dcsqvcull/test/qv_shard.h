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
// Wall time per group in ms, from two split runs of 2026-12-25 (the "(group ...)" lines in ctest's LastTest.log). Only the
// balance reads it: a group missing here (a new one) is placed by its name's hash, so a long new group belongs here.
// The timing and gpu groups are not here (each kind has its own process).
const Cost kCosts[] = {
    {"lptest", 1500}, {"fnvtest", 0}, {"iktest", 2300}, {"scdtest", 29}, {"r142test", 1500}, {"frustum", 0}, {"frame heap", 120},
    {"allocator slabs", 39}, {"shadow caster", 51}, {"saccade", 0}, {"scene dll", 0}, {"shadow tex pure", 11}, {"gbbtest build", 15},
    {"shadow tex ngmodel", 11}, {"sitest 1", 73000}, {"sitest cache", 212000}, {"sitest prewarm", 125000}, {"sttest", 16000}, {"sbtest", 15},
    {"putest", 39}, {"audiotest", 26000}, {"audiotest stress", 11000}, {"benchmark", 13000}, {"cktest", 18000}, {"cmtest", 21000}, {"r97test", 12000},
    {"vbsptest", 610}, {"dutest", 85}, {"gbbtest", 33}, {"ctxguardtest", 520}, {"wmtest", 1}, {"d2933test", 97}, {"rstest", 3100}, {"rs1test", 540},
    {"rs2test", 920}, {"s3test", 100}, {"rs45test", 200}, {"rw1btest", 240}, {"rw2test", 260}, {"rwmtest", 590}, {"rs6test", 740}, {"rs7test", 1800},
    {"rreport", 59}, {"frctest", 0}, {"fstest", 0}, {"fxstest", 120}, {"swtest", 240}, {"plodtest", 29}, {"rbtest", 3500}, {"govtest", 630},
    {"extest", 50}, {"writerstest", 6300}, {"fdtest", 1100}, {"sctest", 98}, {"fartest", 1600}, {"tvtest", 2300}, {"mask65test", 12000},
    {"cktest::r128t", 3900}, {"potest", 380}, {"cctest", 1000}, {"cdtest", 9}, {"asubtest", 2900}, {"nttest", 2}, {"cgtest", 0}, {"r122test", 45},
    {"r130test", 9}, {"r132test", 29}, {"dlsspartstest", 0}, {"dlssbench", 10000}, {"drqtest", 5300}, {"dlsscosttest", 4400}, {"dlsslifetest", 9600},
    {"dlssval", 39000}, {"rtlean", 6100}, {"srt2test", 1100}, {"pleantest", 6300}, {"treestest", 13}, {"ipdsparsetest", 0}, {"diagtest", 380},
    {"cculltest", 210000}, {"alltest", 237000}, {"spsttest", 25000}, {"fbtest", 1}, {"contracttest", 1500}, {"dlssperf", 34000}, {"r133test", 63},
    {"peptest", 410}, {"shelvedtest", 18}, {"vfxtest", 4000}, {"tptest", 920}, {"ftltest", 230}, {"r59stop", 1}, {"r59map", 290}, {"r59helmet", 1},
    {"r59tls", 0}, {"r59xr", 480}, {"r59pflog", 7}, {"r62dev", 21}, {"r62log", 19}, {"r62gbl", 0}, {"r62fx", 31}, {"r62nt", 0}, {"r63scene", 4},
    {"r63sr", 0}, {"r63tick", 0}, {"r63big", 18}, {"r63lua", 81}, {"r63env", 1}, {"r77", 4800}, {"r79", 1}, {"agltest", 0}, {"r83", 3600},
    {"r10xr", 21}, {"regress07test", 6}, {"r94", 210}, {"r95test", 162000}, {"r101test", 7900}, {"r64test", 0}, {"r144test", 45}, {"mktest", 0},
    {"bsgate", 0}, {"pctest", 330}, {"gatest", 0}, {"gaptest", 95}, {"estest", 2200}, {"vfixtest", 4500}, {"vbsptest", 610}, {"vbpintest", 4300},
    {"vbpinhw", 0}, {"eskiptest", 150}, {"eskiplivetest", 8}, {"sx2test", 1700}, {"bbpktest", 10000}, {"bbflattest", 1600}, {"eotest", 32000},
    {"shcattest", 9}, {"rtmtest", 92}, {"invtest", 880}, {"suite", 7900}, {"tculltest small", 200000}, {"tculltest lever", 182000}, {"tculltest", 17000}, {"eiskiptest", 19000},
    {"tholdtest", 12000}, {"towntest", 6300}, {"startest", 3600}, {"verttest", 3400}, {"scopetest", 2300}, {"trectest", 1600}, {"tslotstest", 1400},
    {"zerotiles", 1400}, {"cliptiles", 520}, {"trecq23", 440}, {"clipwatch", 120}, {"grtex", 13}, {"cbsharetest", 2}, {"tcentest", 2},
};
// No device for the submission thread, and worth leaving out of the second run (about 50 ms or more); checked as above.
// The NoWrap groups (their devices run direct in both variants) are here too.
const char* const kOnce[] = {
    // the shards
    "frame heap", "iktest", "audiotest", "audiotest stress", "benchmark", "sitest 1", "sitest cache", "sitest prewarm",
    "sttest", "dutest", "ctxguardtest", "d2933test", "rs1test", "rs2test", "s3test", "rs45test", "rw1btest", "rw2test",
    "rwmtest", "rs6test", "rs7test", "fxstest", "govtest", "extest", "writerstest", "grtex", "sctest", "cktest", "potest", "diagtest", "cculltest", "alltest", "spsttest",
    "contracttest", "tptest", "r59map", "r59xr", "r77", "r101test", "estest", "vfixtest", "vbpintest", "eskiptest", "eotest", "invtest", "suite",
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
