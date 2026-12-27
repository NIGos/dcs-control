using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>CPU Boost, Free VRAM, the monitor mode and the desktop Tobii pause.</summary>
static class BoostTests
{
    // --- CPU Boost: topology parsing, plan building, restore bookkeeping and CLI parsing (no real processes) ---
    internal const string Ryzen9800X3DCpuInfo =
        "CPU cores: 8, threads: 16\nCPU: AMD Ryzen 7 9800X3D 8-Core Processor\n" +
        "logical cores with performance class 6: {4, 5, 6, 7}\nlogical cores with performance class 5: {8, 9}\n" +
        "logical cores with performance class 4: {2, 3}\nlogical cores with performance class 3: {10, 11}\n" +
        "logical cores with performance class 2: {0, 1}\nlogical cores with performance class 1: {12, 13}\n" +
        "logical cores with performance class 0: {14, 15}\ncommon cores: {10, 11, 0, 1, 12, 13, 14, 15}\n" +
        "render cores: {4, 5, 6, 7, 8, 9, 2, 3}\nIO cores: {}\nunavailable cores: {}\n";
    internal static readonly CpuTopology boostTopo = CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo)!;
    // --- Flight helpers: Free VRAM before flight, Small DCS window in VR, Lower the monitor while flying (no real processes or displays) ---
    internal static BoostSnapshot VramFixture() => new(new List<BoostProcessFact>
    {
        new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true),
        new(10, "NVIDIA Overlay", 9, true), new(11, "NVIDIA Overlay", 10, true), new(9, "nvcontainer", 1, false),
        new(20, "msedge", 1, true), new(21, "msedge", 20, true), new(22, "msedgewebview2", 1, true),
        new(30, "HueSync", 1, true), new(40, "RazerCortex", 41, false), new(60, "dwm", 1, false), new(70, "audiodg", 1, false),
    }, DcsPid: 100);

    public static void Register()
    {
        Test("CPU Boost lists reject empty names and processes that start DCS", () =>
        {
            var p = new VrProfile { CpuBoost = true };
            Require(!ProfileValidation.Validate(p).Any(i => i.Code.StartsWith("boost")), "Default Boost lists are valid");
            Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = ["notepad", " "] }).Any(i => i.Code == "boost-app-name" && i.Severity == IssueSeverity.Error));
            foreach (var name in new[] { "steam", "Steam.exe", "explorer", "EpicGamesLauncher", "DCS", "DcsControl" })
                Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = [name] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), name);
            Require(ProfileValidation.Validate(p with { BoostBackgroundApps = ["msedge", "explorer"] }).Any(i => i.Code == "boost-launcher"));
            Require(!ProfileValidation.Validate(p with { BoostBackgroundApps = ["explorer"], BoostMoveBackgroundApps = false }).Any(i => i.Code == "boost-launcher"), "An unused move list is not checked");
            Require(!ProfileValidation.Validate(p with { CpuBoost = false, BoostBackgroundApps = ["steam"] }).Any(i => i.Code.StartsWith("boost")), "Lists are checked only with Boost on");
            Require(ProfileValidation.Validate(p with { BoostDcsPriority = (BoostPriority)9 }).Any(i => i.Code == "boost-choice"));
            Require(ProfileValidation.Validate(new VrProfile { FoveaSource = (FoveaSource)7 }).Any(i => i.Code == "fovea-source"));
        });
        Test("Topology parses the 9800X3D CPPC block", () =>
        {
            var topo = CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo);
            Require(topo is not null && topo.Source == CoreRankingSource.DcsLog && topo.HasRanking);
            Require(topo!.LogicalCount == 16);
            Require(topo.RenderCores.SequenceEqual(new[] { 4, 5, 6, 7, 8, 9, 2, 3 }));
            Require(topo.VrRuntimeCores.SequenceEqual(new[] { 10, 11, 0, 1, 12, 13, 14, 15 }));
            Require(topo.BackgroundCores.SequenceEqual(new[] { 14, 15 })); // lowest performance class, at least two, never all
        });
        Test("Topology yields no ranking for a homogeneous CPU", () =>
        {
            Require(CpuTopology.ParseDcsLog("logical cores with performance class 0: {0, 1, 2, 3}\nrender cores: {0, 1, 2, 3}\ncommon cores: {}") is null);
            Require(CpuTopology.ParseDcsLog("no cpu information here") is null);
        });
        Test("DCS stays at normal priority where its render cores run one thread each", () =>
        {
            var paired = Enumerable.Range(0, 16).ToDictionary(cpu => cpu, cpu => cpu / 2);
            var single = Enumerable.Range(0, 16).ToDictionary(cpu => cpu, cpu => cpu);
            // An Intel CPU with Hyper-Threading: the efficiency cores have one thread, the render cores two.
            var hybrid = Enumerable.Range(0, 24).ToDictionary(cpu => cpu, cpu => cpu < 16 ? cpu / 2 : cpu);
            Require(!CpuTopology.OneThreadPerCore([4, 5], paired) && CpuTopology.OneThreadPerCore([4, 5, 0, 1], single));
            Require(!CpuTopology.OneThreadPerCore([0, 1, 2, 3], hybrid) && !CpuTopology.OneThreadPerCore([], hybrid));
            Require(!CpuTopology.OneThreadPerCore([], paired) && CpuTopology.OneThreadPerCore([], single), "without a ranking every core counts");
            Require(!CpuTopology.OneThreadPerCore([], new Dictionary<int, int>()) && !CpuTopology.OneThreadPerCore([40], single), "unknown is not one thread");
            var p = new VrProfile { CpuBoost = true };
            var oneThread = boostTopo with { OneThreadPerRenderCore = true };
            var plan = BoostPlanner.Compose(p, oneThread, BoostFixture());
            Require(plan.DcsPriority == BoostPriority.Normal && plan.Processes[0].Action.StartsWith("Priority Normal") && plan.Notes.Any(n => n.Contains("one thread per core")));
            var usual = BoostPlanner.Compose(p, boostTopo, BoostFixture());
            Require(usual.DcsPriority == BoostPriority.AboveNormal && !usual.Notes.Any(n => n.Contains("one thread per core")));
            Require(BoostPlanner.DcsPriority(p with { BoostDcsPriority = BoostPriority.High }, oneThread) == BoostPriority.High, "High is the pilot's own choice");
        });
        Test("Topology Detect never throws and reports a logical count", () => { var t = CpuTopology.Detect(); Require(t is not null && t.LogicalCount > 0); });
        Test("Boost plan lists Pimax services, DCS and admin need, and excludes an ancestor background app", () =>
        {
            var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, boostTopo, BoostFixture());
            Require(plan.Source == CoreRankingSource.DcsLog && plan.RenderCores.SequenceEqual(boostTopo.RenderCores));
            var dcs = plan.Processes.Single(p => p.Category == "DCS");
            Require(dcs is { Running: true, NeedsAdministrator: false } && dcs.Action.Contains("all 16 CPUs"));
            var pi = plan.Processes.Single(p => p.Name == "pi_server");
            Require(pi is { Category: "VR runtime", Running: true, NeedsAdministrator: true });
            Require(plan.Processes.Single(p => p.Name == "PimaxClient").Running);
            Require(plan.Processes.Single(p => p.Name == "msedge") is { Category: "Background", Running: false });
            Require(plan.Notes.Any(n => n.Contains("Skipped background app msedge")));
            // The prefetch fix is an engine optimization now, no longer part of what CPU Boost does.
            Require(plan.Notes.All(n => !n.Contains("refetch", StringComparison.Ordinal)));
        });
        Test("Boost plan never moves Virtual Desktop's streamer or service on the Quest 3 VD route, even when listed", () =>
        {
            var fixture = BoostFixture() with { Processes = [.. BoostFixture().Processes, new(400, "VirtualDesktop.Streamer", 1, true), new(401, "VirtualDesktop.Service", 1, true)] };
            var vd = HeadsetRoute.WithQuest3Focus(new VrProfile { CpuBoost = true, Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, BoostMoveBackgroundApps = true, BoostBackgroundApps = ["VirtualDesktop.*"] });
            var plan = BoostPlanner.Compose(vd, boostTopo, fixture);
            Require(!plan.Processes.Any(p => p.Name.StartsWith("VirtualDesktop", StringComparison.Ordinal) && p.Running) && !plan.Processes.Any(p => p.Category == "VR runtime"), "nothing of VD is moved");
            Require(plan.Notes.Any(n => n.StartsWith("Meta Quest 3:")), "the plan says so");
            Require(BoostPlanner.IsProtectedName("VirtualDesktop.Streamer.exe", vd) && !BoostPlanner.IsProtectedName("VirtualDesktop.Streamer", vd with { Runtime = RuntimeKind.Pimax }), "protected on this route only");
            Require(ProfileValidation.Validate(vd).Any(i => i.Code == "boost-vd-stream" && i.Severity == IssueSeverity.Error), "validation refuses the listing");
            Require(!ProfileValidation.Validate(vd with { Runtime = RuntimeKind.Pimax }).Any(i => i.Code == "boost-vd-stream"), "other routes may list it");
        });
        Test("Boost plan leaves SteamVR compositor untouched on the Sboys route", () =>
        {
            var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true, Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None }, boostTopo, BoostFixture());
            Require(!plan.Processes.Any(p => p.Category == "VR runtime"));
            Require(plan.Notes.Any(n => n.Contains("SteamVR route")));
            // Nor when a background list names them.
            var running = BoostFixture() with { Processes = [.. BoostFixture().Processes, new(410, "vrserver", 1, true), new(411, "vrcompositor", 1, true)] };
            var listed = BoostPlanner.Compose(new VrProfile { CpuBoost = true, Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None, BoostMoveBackgroundApps = true, BoostBackgroundApps = ["vr*", "vrserver"] }, boostTopo, running);
            Require(!listed.Processes.Any(p => p.Name.StartsWith("vr", StringComparison.OrdinalIgnoreCase) && p.Running), "listed: " + string.Join(", ", listed.Processes.Select(p => p.Name)));
        });
        Test("Boost plan with no ranking only touches DCS priority", () =>
        {
            var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, CpuTopology.None("homogeneous fixture"), BoostFixture());
            Require(plan.Source == CoreRankingSource.None);
            Require(!plan.Processes.Any(p => p.Category is "VR runtime" or "Background"));
            Require(plan.Processes.Any(p => p.Category == "DCS"));
            Require(plan.Notes.Any(n => n.Contains("No CPU core ranking")));
        });
        Test("Boost plan ancestor walk collects the DCS parent chain", () =>
        {
            var snap = new BoostSnapshot(new List<BoostProcessFact> { new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true) }, 100);
            var ancestors = BoostPlanner.AncestorPids(snap);
            Require(ancestors.SetEquals(new[] { 50, 1 }) && !ancestors.Contains(100));
        });
        Test("Boost ledger records once, normalizes inherited masks, and matches by identity", () =>
        {
            var ledger = new BoostLedger();
            ulong all = 0xFFFF, vr = 0xFC00, bg = 0xF000; var ours = new[] { vr, bg };
            Require(ledger.TryRecord(10, "msedge", 123, all, "Normal", bg, "BelowNormal", all, ours, out var c1));
            Require(c1.OriginalAffinity == all && c1.OriginalPriority == "Normal" && c1.AppliedAffinity == bg);
            Require(!ledger.TryRecord(10, "msedge", 123, bg, "BelowNormal", bg, "BelowNormal", all, ours, out _));
            Require(ledger.Changes.Count == 1);
            Require(ledger.TryRecord(20, "child", 5, bg, "BelowNormal", bg, "BelowNormal", all, ours, out var c2));
            Require(c2.OriginalAffinity == all && c2.OriginalPriority == "Normal"); // inherited our mask -> real original is all CPUs
            Require(BoostLedger.SameProcess(c1, "msedge", 123) && !BoostLedger.SameProcess(c1, "msedge", 999) && !BoostLedger.SameProcess(c1, "other", 123));
        });
        Test("Boost CLI arguments parse and reject bad input", () =>
        {
            var a = BoostArguments.Parse(new[] { "--profile", "p.json", "--dcs-pid", "42", "--state", "s" });
            Require(a is { ProfilePath: "p.json", DcsPid: 42, StateRoot: "s", Error: null, Help: false });
            Require(BoostArguments.Parse(new[] { "--dcs-pid", "x" }).Error is not null);
            Require(BoostArguments.Parse(new[] { "--dcs-pid", "-3" }).Error is not null);
            Require(BoostArguments.Parse(new[] { "--profile" }).Error is not null);
            Require(BoostArguments.Parse(new[] { "--bogus" }).Error is not null);
            Require(BoostArguments.Parse(new[] { "--help" }).Help);
            Require(BoostArguments.Parse(Array.Empty<string>()) is { Error: null, Help: false, ProfilePath: null, DcsPid: null });
            Require(BoostArguments.Parse(new[] { "--dcs-exe", @"C:\DCS\bin\DCS.exe", "--dcs-log", @"C:\SG\DCS\Logs\dcs.log" }) is { DcsExecutable: @"C:\DCS\bin\DCS.exe", DcsLog: @"C:\SG\DCS\Logs\dcs.log", Error: null });
            Require(BoostArguments.Parse(new[] { "--dcs-exe" }).Error is not null && BoostArguments.Parse(new[] { "--dcs-log" }).Error is not null);
        });
        Test("Boost name matching honours * and ? anywhere, case-insensitively, with optional .exe", () =>
        {
            Require(BoostPlanner.MatchesProcessName("platform_runtime_*_service", "platform_runtime_VR4_service"));
            Require(BoostPlanner.MatchesProcessName("platform_runtime_*_service", "Platform_Runtime_x_Service.exe"));
            Require(!BoostPlanner.MatchesProcessName("platform_runtime_*_service", "platform_runtime_VR4_service_helper"));
            Require(BoostPlanner.MatchesProcessName("pi_?erver", "pi_server") && !BoostPlanner.MatchesProcessName("pi_?erver", "pi_serverx"));
            Require(BoostPlanner.MatchesProcessName("msedge.exe", "MSEDGE") && BoostPlanner.MatchesProcessName("msedge", "msedge.exe"));
            Require(BoostPlanner.MatchesProcessName("*edge*", "msedgewebview2") && BoostPlanner.MatchesProcessName("ms*", "ms"));
            Require(!BoostPlanner.MatchesProcessName("msedge", "msedgewebview2") && !BoostPlanner.MatchesProcessName("chrome", "chrom"));
            Require(BoostPlanner.MatchesProcessName("*", "anything") && BoostPlanner.MatchesProcessName("D*", "DCS"));
        });
        Test("Boost plan resolves a mid-pattern wildcard and never picks DCS or protected processes", () =>
        {
            var snap = new BoostSnapshot(new List<BoostProcessFact>
            {
                new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true),
                new(400, "platform_runtime_VR4_service", 1, true), new(500, "DcsVr.Cli", 1, true), new(600, "audiodg", 1, true),
            }, 100);
            var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true, BoostBackgroundApps = ["D*", "a*"] }, boostTopo, snap);
            Require(plan.Processes.Single(p => p.Name == "platform_runtime_*_service").Running, "mid-pattern wildcard matched");
            Require(plan.Processes.Single(p => p.Name == "D*") is { Running: false }, "D* never resolves to DCS or the helper");
            Require(plan.Processes.Single(p => p.Name == "a*") is { Running: false }, "a* never resolves to audiodg");
            Require(plan.Notes.Any(n => n.Contains("Skipped background app D*")));
        });
        Test("Boost validation refuses patterns that match protected processes or every process, and warns on High", () =>
        {
            var p = new VrProfile { CpuBoost = true };
            foreach (var pattern in new[] { "D*", "s*", "*team", "DCS_upd?ter", "audiodg", "DcsVr.Cli", "csrss.exe", "svc*", "*e*" })
                Require(ProfileValidation.Validate(p with { BoostBackgroundApps = [pattern] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), pattern);
            foreach (var pattern in new[] { "*", "**", "*.exe", "?*", "???" })
                Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = [pattern] }).Any(i => i.Code == "boost-app-wildcard" && i.Severity == IssueSeverity.Error), pattern);
            foreach (var pattern in new[] { "msedge*", "platform_runtime_*_service", "Spot?fy", "ms-teams" })
                Require(!ProfileValidation.Validate(p with { BoostBackgroundApps = [pattern], FreeVram = true, FreeVramApps = [pattern] }).Any(i => i.Severity == IssueSeverity.Error && i.Code.StartsWith("boost")), pattern);
            var high = ProfileValidation.Validate(p with { BoostDcsPriority = BoostPriority.High });
            Require(high.Any(i => i is { Code: "boost-high-priority", Severity: IssueSeverity.Warning } && i.Message == "High priority can starve the headset, audio and input when DCS uses every core. Above normal is recommended."));
            Require(!high.Any(i => i.Code.StartsWith("boost") && i.Severity == IssueSeverity.Error));
            Require(!ProfileValidation.Validate(p).Any(i => i.Code == "boost-high-priority"));
        });
        Test("Boost ledger keys by PID and start time and re-records a recycled PID", () =>
        {
            var ledger = new BoostLedger();
            ulong all = 0xFFFF, bg = 0xC000; var ours = new[] { 0x0F00UL, bg };
            Require(ledger.TryRecord(10, "msedge", 100, all, "Normal", bg, "BelowNormal", all, ours, out _) && ledger.Contains(10, 100));
            Require(!ledger.TryRecord(10, "msedge", 100, bg, "BelowNormal", bg, "BelowNormal", all, ours, out _));
            Require(ledger.TryRecord(10, "chrome", 200, 0x00FF, "High", bg, "BelowNormal", all, ours, out var recycled), "a new process with the same PID is recorded");
            Require(recycled is { Name: "chrome", StartTicks: 200, OriginalAffinity: 0x00FF, OriginalPriority: "High" });
            Require(ledger.Changes.Count == 1 && !ledger.Contains(10, 100) && ledger.Contains(10, 200));
        });
        Test("Boost attach follows the Steam self-restart and never picks a young or foreign DCS", () =>
        {
            var now = new DateTime(2026, 10, 4, 12, 0, 0);
            var min = TimeSpan.FromSeconds(20);
            const string exe = @"C:\Games\DCS World\bin\DCS.exe";
            var first = new DcsCandidate(111, now.AddSeconds(-5), exe);
            var restarted = new DcsCandidate(222, now.AddSeconds(-30), exe);
            var foreign = new DcsCandidate(333, now.AddMinutes(-10), @"D:\Other\bin\DCS.exe");
            Require(BoostAttach.Choose([first], 111, exe, min, now) is null, "the hinted DCS is too young");
            Require(BoostAttach.Choose([first with { StartTime = now.AddSeconds(-25) }], 111, exe, min, now) == 111);
            Require(BoostAttach.Choose([restarted], 111, exe, min, now) == 222, "hint exited: the restarted DCS from the same executable");
            Require(BoostAttach.Choose([restarted with { StartTime = now.AddSeconds(-3) }], 111, exe, min, now) is null, "the restarted DCS must also run long enough");
            Require(BoostAttach.Choose([foreign], 111, exe, min, now) is null, "another installation is never chosen");
            Require(BoostAttach.Choose([foreign with { ImagePath = null }], 111, exe, min, now) is null, "an unreadable path is not trusted");
            Require(BoostAttach.Choose([foreign, restarted], 222, exe, min, now) == 222, "a live hint wins");
            Require(BoostAttach.Choose([foreign], null, null, min, now) == 333, "no hint and no executable: any DCS");
            // GitHub #62 / REVIEW_R1 #5: a dedicated server DCS.exe from the same executable, older than the game, is never chosen.
            var server = new DcsCandidate(444, now.AddMinutes(-30), exe, Server: true);
            Require(BoostAttach.Choose([server, restarted], 111, exe, min, now) == 222 && BoostAttach.Choose([server], 111, exe, min, now) is null
                && BoostAttach.Choose([server], null, null, min, now) is null && BoostAttach.Choose([server], 444, exe, min, now) is null, "a dedicated server is never the game");
            Require(BoostAttach.Choose([], 111, exe, min, now) is null);
        });
        Test("Boost topology is limited to the system mask and skips affinity with several processor groups", () =>
        {
            var multi = CpuTopology.LimitToSystem(boostTopo, processorGroups: 2, systemMask: ulong.MaxValue, processorCount: 128);
            Require(!multi.HasRanking && multi.Source == CoreRankingSource.None && multi.Description.Contains("processor groups") && multi.LogicalCount == 128);
            Require(!CpuTopology.LimitToSystem(boostTopo, 1, 0, 72).HasRanking, "more than 64 logical CPUs");
            var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, multi, BoostFixture());
            Require(plan.Notes.Any(n => n.Contains("processor groups")) && !plan.Processes.Any(p => p.Category is "VR runtime" or "Background"));
            Require(plan.Processes.Single(p => p.Category == "DCS").Action.Contains("affinity unchanged"));
            var exact = CpuTopology.LimitToSystem(boostTopo, 1, 0xFFFF, 16);
            Require(exact.HasRanking && exact.AllCpusMask == 0xFFFF && exact.LogicalCount == 16 && exact.BackgroundCores.SequenceEqual(new[] { 14, 15 }));
            var partial = CpuTopology.LimitToSystem(boostTopo, 1, 0x3FFF, 14); // CPUs 14 and 15 unavailable to this PC
            Require(!partial.HasRanking && partial.AllCpusMask == 0x3FFF, "background cores outside the system mask give no ranking");
            var trimmed = CpuTopology.LimitToSystem(boostTopo, 1, 0xFFF3, 14); // render CPUs 2 and 3 unavailable
            Require(trimmed.HasRanking && !trimmed.RenderCores.Contains(2) && !trimmed.RenderCores.Contains(3) && trimmed.RenderCores.Contains(4) && trimmed.LogicalCount == 14);
        });
        Test("Boost reads dcs.log while DCS holds it open for writing, and only its head", () =>
        {
            var log = PathPolicy.UnderRoot(root, "boost-log/Logs/dcs.log"); Directory.CreateDirectory(Path.GetDirectoryName(log)!);
            using (var writer = new FileStream(log, FileMode.Create, FileAccess.Write, FileShare.Read))
            {
                var bytes = Encoding.UTF8.GetBytes(Ryzen9800X3DCpuInfo + new string('x', 100_000)); writer.Write(bytes); writer.Flush();
                Throws<IOException>(() => File.ReadAllText(log)); // the old read: sharing violation while DCS writes
                var head = CpuTopology.ReadLogHead(log);
                Require(head.Length == CpuTopology.LogHeadBytes && head.StartsWith("CPU cores: 8"));
                var detected = CpuTopology.Detect(log);
                Require(detected.Source == CoreRankingSource.DcsLog || Environment.ProcessorCount < 16 || Environment.ProcessorCount > 64, detected.Description);
            }
            Require(BoostRuntime.DcsLogFromOptions(@"C:\Users\x\Saved Games\DCS.openbeta\Config\options.lua") == @"C:\Users\x\Saved Games\DCS.openbeta\Logs\dcs.log");
            Require(BoostRuntime.DcsLogFromOptions(null) is null);
        });
        Test("Boost helper command passes the DCS executable and log, hidden when elevated", () =>
        {
            foreach (var elevated in new[] { false, true })
            {
                var prefix = "boost-start/" + elevated;
                var exe = Make(prefix + "/install/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/sg/DCS/Config/options.lua", Lua);
                var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
                var cli = Make(prefix + "/cli/DcsVr.Cli.exe", "Never execute this fixture");
                var service = new ControlService(root, Path.Combine(root, prefix, "state"));
                var profile = new VrProfile { CpuBoost = true, BoostPrefetch = PrefetchFix.Off, BoostElevated = elevated };
                service.Apply(service.Preview(profile, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
                var start = service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli))!;
                var args = start.ArgumentList.ToList();
                string? After(string option) { var i = args.IndexOf(option); return i >= 0 && i + 1 < args.Count ? args[i + 1] : null; }
                Require(start.FileName == cli && args[0] == "boost" && After("--dcs-pid") == "4242");
                Require(After("--dcs-exe") == exe, "launched executable passed");
                Require(After("--dcs-log") == Path.GetFullPath(Path.Combine(root, prefix, "sg", "DCS", "Logs", "dcs.log")), "log next to the applied options.lua");
                Require(elevated ? start is { UseShellExecute: true, Verb: "runas", WindowStyle: ProcessWindowStyle.Hidden } : start is { UseShellExecute: false, CreateNoWindow: true });
                Require(BoostArguments.Parse(args.Skip(1).ToArray()) is { Error: null, DcsPid: 4242 } parsed && parsed.DcsExecutable == exe);
                Require(service.RestoreOriginals().Complete);
            }
        });

        Test("Launch in 2D starts the boost helper as for a monitor profile: CPU Boost and Free VRAM stay, monitor mode and Tobii pause do not", () =>
        {
            var exe = Make("boost-2d/install/bin/DCS.exe", "Never execute this fixture"); var options = Make("boost-2d/sg/DCS/Config/options.lua", Lua);
            var runtime = Make("boost-2d/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("boost-2d/runtime.dll", "Never load this fixture");
            var cli = Make("boost-2d/cli/DcsVr.Cli.exe", "Never execute this fixture");
            var service = new ControlService(root, Path.Combine(root, "boost-2d", "state"));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            // CPU Boost with the desktop Tobii pause: the VR start is elevated for the pause; the 2D start leaves it out and is not.
            service.Apply(service.Preview(new VrProfile { CpuBoost = true, BoostPrefetch = PrefetchFix.Off, PauseTobiiDesktop = true }, inventory));
            var vr = service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli))!; var flat = service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli), in2D: true)!;
            Require(vr.Verb == "runas" && !vr.ArgumentList.Contains(BoostArguments.MonitorOption), "VR: elevated for the Tobii pause, no --monitor");
            Require(flat is { UseShellExecute: false, CreateNoWindow: true } && flat.ArgumentList.Contains(BoostArguments.MonitorOption), "2D: not elevated, --monitor");
            Require(BoostArguments.Parse(flat.ArgumentList.Skip(1).ToArray()) is { Error: null, Monitor: true, DcsPid: 4242 }, "the helper reads --monitor");
            Require(BoostArguments.Parse(vr.ArgumentList.Skip(1).ToArray()) is { Error: null, Monitor: false }, "and not without it");
            // Only the flight monitor mode: nothing for the helper to do on the monitor, so none starts.
            service.Apply(service.Preview(new VrProfile { LowerMonitor = true, BoostPrefetch = PrefetchFix.Off }, inventory));
            Require(service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli)) is not null && service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli), in2D: true) is null, "monitor mode only: no helper in 2D");
            Require(service.RestoreOriginals().Complete);
        });

        Test("Desktop Tobii pause: only the desktop tracker's services, never the headset's; the helper starts elevated for it", () =>
        {
            // Service names and image paths as installed on the test PC (Tobii Experience 4.72, Eye Tracker 5, Pimax Crystal Super).
            Require(TobiiDesktop.IsDesktopService("Tobii Service", @"""C:\Program Files\Tobii\Tobii EyeX\Tobii.Service.exe"" -WaitForEULA=0"));
            Require(TobiiDesktop.IsDesktopService("TobiiIS5LEYETRACKER5", @"C:\WINDOWS\System32\DriverStore\FileRepository\eyetracker5.inf_amd64_a\platform_runtime_IS5LEYETRACKER5_service.exe"));
            Require(!TobiiDesktop.IsDesktopService("Tobii VR4PIMAXP3B Platform Runtime", @"C:\Program Files\Pimax\Runtime\EyeTrackingServer\platform_runtime\platform_runtime_VR4PIMAXP3B_service.exe"), "the headset's runtime is never paused");
            Require(!TobiiDesktop.IsDesktopService("TobiiXR5", @"C:\Somewhere\platform_runtime_XR5EYECHIP_WIN10_x64.exe"));
            Require(!TobiiDesktop.IsDesktopService("TobiiGeneric", @"C:\WINDOWS\System32\DriverStore\FileRepository\tobii_generic.inf_amd64_8\TobiiVirtualDevice.exe"));
            Require(!TobiiDesktop.IsDesktopService("Tobii Service", @"C:\Program Files\Pimax\Tobii.Service.exe") && !TobiiDesktop.IsDesktopService("Other Service", @"C:\x\platform_runtime_IS5.exe"));
            var on = new VrProfile { PauseTobiiDesktop = true };
            Require(on.UsesBoostHelper && on.BoostHelperElevated && !new VrProfile().BoostHelperElevated && new VrProfile { CpuBoost = true, BoostElevated = true }.BoostHelperElevated);
            var prefix = "boost-start/tobii";
            var exe = Make(prefix + "/install/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/sg/DCS/Config/options.lua", Lua);
            var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
            var cli = Make(prefix + "/cli/DcsVr.Cli.exe", "Never execute this fixture");
            var service = new ControlService(root, Path.Combine(root, prefix, "state"));
            service.Apply(service.Preview(on with { QuadViews = QuadProvider.None }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
            Require(service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli)) is { UseShellExecute: true, Verb: "runas" }, "Tobii pause alone starts the helper elevated");
            Require(service.RestoreOriginals().Complete);
        });
        Test("Free VRAM closes only listed programs, never DCS, its ancestors, launchers or protected processes", () =>
        {
            var snapshot = VramFixture();
            var excluded = new HashSet<int>(BoostPlanner.AncestorPids(snapshot)) { 100 };
            var pids = FreeVram.Targets(snapshot, new VrProfile().FreeVramApps, excluded).Select(t => t.Pid).Order().ToArray();
            Require(pids.SequenceEqual([10, 11, 20, 21, 30, 40]), string.Join(",", pids)); // msedgewebview2 is not msedge
            var hostile = FreeVram.Targets(snapshot, ["D*", "s*", "*team", "dwm", "audio*", "explorer", "nv*"], excluded).Select(t => t.Name).ToArray();
            Require(hostile.SequenceEqual(["NVIDIA Overlay", "NVIDIA Overlay", "nvcontainer"]), "only unprotected processes match: " + string.Join(",", hostile));
            var steamParent = snapshot with { Processes = [.. snapshot.Processes.Select(p => p.Pid == 100 ? p with { ParentPid = 20 } : p)] };
            var ancestors = new HashSet<int>(BoostPlanner.AncestorPids(steamParent)) { 100 };
            Require(!FreeVram.Targets(steamParent, ["msedge"], ancestors).Any(t => t.Pid == 20), "a listed program that started DCS is never closed");
            Require(new VrProfile().FreeVramApps.SequenceEqual(VrProfile.DefaultFreeVramApps) && !VrProfile.DefaultFreeVramApps.Any(n => n.Contains("Discord", StringComparison.OrdinalIgnoreCase) || n.Contains("obs", StringComparison.OrdinalIgnoreCase)));
            var p = new VrProfile { FreeVram = true };
            Require(!ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error), "the default list is valid");
            foreach (var bad in new[] { "DCS", "steam", "explorer", "D*", "dwm" })
                Require(ProfileValidation.Validate(p with { FreeVramApps = [bad] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), bad);
            Require(ProfileValidation.Validate(p with { FreeVramApps = ["*"] }).Any(i => i.Code == "boost-app-wildcard"));
            Require(!ProfileValidation.Validate(new VrProfile { FreeVramApps = ["steam"] }).Any(i => i.Code.StartsWith("boost")), "the list is checked only when the feature is on");
            Require(new VrProfile { FreeVram = true }.UsesBoostHelper && new VrProfile { LowerMonitor = true }.UsesBoostHelper && !new VrProfile { SmallDcsWindow = true }.UsesBoostHelper && !new VrProfile().UsesBoostHelper);
        });
        Test("Lower the monitor: a display that reports 59 Hz after 60 was set gets its mode back", () =>
        {
            var displays = new FakeDisplays { Tv = true }; var original = displays.Mode; var marker = Path.Combine(root, "display-tv", "marker.json"); Directory.CreateDirectory(Path.GetDirectoryName(marker)!);
            var session = new FlightDisplay(displays, marker);
            session.Apply(new(1920, 1080, 60)); Require(displays.Mode.Refresh == 59 && displays.Mode != original);
            var back = session.Restore(); Require(displays.Mode == original && !File.Exists(marker), "after the flight: " + back);
            // The helper was ended: the next start puts it back from the marker.
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60));
            back = FlightDisplay.RestoreLeftover(displays, marker); Require(displays.Mode == original && !File.Exists(marker), "from the marker: " + back);
        });
        Test("What Boost will do shows each program's approximate VRAM and the total it would free", () =>
        {
            var memory = new Dictionary<int, long> { [10] = 1200L << 20, [11] = 180L << 20, [20] = 120L << 20, [30] = 250L << 20, [100] = 9000L << 20, [60] = 4000L << 20 };
            var plan = BoostPlanner.Compose(new VrProfile(), boostTopo, VramFixture(), memory, new FakeDisplays());
            var overlay = plan.FreeVram!.Single(v => v.Name == "NVIDIA Overlay");
            Require(overlay is { Processes: 2, DedicatedBytes: 1380L << 20, NeedsAdministrator: false, Skipped: false });
            Require(plan.FreeVram!.Single(v => v.Name == "RazerCortex") is { Processes: 1, NeedsAdministrator: true, DedicatedBytes: 0 });
            Require(plan.FreeVram!.Single(v => v.Name == "ChatGPT") is { Processes: 0 });
            Require(plan.FreeVramBytes == (1380L + 120 + 250) << 20, "DCS and dwm are never counted: " + plan.FreeVramBytes);
            Require(BoostPlanner.Compose(new VrProfile(), boostTopo, VramFixture()).FreeVramBytes is null, "no counters, no total");
            Require(plan.Monitor is { Device: @"\\.\DISPLAY1", Offered: true } && plan.Monitor.Current == new DisplayMode(3840, 2160, 144) && plan.Monitor.Flight == new DisplayMode(1920, 1080, 60));
            Require(plan.SmallWindow!.Contains("graphics.width = 1280") && !plan.Processes.Any(p => p.Category == "Close"));
            var odd = BoostPlanner.Compose(new VrProfile { FlightDisplayWidth = 1366, FlightDisplayHeight = 768, FlightDisplayRefresh = 59 }, boostTopo, VramFixture(), memory, new FakeDisplays());
            Require(odd.Monitor is { Offered: false } && odd.Monitor.Note.Contains("does not report"));
        });
        Test("Free VRAM reopens each program once, as it was started, and never its helpers or what is running again", () =>
        {
            const string edge = @"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", overlay = @"C:\Program Files\NVIDIA Corporation\NVIDIA App\CEF\NVIDIA Overlay.exe";
            const string razer = @"C:\Program Files\Razer\RazerAppEngine\app-4.0.827\RazerAppEngine.exe", hue = @"C:\Program Files\Hue Sync\HueSync.exe";
            var closed = new List<ClosedProcess>
            {
                new(20, 1, "msedge", edge, $"\"{edge}\" --profile-directory=Default"),
                new(21, 20, "msedge", edge, $"\"{edge}\" --type=renderer --lang=en-US"),
                new(23, 999, "msedge", edge, $"\"{edge}\" --type=crashpad-handler"), // a helper whose parent was not closed
                new(10, 9, "NVIDIA Overlay", overlay, $"\"{overlay}\""),
                new(30, 1, "HueSync", hue, $"\"{hue}\" "),
                new(31, 1, "HueSync", hue, $"\"{hue}\""), // a second instance with the same command line: started once
                new(50, 77, "RazerAppEngine", razer, " --url-params=apps=synapse,chroma-app --launch-force-hidden=synapse,chroma-app --autoStart=1"),
                new(60, 1, "RazerCortex", null, null), // unreadable (elevated): never started blindly
            };
            var targets = FreeVram.ReopenTargets(closed, runningImages: [overlay]); // NVIDIA App started its overlay again
            Require(targets.Count == 3, string.Join(" | ", targets));
            Require(targets[0] == new ReopenTarget("msedge", edge, "--profile-directory=Default"));
            Require(targets[1] == new ReopenTarget("HueSync", hue, ""));
            Require(targets[2] == new ReopenTarget("RazerAppEngine", razer, "--url-params=apps=synapse,chroma-app --launch-force-hidden=synapse,chroma-app --autoStart=1"), "a command line without the program is all arguments");
            Require(FreeVram.Arguments("msedge.exe --new-window", edge) == "--new-window" && FreeVram.Arguments("msedge --new-window", edge) == "--new-window");
            Require(FreeVram.Arguments($"{hue}", hue) == "" && FreeVram.Arguments(null, hue) == "" && FreeVram.Arguments("\"unterminated", hue) == "\"unterminated");
            Require(FreeVram.IsHelperProcess("--type=gpu-process") && FreeVram.IsHelperProcess("x \"--type=utility\"") && !FreeVram.IsHelperProcess("--typeface=x"));
            Require(FreeVram.ReopenTargets([], []).Count == 0);
            // Edge kept in the background (no visible window) comes back in the background, not as a new browser window.
            var background = FreeVram.ReopenTargets([new(20, 1, "msedge", edge, $"\"{edge}\" --profile-directory=Default", HadWindow: false), new(21, 20, "msedge", edge, $"\"{edge}\" --type=renderer")], []);
            Require(background.Single() == new ReopenTarget("msedge", edge, "--profile-directory=Default --no-startup-window"), string.Join(" | ", background));
            // A windowless program that is not a browser (no helper processes) starts with its own arguments only.
            Require(FreeVram.ReopenTargets([new(30, 1, "HueSync", hue, $"\"{hue}\" -silent", HadWindow: false)], []).Single().Arguments == "-silent");
        });
        Test("A profile with the old close list keeps closing those apps through Free VRAM", () =>
        {
            var json = JsonData.Serialize(new VrProfile { CpuBoost = true }).Replace("\"boostCloseApps\": []", "\"boostCloseApps\": [\"notepad\", \"Spotify\"]");
            var node = System.Text.Json.Nodes.JsonNode.Parse(json)!.AsObject();
            foreach (var key in new[] { "freeVram", "freeVramApps", "freeVramReopen", "freeVramForce" }) node.Remove(key);
            var migrated = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            Require(migrated is { FreeVram: true, FreeVramForce: true, FreeVramReopen: false } && migrated.FreeVramApps.SequenceEqual(["notepad", "Spotify"]) && migrated.BoostCloseApps.Count == 0);
            node["cpuBoost"] = false;
            Require(JsonData.Deserialize<VrProfile>(node.ToJsonString()) is { FreeVram: false }, "the old list did nothing without CPU Boost");
            var current = JsonData.Deserialize<VrProfile>(JsonData.Serialize(new VrProfile { FreeVram = true }));
            Require(current is { FreeVram: true, FreeVramReopen: true, FreeVramForce: false } && current == new VrProfile { FreeVram = true }, "new profiles round-trip unchanged");
        });
        Test("Monitor mode: set for the flight only, put back exactly, kept when the user changed it, and recovered after a crash", () =>
        {
            var marker = Path.Combine(root, "display/boost/display-mode.json");
            var displays = new FakeDisplays();
            var original = displays.Current(@"\\.\DISPLAY1")!;
            var session = new FlightDisplay(displays, marker);
            Require(session.Apply(new(1920, 1080, 60)).Contains("-> 1920×1080 at 60 Hz") && displays.Mode.Mode == new DisplayMode(1920, 1080, 60) && File.Exists(marker));
            Require(displays.Mode with { Width = 3840, Height = 2160, Refresh = 144 } == original, "depth and position are kept");
            Require(session.Apply(new(1280, 720, 60)).Contains("already changed") && displays.Sets == 1, "applied once");
            Require(session.Restore()!.Contains("back to 3840×2160 at 144 Hz") && displays.Mode == original && !File.Exists(marker));
            Require(session.Restore() is null && displays.Sets == 2, "restored once");
            // Unsupported and unchanged modes are never set.
            Require(new FlightDisplay(displays, marker).Apply(new(1366, 768, 59)).Contains("does not report") && displays.Sets == 2 && !File.Exists(marker));
            Require(new FlightDisplay(displays, marker).Apply(new(3840, 2160, 144)).Contains("nothing changed") && displays.Sets == 2);
            // Windows refuses the mode: nothing is recorded.
            displays.Refuse = true; Require(new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)).Contains("refused") && !File.Exists(marker) && displays.Mode == original); displays.Refuse = false;
            // The user picked another mode during the flight: it is kept.
            var kept = new FlightDisplay(displays, marker); kept.Apply(new(1920, 1080, 60));
            displays.Mode = displays.Mode with { Width = 2560, Height = 1440, Refresh = 120 };
            Require(kept.Restore()!.Contains("left as it is") && displays.Mode.Mode == new DisplayMode(2560, 1440, 120) && !File.Exists(marker));
            // The helper was ended after the change: the marker sets it back at the next start, once.
            displays.Mode = original;
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60));
            Require(File.Exists(marker) && JsonData.Deserialize<DisplayMarker>(File.ReadAllText(marker)) is { Device: @"\\.\DISPLAY1", Applied: { Width: 1920 } } m && m.Previous == original);
            Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("back to") && displays.Mode == original && !File.Exists(marker));
            Require(FlightDisplay.RestoreLeftover(displays, marker) is null, "no marker, nothing to do");
            // After a restart Windows already shows the saved mode: the marker is only removed.
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)); displays.Mode = original; var sets = displays.Sets;
            Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("not the flight mode") && displays.Sets == sets && !File.Exists(marker));
            // Setting the exact mode back fails: the registry mode is used, and the marker stays when that fails too.
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)); displays.Refuse = true;
            Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("could not be set back") && File.Exists(marker));
            displays.Refuse = false; displays.RefuseExact = true;
            Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("back to") && displays.Resets == 1 && displays.Mode == original && !File.Exists(marker));
            var stateRoot = Path.Combine(root, "display");
            Require(Path.GetFullPath(BoostRuntime.DisplayMarkerPath(stateRoot)) == Path.GetFullPath(marker) && BoostRuntime.RestoreLeftoverDisplay(stateRoot, displays) is null, "the app start restore reads the helper's marker");
            Require(ProfileValidation.Validate(new VrProfile { LowerMonitor = true, FlightDisplayWidth = 100 }).Any(i => i.Code == "monitor-mode") && !ProfileValidation.Validate(new VrProfile { LowerMonitor = true }).Any(i => i.Code == "monitor-mode"));
        });
        Test("CPU Boost: processes changed by a helper that was ended are restored at the next start, only the same process", () =>
        {
            var state = PathPolicy.UnderRoot(root, "boost-ledger/state"); Directory.CreateDirectory(Path.Combine(state, "boost"));
            using var self = Process.GetCurrentProcess();
            var before = self.PriorityClass;
            try
            {
                self.PriorityClass = ProcessPriorityClass.BelowNormal;
                var start = self.StartTime.Ticks; var affinity = (ulong)(long)self.ProcessorAffinity;
                // What a helper recorded before it was ended: this process, and one whose PID came back as another process.
                var ledger = new[] { new BoostChange(self.Id, self.ProcessName, start, affinity, "Normal", affinity, "BelowNormal"),
                                     new BoostChange(self.Id, self.ProcessName, start - 1, affinity, "High", affinity, "BelowNormal") };
                AtomicFile.WriteText(BoostRuntime.LedgerPath(state), JsonData.Serialize(ledger));
                Require(BoostRuntime.RestoreLeftoverProcesses(state) == 1, "Only the same process (PID and start time) is restored");
                self.Refresh();
                Require(self.PriorityClass == ProcessPriorityClass.Normal, "Its original priority is back");
                Require(!File.Exists(BoostRuntime.LedgerPath(state)) && BoostRuntime.RestoreLeftoverProcesses(state) is null, "The record is gone; a second start does nothing");
            }
            finally { self.PriorityClass = before; }
        });
        Test("Pimax eye tracking is found by its service's prefix (the name carries the headset model)", () =>
        {
            // The default probe's matcher over a fixed process list.
            Func<string, bool> Running(params string[] names) => pattern => DetectionSources.AnyMatches(pattern, names);
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [] };
            var p = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed };
            var eyes = SetupDetection.Detect(p, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_VR4PIMAXP3B_service") });
            Require(eyes.Profile.Gaze == GazeMode.EyeTracked, "Crystal: platform_runtime_VR4PIMAXP3B_service");
            Require(SetupDetection.Detect(p, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_XR5EYECHIP_WIN10_x64") }).Profile.Gaze == GazeMode.EyeTracked);
            Require(SetupDetection.Detect(p with { Gaze = GazeMode.EyeTracked }, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_IS5LEYETRACKER5_service") }).Profile.Gaze == GazeMode.Fixed, "a desktop Tobii is not the headset's");
            Require(!Running("vrserver_helper")("vrserver") && Running("PiService")("PiService"), "names without a wildcard stay exact");
        });
        Test("Flight helpers never close or move another signed-in user's programs; services are confined only", () =>
        {
            var snapshot = new BoostSnapshot([new(10, "msedge", 1, true, 1), new(11, "msedge", 1, true, 2), new(12, "msedge", 1, true, 0), new(13, "msedge", 1, true, -1)], null, OwnSession: 1);
            Require(FreeVram.Targets(snapshot, ["msedge"], new HashSet<int>()).Select(t => t.Pid).SequenceEqual([10]), "only this session's programs are closed");
            Require(FreeVram.Describe(snapshot, ["msedge"], new HashSet<int>(), null).Single().Processes == 1);
            Require(snapshot.Processes.Where(p => !snapshot.OtherSession(p, services: true)).Select(p => p.Pid).SequenceEqual([10, 12]), "a service may be confined");
            Require(FreeVram.Targets(snapshot with { OwnSession = null }, ["msedge"], new HashSet<int>()).Count == 4, "a fixture without sessions filters nothing");
        });
        Test("Boost ledger records processes a confined program started, so the restore gives them all CPUs", () =>
        {
            var ledger = new BoostLedger();
            ulong all = 0xFFFF, bg = 0xF000; var ours = new[] { 0xFC00UL, bg };
            Require(ledger.TryRecord(10, "msedge", 100, all, "Normal", bg, "BelowNormal", all, ours, out _));
            Require(ledger.TryRecordInherited(11, "msedge", 150, 10, bg, "BelowNormal", all));
            Require(ledger.Changes.Single(c => c.Pid == 11) is { OriginalAffinity: 0xFFFF, OriginalPriority: "Normal", AppliedAffinity: 0xF000, AppliedPriority: "BelowNormal" });
            Require(ledger.TryRecordInherited(12, "helper", 160, 10, 0x00FF, "BelowNormal", all), "priority alone was inherited");
            Require(ledger.Changes.Single(c => c.Pid == 12) is { OriginalAffinity: 0x00FF, OriginalPriority: "Normal" });
            Require(ledger.TryRecordInherited(13, "grandchild", 170, 11, bg, "Normal", all), "a child's own child");
            Require(!ledger.TryRecordInherited(11, "msedge", 150, 10, bg, "BelowNormal", all), "recorded once");
            Require(!ledger.TryRecordInherited(14, "own", 180, 10, 0x00FF, "High", all), "set by the program itself: left alone");
            Require(!ledger.TryRecordInherited(15, "older", 50, 10, bg, "BelowNormal", all), "started before the recorded parent: a recycled PID");
            Require(!ledger.TryRecordInherited(16, "orphan", 200, 99, bg, "BelowNormal", all), "parent not recorded");
        });
        Test("Programs Free VRAM closed are reopened once after a helper that was ended", () =>
        {
            var app = Make("free-vram-leftover/Fixture Reopen App.exe", "");
            var path = Path.Combine(root, "free-vram-leftover/boost/closed.json"); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            AtomicFile.WriteText(path, JsonData.Serialize(new[] { new ClosedProcess(500, 1, "Fixture Reopen App", app, "\"" + app + "\" --minimized", true), new ClosedProcess(501, 500, "Fixture Reopen App", app, "\"" + app + "\" --type=renderer", false) }));
            var started = new List<ReopenTarget>();
            var done = BoostRuntime.ReopenClosedFile(path, target => { started.Add(target); return null; });
            Require(started.Count == 1 && started[0].Arguments == "--minimized" && started[0].ImagePath == app, "the program, with its own arguments; never its helper");
            Require(done is { Count: 1 } && !done[0].Contains("--minimized") && !File.Exists(path), "logged without arguments; the record is gone");
            Require(BoostRuntime.ReopenClosedFile(path, _ => throw new Exception("started twice")) is null, "once only");
            Require(BoostRuntime.ClosedPath(root) == Path.Combine(root, "boost", "closed.json"));
        });
        Test("Pause the desktop Tobii: a service that takes longer to stop is started again after the flight; one that refused is not", () =>
        {
            // Fixture services only: "slow" stays STOP_PENDING past the wait, "refused" answers access denied, "off" did not run.
            var states = new Dictionary<string, string> { ["quick"] = "RUNNING", ["slow"] = "RUNNING", ["refused"] = "RUNNING", ["off"] = "STOPPED" }; var asked = new List<string>();
            (int, string) Sc(string verb, string service) { asked.Add(verb + " " + service); if (service == "refused") return (5, "Access is denied."); states[service] = service == "slow" ? "STOP_PENDING" : "STOPPED"; return (0, ""); }
            var (stopped, errors) = TobiiDesktop.Pause([.. states.Keys], s => states[s], Sc, TimeSpan.FromMilliseconds(300));
            Require(stopped.SequenceEqual(["quick", "slow"]), "started again after the flight: " + string.Join(", ", stopped));
            Require(errors.Count == 2 && errors[0].StartsWith("Stop slow: still not STOPPED") && errors[1] == "Stop refused: Access is denied.", string.Join(" | ", errors));
            Require(asked.SequenceEqual(["stop quick", "stop slow", "stop refused"]), string.Join(", ", asked));
        });
        Test("A desktop Tobii left stopped is offered to the pilot, with an elevated CLI resume", () =>
        {
            var state = Path.Combine(root, "tobii-left"); Make("tobii-left/boost/" + TobiiDesktop.MarkerFile, "[\"Fixture Tobii Absent\"]");
            // A marker whose services are no longer installed (the Tobii software was uninstalled): nothing to start, never
            // offered, and the marker goes (unless a helper runs, which never lets the app judge it).
            var helper = BoostRuntime.HelperRunning();
            Require(!BoostRuntime.TobiiLeftPaused(state) && File.Exists(BoostRuntime.TobiiMarkerPath(state)) == helper, "a marker naming only uninstalled services");
            Require(!BoostRuntime.TobiiLeftPaused(Path.Combine(root, "tobii-none")));
            var cli = Make("tobii-cli/DcsVr.Cli.exe", "");
            var start = BoostRuntime.TobiiResumeStart(state, Path.GetDirectoryName(cli));
            Require(start is { Verb: "runas", UseShellExecute: true } && start.ArgumentList.SequenceEqual(["tobii-resume", "--state", state]));
            Require(BoostRuntime.TobiiResumeStart(state, Path.Combine(root, "no-cli")) is null);
        });
        Test("While DCS runs, the CPU Boost page lists no processes and reads no GPU counters: it shows what was read before", () =>
        {
            int captures = 0, counters = 0; var clock = new DateTimeOffset(2026, 12, 8, 18, 42, 0, TimeSpan.Zero); var readBefore = clock;
            var snapshot = new BoostSnapshot([new(1, "explorer", 0, true), new(300, "PimaxClient", 1, true), new(400, "obs64", 1, true)], null);
            var reader = new BoostPlanReader(() => { captures++; return snapshot; }, () => { counters++; return new Dictionary<int, long> { [400] = 512L << 20 }; }, () => null, () => clock);
            var profile = new VrProfile { CpuBoost = true, FreeVram = true, FreeVramApps = ["obs64"] };
            // The app opened in flight: nothing read, and the page says so.
            var opened = reader.Describe(profile, null, dcsRunning: true);
            Require(captures == 0 && counters == 0 && opened is { DcsRunning: true, ReadAt: null } && opened.Plan.FreeVram!.Single().Processes == 0, "opened in flight: nothing read");
            var before = reader.Describe(profile, null, dcsRunning: false);
            Require(captures == 1 && counters == 1 && before is { DcsRunning: false, ReadAt: null } && before.Plan.FreeVramBytes == 512L << 20, "before the flight: read now");
            clock = clock.AddMinutes(30);
            for (var i = 0; i < 3; i++)
            {
                var flight = reader.Describe(profile, null, dcsRunning: true);
                Require(captures == 1 && counters == 1 && flight.ReadAt == readBefore && flight.Plan.FreeVramBytes == 512L << 20
                    && flight.Plan.Processes.Single(p => p.Name == "PimaxClient").Running, "in flight: the figures from before it started, nothing read");
            }
            var after = reader.Describe(profile, null, dcsRunning: false);
            Require(captures == 2 && counters == 2 && after.ReadAt is null, "after the flight: read again");
        });
        Test("CPU Boost status.json is written only when what it says changes, and still atomically", () =>
        {
            var path = Path.Combine(root, "boost-status/status.json"); var file = new BoostStatusFile(path);
            var status = new BoostStatus { State = "active", DcsPid = 42, Changed = ["DCS (PID 42): priority High"] };
            Require(file.Write(status) && File.Exists(path), "the first status");
            var text = File.ReadAllText(path);
            Require(!file.Write(status with { UpdatedAt = status.UpdatedAt.AddSeconds(15) }) && File.ReadAllText(path) == text, "the same status 15 s later: not written");
            Require(file.Write(status with { Changed = ["DCS (PID 42): priority High", "pi_server (PID 7): High, affinity 0xF"] }) && File.ReadAllText(path).Contains("pi_server", StringComparison.Ordinal), "a change is written");
            Require(file.Write(status with { State = "restored", Restored = 1, Changed = ["DCS (PID 42): priority High", "pi_server (PID 7): High, affinity 0xF"] })
                && LastFlight.ParseBoostStatus(File.ReadAllText(path)) is { DcsPid: 42, Result: { State: "restored", Restored: 1, Moved: 1 } }, "the app reads it as before");
            File.Delete(path);
            Require(file.Write(status with { State = "restored", Restored = 1, Changed = ["DCS (PID 42): priority High", "pi_server (PID 7): High, affinity 0xF"] }) && File.Exists(path), "written again when the file is gone");
            Require(Directory.GetFiles(Path.GetDirectoryName(path)!).Length == 1, "no temporary file left");
        });
        Test("Flight priority: the app runs below normal while DCS runs, normal again after, and starts programs at normal", () =>
        {
            ProcessPriorityClass? self = ProcessPriorityClass.Normal; var sets = 0;
            var priority = new FlightPriority(() => self, p => { sets++; self = p; });
            priority.Set(false); Require(self == ProcessPriorityClass.Normal && sets == 0, "nothing while DCS is not running");
            priority.Set(true); Require(self == ProcessPriorityClass.BelowNormal && priority.SelfLowered, "lowered in flight");
            priority.Set(true); Require(sets == 1, "told again: nothing more");
            // A program started in flight starts at normal; the app is lowered again after.
            var during = priority.Starting(() => self); Require(during == ProcessPriorityClass.Normal && self == ProcessPriorityClass.BelowNormal, "normal while a program starts");
            priority.Set(false); Require(self == ProcessPriorityClass.Normal && !priority.SelfLowered, "normal after the flight");
            priority.Set(false); Require(sets == 4, "told again: nothing more");
            // Set by someone else: left as it is, then and after.
            self = ProcessPriorityClass.High; priority.Set(true); Require(self == ProcessPriorityClass.High && !priority.SelfLowered, "not normal: not lowered");
            priority.Set(false); Require(self == ProcessPriorityClass.High, "not lowered: not raised");
            self = ProcessPriorityClass.Normal; priority.Set(true); self = ProcessPriorityClass.Idle; priority.Set(false);
            Require(self == ProcessPriorityClass.Idle, "changed in flight by someone else: kept");
            Require(priority.Starting(() => self) == ProcessPriorityClass.Idle, "not lowered: a start changes nothing");
            // DCS found while a program starts: lowered once that start is done.
            self = ProcessPriorityClass.Normal;
            priority.Starting(() => { priority.Set(true); return self; });
            Require(self == ProcessPriorityClass.BelowNormal && priority.SelfLowered, "lowered after the start");
            priority.Set(false);
            // Another process (the browser's): lowered from normal, raised again by its handle; one at another priority is left.
            var ping = Path.Combine(Environment.SystemDirectory, "PING.EXE");
            if (!File.Exists(ping)) { Skip("no PING.EXE"); return; }
            using var normal = Process.Start(new ProcessStartInfo(ping, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            using var idle = Process.Start(new ProcessStartInfo(ping, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            try
            {
                // Set explicitly: a test run below normal priority gives its children that class.
                normal.PriorityClass = ProcessPriorityClass.Normal; idle.PriorityClass = ProcessPriorityClass.Idle;
                priority.Set(true, [normal.Id, idle.Id, Environment.ProcessId, -1]);
                normal.Refresh(); idle.Refresh();
                Require(normal.PriorityClass == ProcessPriorityClass.BelowNormal && idle.PriorityClass == ProcessPriorityClass.Idle, "only the normal one lowered");
                Require(priority.Lowered.SequenceEqual([normal.Id]), "one held");
                priority.Set(false);
                normal.Refresh(); idle.Refresh();
                Require(normal.PriorityClass == ProcessPriorityClass.Normal && idle.PriorityClass == ProcessPriorityClass.Idle && priority.Lowered.Count == 0, "raised again");
            }
            finally { foreach (var p in new[] { normal, idle }) if (!p.HasExited) p.Kill(); }
        });
    }
}
