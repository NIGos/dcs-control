using System.Diagnostics;
using System.IO.Compression;
using System.Reflection;
using System.Text;
using DcsVr.Core;

if (args.FirstOrDefault() == "--environment-child") { Console.Write(Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") + "|" + Environment.GetEnvironmentVariable("XR_ENABLE_API_LAYERS")); return 0; }
// --require-all: a release run, where a test that cannot run is a failure, not a pass (scripts/test-release.ps1 with
// -NeuralRuntime). Any other argument is the repository root.
var requireAll = args.Contains("--require-all");
// --result <path>: the run's summary (the JSON printed last) is also written there (scripts/test-release.ps1 records it).
var resultIndex = Array.IndexOf(args, "--result"); var resultPath = resultIndex >= 0 && resultIndex + 1 < args.Length ? Path.GetFullPath(args[resultIndex + 1]) : null;
// --only <text>: only the tests whose name contains the text (a developer's quick run; the summary says so, and
// scripts/upload-release.ps1 never accepts such a run).
var onlyIndex = Array.IndexOf(args, "--only"); var only = onlyIndex >= 0 && onlyIndex + 1 < args.Length ? args[onlyIndex + 1] : null;
string[] valued = ["--result", "--only", "--shard", "--jobs", "--claims"]; // options followed by a value
workspace = Path.GetFullPath(args.Where((a, i) => !a.StartsWith("--", StringComparison.Ordinal) && (i == 0 || !valued.Contains(args[i - 1]))).FirstOrDefault() ?? ".");
if (!File.Exists(Path.Combine(workspace, "Directory.Build.props"))) { Console.Error.WriteLine("Run from the repository root, or pass it as the first argument: " + workspace); return 2; }
// The installer tests install into the suite's own folders: a DCS Control the pilot has open elsewhere does not stop them
// (inherited by the installers the tests start). A DCS Control started from a test folder still does.
Environment.SetEnvironmentVariable(ApplicationInstaller.TestRootOnlyVariable, "1");
// Each run gets its own folder (runs may overlap); a failed run's is kept to inspect, but only the newest few: every run
// used to leave one behind (80 GB of them). A run holds run.lock in its folder open, unshared, while it lives: a folder
// whose lock cannot be opened belongs to a run still going and is never pruned, nor is one touched in the last hour.
var testsRoot = Path.Combine(workspace, "artifacts/tests");
PruneRuns(testsRoot, 3, DateTime.UtcNow.AddHours(-1));
root = Path.Combine(testsRoot, Guid.NewGuid().ToString("N")); Directory.CreateDirectory(root);
// Held until the process exits (rooted, never disposed or finalized): concurrent runs see this folder as in use.
System.Runtime.InteropServices.GCHandle.Alloc(new FileStream(Path.Combine(root, RunLock), FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None));
AtomicFile.ForceToDisk = false; // written as the app writes, without waiting for the disk (one test does: DeploymentTests, "Writes survive")
Readiness.ActiveRouteProvider = () => new(null, "Test fixture: no running headset route.", TrackingKind.Unknown);
PimaxFovea.SettingsPath = Path.Combine(root, "no-pimax-play/global.json"); // never the build machine's Pimax Play settings
HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(root, "no-pimax-runtime"); HeadsetRefresh.SteamVrSettings = Path.Combine(root, "no-steamvr.vrsettings");
GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0.15.0")]; // the verified pipeline's card, never the build machine's
NvidiaSettings.ThreadedOptimizationForDcs = () => new(ThreadedOptimization.Auto, false); // nor its driver settings
NvidiaSettings.MfaaForDcs = () => new(false, false);
NvidiaSettings.DlssPresetForDcs = () => null; // no forced DLSS preset, whatever the build machine's NVIDIA App sets
LaunchSafety.CurrentJob = () => default; // never the job object the test runner itself may run in
DcsProcess.Provider = () => []; // never a DCS running on the build machine; the refusal tests set a fake one
// Nor an OFXR session on this PC (its own tests run beside these): the layer's event is asked for under this run's name.
LiveSettings.FgMultiplierHeldEvent = @"Local\DcsControlTest-FixedFrameMultiplier-" + Guid.NewGuid().ToString("N");
DcsProcess.InstancesProvider = () => []; // nor the stuck watch's list of judged DCS processes (review 07 tests set the real reader over a fake list)
DcsProcess.HelperProvider = () => []; // nor its DCS_updater or DCS_server (HardwareTests set fake ones)
OwnQuadTurbo.UserSettingsProvider = () => Path.Combine(root, "no-quad-views/settings.cfg"); // nor its Quad Views settings
VectorXr.ConfigPathProvider = () => Path.Combine(root, "no-vectorxr/settings.json"); // never the build machine's VectorXR settings
// The diagnostic package reads Windows events, running programs, OpenXR layers and XR_* variables: never the build machine's.
Diagnostics.EventQuery = (_, _) => null; Diagnostics.ProcessNames = () => []; Diagnostics.RunsElevated = _ => null; Diagnostics.RegisteredLayers = () => []; Diagnostics.XrEnvironment = () => [];
var failed = new List<string>(); var timer = Stopwatch.StartNew();
// Binaural audio: the SOFA -> .dcshrtf converter (HrtfTests.cs).
DcsVr.Tests.HrtfTests.Register(Test, Require, workspace);
// SOFA import: the reader, the hrtf-convert command and the generic set (SofaTests.cs).
DcsVr.Tests.SofaTests.Register(Test, Require, Skip, workspace, root);
// Hardware and compatibility: video memory, other OpenXR layers, -w, hybrid CPUs, eye lead, Tobii, DCS helpers (HardwareTests.cs).
DcsVr.Tests.HardwareTests.Register(Test, Require, root, workspace);
DcsVr.Tests.EngineKeysTests.Register(Test, Require, workspace); // every Engine page option against its exact ini keys (EngineKeysTests.cs)
// Keep VectorXR head rotation: launch environment, VectorXR's settings for DCS, Checks, XRNeckSafer (VectorXrTests.cs).
DcsVr.Tests.VectorXrTests.Register(Test, Require, root, workspace);
// The ASCII folder for DCS's OpenXR layers when the Windows user folder has other letters (LayerLocationTests.cs).
DcsVr.Tests.LayerLocationTests.Register(Test, Require, root);
// The state folder from before the rename against a DcsControl folder without a state (StateFolderTests.cs).
DcsVr.Tests.StateFolderTests.Register();
// Every preset, route and option: valid files, known keys, invariant culture, the round trip, Live mode (SettingsMatrixTests.cs).
DcsVr.Tests.SettingsMatrixTests.Register(Test, Require, Skip, workspace, root);
// Helpers merged by the technical-debt pass, each against a copy of the code it replaced (SharedHelperTests.cs).
DcsVr.Tests.SharedHelperTests.Register(Test, Require, root);
// The pre-flight video memory line on Home: thresholds, who is named, the restart note (VramCensusTests.cs).
DcsVr.Tests.VramCensusTests.Register(Test, Require);
// Installing and uninstalling right after a flight, while the CPU Boost helper still runs (InstallAfterFlightTests.cs).
DcsVr.Tests.InstallAfterFlightTests.Register();
// End DCS across the page: the echo read exactly, no rounded numbers in replies, real stand-in processes (EndDcsTests.cs).
DcsVr.Tests.EndDcsTests.Register(Test, Require, Skip, root);
// The user name in the setup's log, whose lines are in two encodings (SetupLogNameTests.cs).
DcsVr.Tests.SetupLogNameTests.Register();
// The project's signed notices and the DCS build line on Home (NoticesTests.cs).
DcsVr.Tests.NoticesTests.Register(Test, Require, root, workspace);
// Update and Go back while a setup's window is still open (SetupOpenTests.cs).
DcsVr.Tests.SetupOpenTests.Register();
// settings.json under concurrent writers, and which imported profiles get the one-time updates (CoreStateTests.cs).
DcsVr.Tests.CoreStateTests.Register(Test, Require, root, workspace);
// The 2026-12-13 state/update review: damaged settings.json, durable going-back copies, Lua/INI edge cases, temp sweeps (StateAuditTests.cs).
DcsVr.Tests.StateAuditTests.Register(Test, Require, root, workspace);
// The 0.7.7 release-note lines that had only a code change behind them (Notes077Tests.cs).
DcsVr.Tests.Notes077Tests.Register(Test, TestAlone, Require, Skip, root, workspace);
// Update to 0.8, going back and records of system changes (Update080Tests.cs).
DcsVr.Tests.Update080Tests.Register(Test, Require, Skip, root, workspace);
// The update after 0.8.1: presets as opened, the applied profile until it is applied again, a setup that was ended (NextUpdateTests.cs).
DcsVr.Tests.NextUpdateTests.Register(Test, Require, ReleaseFixture, root, workspace);
// A DCS started without Launch DCS is said in the app (GitHub #78, LaunchNoticeTests.cs).
DcsVr.Tests.LaunchNoticeTests.Register(Test, Require, root);
// The diagnostic summary's frame generation part, from the whole OFXR log of the last session (OfxrSessionTests.cs).
DcsVr.Tests.OfxrSessionTests.Register(Test, Require, root);
// Joystick and keyboard combinations (BindingsTests.cs).
DcsVr.Tests.BindingsTests.Register(Test, Require, root, workspace);
// The tests by area, one file each (what they share is in Suite.cs and SuiteFixtures.cs).
DcsVr.Tests.FileTests.Register();
DcsVr.Tests.OriginalsTests.Register();
DcsVr.Tests.ReleaseTests.Register();
DcsVr.Tests.InstallerTests.Register();
DcsVr.Tests.InstallerShortcutTests.Register();
DcsVr.Tests.InstallerModulePathTests.Register();
DcsVr.Tests.BrowserRecoveryTests.Register();
DcsVr.Tests.ProfileTests.Register();
DcsVr.Tests.ProfileMigrationTests.Register();
DcsVr.Tests.FrameGenTests.Register();
DcsVr.Tests.DlssTests.Register();
DcsVr.Tests.DcsProcessTests.Register();
DcsVr.Tests.FlightLogTests.Register();
DcsVr.Tests.DiagnosticsTests.Register();
DcsVr.Tests.FlownProfileTests.Register();
DcsVr.Tests.DeploymentTests.Register();
DcsVr.Tests.LaunchTests.Register();
DcsVr.Tests.PerceptionTests.Register();
DcsVr.Tests.EngineModuleTests.Register();
DcsVr.Tests.DcsUpdateTests.Register();
DcsVr.Tests.EnginePageTests.Register();
DcsVr.Tests.EngineLeverTests.Register();
DcsVr.Tests.HeadsetTests.Register();
DcsVr.Tests.FocusAreaTests.Register();
DcsVr.Tests.BoostTests.Register();
DcsVr.Tests.BoostReportTests.Register();
DcsVr.Tests.InterfaceTests.Register();
DcsVr.Tests.AudioTests.Register();
DcsVr.Tests.AudioLibraryTests.Register();
DcsVr.Tests.E2eTests.Register();
DcsVr.Tests.LiveTests.Register();
DcsVr.Tests.LiveComponentTests.Register();
DcsVr.Tests.LiveWaitingTests.Register();
DcsVr.Tests.HeadTurnCompensationTests.Register();
DcsVr.Tests.HuntNativeTests.Register();
// A file of tests that no line above registers compiles and never runs: every class with a Register() has a test here.
static Type FileClass(Type type) => type.DeclaringType is { } outer ? FileClass(outer) : type;
var registered = tests.Select(t => FileClass(t.Test.Method.DeclaringType!)).ToHashSet();
foreach (var type in typeof(DcsVr.Tests.Suite).Assembly.GetTypes().Where(t => t.GetMethods(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic).Any(m => m.Name == "Register") && !registered.Contains(t)))
    failed.Add($"no test of {type.Name}: its Register() is not called in Program.cs");
if (only is not null) { tests.RemoveAll(t => !t.Name.Contains(only, StringComparison.OrdinalIgnoreCase)); Console.WriteLine($"--only \"{only}\": {tests.Count} test(s)"); }
// --rerun-failed: only the tests the last run in this workspace failed (artifacts/tests/last-failed.txt, one name a line),
// so a run stopped by something outside the code (DCS Control open, a busy GPU) is finished without the whole suite again.
// Counted as a partial run, like --only.
var lastFailedPath = Path.Combine(testsRoot, "last-failed.txt");
if (args.Contains("--rerun-failed"))
{
    var names = File.Exists(lastFailedPath) ? File.ReadAllLines(lastFailedPath).Where(l => l.Length > 0).ToHashSet(StringComparer.Ordinal) : [];
    tests.RemoveAll(t => !names.Contains(t.Name)); only ??= "(rerun-failed)";
    Console.WriteLine($"--rerun-failed: {tests.Count} of the {names.Count} test(s) the last run failed");
}
// --shard i/n: every n-th test from i (0-based), by hand. Counted as a partial run, like --only.
var shardIndex = Array.IndexOf(args, "--shard");
if (shardIndex >= 0 && shardIndex + 1 < args.Length && args[shardIndex + 1].Split('/') is [var si, var sn] && int.TryParse(si, out var shardI) && int.TryParse(sn, out var shardN) && shardN > 0)
{
    var kept = tests.Where((_, k) => k % shardN == shardI).ToList(); tests.Clear(); tests.AddRange(kept); only ??= $"(shard {shardI}/{shardN})";
    Console.WriteLine($"--shard {shardI}/{shardN}: {tests.Count} test(s)");
}
// The whole suite runs in --jobs <n> processes side by side (default: half the cores, 8 at most; 1 = this process alone).
// Each has its own fixture folder and its own copy of every static; a test is run by the process that claims it first (a
// file created in the claims folder), the slowest of the last run first. This process then runs the alone tests itself,
// and fails unless every test ran exactly once. The tests that share something across processes are marked alone.
var claims = Array.IndexOf(args, "--claims") is var claimsIndex and >= 0 && claimsIndex + 1 < args.Length ? args[claimsIndex + 1] : null; // in a worker
var jobsIndex = Array.IndexOf(args, "--jobs");
var jobs = jobsIndex >= 0 && jobsIndex + 1 < args.Length && int.TryParse(args[jobsIndex + 1], out var wanted) ? Math.Max(1, wanted) : Math.Clamp(Environment.ProcessorCount / 2, 1, 8);
// Regenerating fixtures rewrites shared files: one process.
if (claims is not null || only is not null || Environment.GetEnvironmentVariable("DCSVR_UPDATE_WRITTEN_KEYS") == "1") jobs = 1;
if (claims is not null) Console.SetOut(new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true }); // as RunWorkers reads it
var times = new SortedDictionary<string, double>(StringComparer.Ordinal); // milliseconds per test run here
foreach (var twice in tests.GroupBy(t => t.Name).Where(g => g.Count() > 1)) failed.Add("two tests have the name: " + twice.Key);
var total = tests.Count;
// The slowest tests of the last whole run first (a worker claims in this order), before them the ones it did not know (a
// new slow test would otherwise start last and hold up the end), the others as written.
var timesPath = Path.Combine(testsRoot, "times.json");
Dictionary<string, double> LastTimes()
{
    try { return File.Exists(timesPath) ? System.Text.Json.JsonSerializer.Deserialize<Dictionary<string, double>>(File.ReadAllText(timesPath)) ?? [] : []; }
    catch (Exception e) when (e is IOException or System.Text.Json.JsonException) { return []; }
}
if (claims is not null && LastTimes() is { Count: > 0 } last)
{
    var ordered = tests.OrderByDescending(t => !last.TryGetValue(t.Name, out var ms) ? double.MaxValue : ms >= 1000 ? ms : 0).ToList(); tests.Clear(); tests.AddRange(ordered);
}
if (jobs > 1) RunWorkers();
foreach (var (name, action) in tests)
{
    if (claims is not null && (alone.Contains(name) || !Claim(claims, name))) continue;
    currentTest = name; var skips = skipped.Count; var began = timer.Elapsed;
    try { action(); Console.WriteLine((skipped.Count > skips ? "SKIPPED " : "PASS ") + name); }
    catch (Exception e) { failed.Add(name); Console.WriteLine("FAIL " + name + "\n" + e); }
    times[name] = (timer.Elapsed - began).TotalMilliseconds;
}
if (claims is not null) total = times.Count;
static bool Claim(string folder, string name)
{
    var file = Path.Combine(folder, Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(name))));
    try { using (new FileStream(file, FileMode.CreateNew, FileAccess.Write, FileShare.None)) return true; }
    catch (IOException) when (File.Exists(file)) { return false; }
}
// Runs all but the alone tests in <jobs> copies of this program and takes over their results; tests keeps the alone ones.
void RunWorkers()
{
    var folder = Path.Combine(root, "workers"); var claimed = Path.Combine(folder, "claims"); Directory.CreateDirectory(claimed);
    var everyone = tests.Select(t => t.Name).Where(n => !alone.Contains(n)).ToHashSet(StringComparer.Ordinal);
    Console.WriteLine($"{everyone.Count} tests in {jobs} processes, then {tests.Count - everyone.Count} alone (--jobs 1: all in one process)");
    var program = Environment.ProcessPath!; var console = new object();
    var workers = Enumerable.Range(0, jobs).Select(i =>
    {
        var start = new ProcessStartInfo(program) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8 };
        if (Path.GetFileNameWithoutExtension(program).Equals("dotnet", StringComparison.OrdinalIgnoreCase)) start.ArgumentList.Add(Environment.GetCommandLineArgs()[0]);
        foreach (var argument in new[] { workspace, "--claims", claimed, "--result", Path.Combine(folder, i + ".json") }) start.ArgumentList.Add(argument);
        if (requireAll) start.ArgumentList.Add("--require-all");
        var worker = Process.Start(start)!;
        void Line(string? line) { if (line is not null) lock (console) Console.WriteLine(line); }
        worker.OutputDataReceived += (_, e) => Line(e.Data); worker.ErrorDataReceived += (_, e) => Line(e.Data);
        worker.BeginOutputReadLine(); worker.BeginErrorReadLine();
        return worker;
    }).ToList();
    var ranBy = new List<string>();
    for (var i = 0; i < jobs; i++)
    {
        workers[i].WaitForExit();
        var file = Path.Combine(folder, i + ".json");
        if (!File.Exists(file)) { failed.Add($"test process {i} ended without a result (exit {workers[i].ExitCode})"); continue; }
        using var part = System.Text.Json.JsonDocument.Parse(File.ReadAllText(file)); var result = part.RootElement;
        var names = result.GetProperty("failed").EnumerateArray().Select(f => f.GetString()!).ToList(); failed.AddRange(names);
        // Its own failures only (a worker that fails without naming one is a failure too).
        if (workers[i].ExitCode != 0 && names.Count == 0) failed.Add($"test process {i} failed (exit {workers[i].ExitCode})");
        foreach (var skip in result.GetProperty("skipped").EnumerateArray()) skipped.Add((skip.GetProperty("test").GetString()!, skip.GetProperty("reason").GetString()!));
        foreach (var time in result.GetProperty("milliseconds").EnumerateObject()) { ranBy.Add(time.Name); times[time.Name] = time.Value.GetDouble(); }
    }
    foreach (var missing in everyone.Except(ranBy)) failed.Add("did not run: " + missing);
    foreach (var twice in ranBy.GroupBy(n => n).Where(g => g.Count() > 1)) failed.Add("ran more than once: " + twice.Key);
    tests.RemoveAll(t => everyone.Contains(t.Name));
}
// A test with a skipped part counts as skipped, not passed (it does not fail the run), and each skip is listed here
// with why, so a skip is never silent. With --require-all each one fails the run instead.
var skippedTests = skipped.Select(s => s.Test).Distinct().Where(test => !failed.Contains(test)).ToList();
if (skipped.Count > 0) Console.WriteLine(new string('!', 72));
Console.WriteLine($"{total - failed.Count - skippedTests.Count} passed, {failed.Count} failed, {skippedTests.Count} SKIPPED (not run here, not passed)" + (skipped.Count == 0 ? "." : requireAll ? " (--require-all: each skip fails this run):" : ":"));
foreach (var (test, reason) in skipped) Console.WriteLine("  SKIP " + test + ": " + reason);
if (skipped.Count > 0) Console.WriteLine(new string('!', 72));
if (requireAll) failed.AddRange(skippedTests);
failed = failed.Distinct().ToList();
var report = new { total, only, passed = total - failed.Count - (requireAll ? 0 : skippedTests.Count), failed, requireAll, processes = jobs, durationSeconds = timer.Elapsed.TotalSeconds, fixtureDirectory = root, skipped = skipped.Select(s => new { test = s.Test, reason = s.Reason }).ToArray(), milliseconds = times };
if (claims is null)
{
    Console.WriteLine("Slowest: " + string.Join("; ", times.OrderByDescending(t => t.Value).Take(8).Select(t => $"{t.Value / 1000:0.0} s {(t.Key.Length > 70 ? t.Key[..70] + "..." : t.Key)}")));
    Console.WriteLine(JsonData.Serialize(new { report.total, report.only, report.passed, report.failed, report.requireAll, report.processes, report.durationSeconds, report.fixtureDirectory, report.skipped }));
}
if (resultPath is not null) AtomicFile.WriteText(resultPath, JsonData.Serialize(report));
// The failed names for --rerun-failed: a whole run writes its own; a partial run drops the ones it ran and adds its failures.
try
{
    if (claims is not null) throw new IOException("a worker: the process that started it writes the list");
    Directory.CreateDirectory(testsRoot);
    var ran = times.Keys.ToHashSet(StringComparer.Ordinal);
    if (only is null)
    {
        // A failed test keeps the time it had: it may have stopped at its first check.
        var before = LastTimes();
        AtomicFile.WriteText(timesPath, JsonData.Serialize(new SortedDictionary<string, double>(times.Where(t => !failed.Contains(t.Key)).Concat(before.Where(t => failed.Contains(t.Key))).ToDictionary(), StringComparer.Ordinal)));
    }
    var kept = only is null || !File.Exists(lastFailedPath) ? [] : File.ReadAllLines(lastFailedPath).Where(l => l.Length > 0 && !ran.Contains(l)).ToArray();
    AtomicFile.WriteText(lastFailedPath, string.Join("\n", kept.Concat(failed).Distinct()) + "\n");
}
catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
// A fully passing run leaves nothing behind (each run used to add a fixture folder); a failing one keeps it to look at.
if (failed.Count == 0) try { Directory.Delete(root, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
else AtomicFile.WriteText(Path.Combine(root, "result.json"), JsonData.Serialize(report));
return failed.Count == 0 ? 0 : 1;
