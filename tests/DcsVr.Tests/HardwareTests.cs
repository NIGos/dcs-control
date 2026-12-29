using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Hardware and compatibility coverage from the 2026-11-29 blind-spot audit (reports C and D): video memory,
/// other OpenXR layers, the Saved Games folder on DCS's command line, hybrid CPUs, the eye lead per refresh rate, the
/// Tobii service state, DCS's updater and dedicated server, and workstation card names. Fake adapters, processes and
/// CPU blocks only: nothing depends on the build machine's hardware.</summary>
static class HardwareTests
{
    const long GiB = 1024L * 1024 * 1024;

    // A hybrid Intel CPU (8 performance cores with two threads each, 16 efficiency cores) in the format DcsQvCull's
    // parser reads from dcs.log's "CPU info" block, as DCS writes it for AMD (see BoostTests.cs's 9800X3D block).
    public const string IntelHybridCpuInfo =
        "CPU cores: 24, threads: 32\nCPU: 13th Gen Intel(R) Core(TM) i9-13900K\n" +
        "CPU cores have different efficiency classes: [0-1]\n" +
        "logical cores with efficiency class 1: {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}\n" +
        "logical cores with efficiency class 0: {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31}\n" +
        "CPU cores have different performance classes: [0-1]\n" +
        "logical cores with performance class 1: {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}\n" +
        "logical cores with performance class 0: {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31}\n" +
        "common cores: {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31}\n" +
        "render cores: {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}\nIO cores: {}\nunavailable cores: {}\n";

    // A dual-CCD X3D (16 cores, 32 threads, two L3 caches): one kind of core, CPPC performance ranks only.
    public const string DualCcdX3dCpuInfo =
        "CPU cores: 16, threads: 32\nCPU: AMD Ryzen 9 7950X3D 16-Core Processor            [2x L3 caches]\n" +
        "CPU has different cache sizes: 96 MB, 32 MB\nall CPU cores have the same efficiency class 0\n" +
        "CPU cores have different performance classes: [0-3]\n" +
        "logical cores with performance class 3: {16, 17, 18, 19, 20, 21, 22, 23}\n" +
        "logical cores with performance class 2: {24, 25, 26, 27, 28, 29, 30, 31}\n" +
        "logical cores with performance class 1: {0, 1, 2, 3, 4, 5, 6, 7}\n" +
        "logical cores with performance class 0: {8, 9, 10, 11, 12, 13, 14, 15}\n" +
        "common cores: {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31}\n" +
        "render cores: {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}\nIO cores: {}\nunavailable cores: {}\n";

    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string workspace)
    {
        void Require(bool value, string message = "Assertion failed") => require(value, message);
        string Make(string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }
        static void Throws<T>(Action action, Func<T, bool>? check = null) where T : Exception
        {
            try { action(); }
            catch (T e) { if (check is null || check(e)) return; throw new Exception("Unexpected " + typeof(T).Name + ": " + e.Message); }
            throw new Exception("Expected " + typeof(T).Name);
        }
        T WithAdapters<T>(IReadOnlyList<GpuAdapter> adapters, Func<T> run)
        {
            var previous = GpuInfo.Adapters; GpuInfo.Adapters = () => adapters;
            try { return run(); } finally { GpuInfo.Adapters = previous; }
        }

        test("Video memory: read from the driver key (qwMemorySize, then MemorySize), the biggest card is DCS's", () =>
        {
            var keyPath = @"Software\DcsControlTests\vram-" + Guid.NewGuid().ToString("N");
            using (var display = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(keyPath))
                try
                {
                    void Adapter(string sub, string name, string device, Action<Microsoft.Win32.RegistryKey> memory)
                    { using var k = display.CreateSubKey(sub); k.SetValue("DriverDesc", name); k.SetValue("MatchingDeviceId", device); memory(k); }
                    Adapter("0000", "NVIDIA GeForce RTX 4070 Ti", @"pci\ven_10de&dev_2782", k => { k.SetValue("HardwareInformation.qwMemorySize", 12 * GiB, Microsoft.Win32.RegistryValueKind.QWord); k.SetValue("HardwareInformation.MemorySize", unchecked((int)0xFFF00000), Microsoft.Win32.RegistryValueKind.DWord); });
                    Adapter("0001", "AMD Radeon(TM) Graphics", @"pci\ven_1002&dev_164e", k => k.SetValue("HardwareInformation.MemorySize", BitConverter.GetBytes(512u * 1024 * 1024), Microsoft.Win32.RegistryValueKind.Binary));
                    Adapter("0002", "Intel(R) UHD Graphics 770", @"pci\ven_8086&dev_4680", k => k.SetValue("HardwareInformation.MemorySize", 128 * 1024 * 1024, Microsoft.Win32.RegistryValueKind.DWord));
                    Adapter("0003", "NVIDIA GeForce GTX 1060", @"pci\ven_10de&dev_1c03", _ => { });
                    var adapters = GpuInfo.ReadAdapters(display, null);
                    long? Memory(string name) => adapters.Single(a => a.Name == name).MemoryBytes;
                    Require(Memory("NVIDIA GeForce RTX 4070 Ti") == 12 * GiB, "the QWORD wins over the capped DWORD");
                    Require(Memory("AMD Radeon(TM) Graphics") == 512L * 1024 * 1024 && Memory("Intel(R) UHD Graphics 770") == 128L * 1024 * 1024, "binary and DWORD fallbacks");
                    Require(Memory("NVIDIA GeForce GTX 1060") is null, "a driver that does not say: unknown");
                    Require(GpuInfo.Pick(adapters)?.Name == "NVIDIA GeForce RTX 4070 Ti", "the card with the most memory of its own");
                    Require(GpuInfo.Pick([new("Unknown card", "NVIDIA", null)]) is null && GpuInfo.Pick([]) is null, "nothing known: null");
                }
                finally { Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(keyPath, false); }
        });

        test("Video memory: Checks warn with frame generation or DLSS 5 on 16 GB or less, with the lighter choice; nothing above 16 GB", () =>
        {
            var fg = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia };
            GpuAdapter Card(long bytes, string name = "NVIDIA GeForce RTX 4070 Ti") => new(name, "NVIDIA", "32.0", bytes);
            var twelve = VramAdvice.Check(fg, Card(12 * GiB));
            Require(twelve is { Id: "vram", State: CheckState.Warning } && twelve.Detail.Contains("12 GB") && twelve.Detail.Contains("RTX 4070 Ti"), twelve?.Detail ?? "no check at 12 GB");
            Require(twelve!.Detail.Contains("Foveated frame generation"), "bundled Quad Views on Pimax with NVIDIA frame generation: foveated is offered: " + twelve.Detail);
            var neural = new VrProfile { QuadViews = QuadProvider.None, NeuralRendering = true, FoveatedDlss = true };
            var sixteen = VramAdvice.Check(neural, Card(16 * GiB - 300L * 1024 * 1024));
            Require(sixteen is { State: CheckState.Warning } && sixteen.Detail.Contains("16 GB") && sixteen.Detail.Contains("turn off DLSS 5") && !sixteen.Detail.Contains("frame generation ("), sixteen?.Detail ?? "no check at 16 GB");
            var both = VramAdvice.Check(fg with { NeuralRendering = true, QuadFocusAdapter = true }, Card(8 * GiB));
            Require(both is not null && both.Detail.Contains("Frame generation and DLSS 5 were") && both.Detail.IndexOf("DLSS 5 (", StringComparison.Ordinal) < both.Detail.IndexOf("Foveated", StringComparison.Ordinal), "DLSS 5 first, then frame generation: " + both?.Detail);
            Require(VramAdvice.Check(fg with { QuadViews = QuadProvider.PimaxNative }, Card(12 * GiB))!.Detail.Contains("turn off frame generation (4-7 GB)"), "no foveated frame generation with Pimax native Quad Views: frame generation off");
            Require(VramAdvice.Check(fg with { Runtime = RuntimeKind.SboysSteamVr }, Card(12 * GiB))!.Detail.Contains("Foveated frame generation"), "foveated frame generation is offered on Sboys too (0.7.4)");
            Require(VramAdvice.Check(fg with { FrameGenFoveated = true }, Card(12 * GiB))!.Detail.Contains("turn off frame generation"), "foveated already on: frame generation off is next");
            // Today's behaviour above 16 GB, with the features off, with the memory unknown and on Optimizations only.
            Require(VramAdvice.Check(fg with { NeuralRendering = true }, Card(20 * GiB, "AMD Radeon RX 7900 XT")) is null && VramAdvice.Check(fg, Card(24 * GiB)) is null && VramAdvice.Check(fg, Card(32 * GiB)) is null, "above 16 GB: no check");
            Require(VramAdvice.Check(new VrProfile(), Card(8 * GiB)) is null, "frame generation and DLSS 5 off: no check");
            Require(VramAdvice.Check(fg, new("NVIDIA GeForce RTX 4070 Ti", "NVIDIA", "32.0")) is null && VramAdvice.Check(fg, null) is null, "memory unknown: no check");
            Require(VramAdvice.Check(fg with { Desktop = true }, Card(8 * GiB)) is null, "Optimizations only runs neither");
            Require(VramAdvice.Gb(12 * GiB) == 12 && VramAdvice.IsLow(16 * GiB) && !VramAdvice.IsLow(20 * GiB) && !VramAdvice.IsLow(null) && !VramAdvice.IsLow(0));
            // In the Checks themselves, through the adapter DCS uses.
            var service = new ControlService(root, Path.Combine(root, "vram-check/state"));
            var low = WithAdapters([new("Intel(R) UHD Graphics 770", "Intel", "31.0", 128L * 1024 * 1024), Card(12 * GiB)], () => Readiness.Check(fg, new InventorySnapshot(), service));
            Require(low.Checks.Any(c => c.Id == "vram" && c.Detail.Contains("RTX 4070 Ti")), "Checks: the warning names the card DCS uses");
            var high = WithAdapters([Card(32 * GiB, "NVIDIA GeForce RTX 5090")], () => Readiness.Check(fg, new InventorySnapshot(), service));
            Require(!high.Checks.Any(c => c.Id == "vram"), "Checks: none on a 32 GB card");
        });

        test("Other OpenXR layers: harmless ones pass, OpenXR Toolkit and motion compensation get their own line, others today's warning", () =>
        {
            LayerFact Layer(string name, string manifest = "layer.json") => new("HKLM", Path.Combine(root, "layers", manifest), true, name, null, true);
            Require(OtherLayers.Classify(Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard")) == OtherLayerKind.Harmless
                && OtherLayers.Classify(Layer("XR_APILAYER_NOVENDOR_OBSMirror")) == OtherLayerKind.Harmless, "harmless");
            Require(OtherLayers.Classify(Layer("XR_APILAYER_MBUCCHIA_toolkit")) == OtherLayerKind.OpenXrToolkit, "OpenXR Toolkit");
            Require(OtherLayers.Classify(Layer("XR_APILAYER_NOVENDOR_motion_compensation")) == OtherLayerKind.MotionCompensation
                && OtherLayers.Classify(Layer("XR_APILAYER_MOSY_VRHW", "MotionSystems_XVRMC64.json")) == OtherLayerKind.MotionCompensation
                && OtherLayers.Classify(new("HKLM", Path.Combine(root, "MotionSystems_XVRMC64.json"), true, null, null, false)) == OtherLayerKind.MotionCompensation, "OXRMC and NLR MotionSystems (GitHub #23)");
            Require(OtherLayers.Classify(Layer("XR_APILAYER_NOVENDOR_toolkit")) == OtherLayerKind.Unknown && OtherLayers.Classify(Layer("XR_APILAYER_CRASSIN_ReShade")) == OtherLayerKind.Unknown, "anything else: unknown");
            var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
            var checks = OtherLayers.Checks(qv, [Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard"), Layer("XR_APILAYER_MBUCCHIA_toolkit"), Layer("XR_APILAYER_MOSY_VRHW", "MotionSystems_XVRMC64.json"), Layer("XR_APILAYER_SOMEONE_overlay")]).ToArray();
            ReadinessCheck One(string id) => checks.Single(c => c.Id == id);
            Require(One("layer-known") is { State: CheckState.Pass } known && known.Detail.StartsWith("OpenKneeboard is on", StringComparison.Ordinal), "harmless: a pass with a short line");
            Require(One("layer-openxr-toolkit") is { State: CheckState.Warning } kit && kit.Detail.Contains("does not work with Quad Views") && kit.Detail.Contains("companion app"), "OpenXR Toolkit: its own warning");
            Require(One("layer-motion-compensation") is { State: CheckState.Manual } motion && motion.Detail.Contains("XR_APILAYER_MOSY_VRHW") && motion.Detail.Contains("Pupil shift and frame generation"), "motion compensation: its own note");
            Require(One("implicit-layers") is { State: CheckState.Warning } other && other.Detail.Contains("XR_APILAYER_SOMEONE_overlay") && !other.Detail.Contains("OpenKneeboard") && !other.Detail.Contains("toolkit"), "unknown: today's warning, only those");
            Require(OtherLayers.Checks(qv, [Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard"), Layer("XR_APILAYER_NOVENDOR_OBSMirror")]).Single().Detail == "OpenKneeboard, OBS Mirror are on. They work alongside these settings.", "two harmless");
            Require(OtherLayers.Checks(qv, [Layer("XR_APILAYER_DESKTOPXR"), Layer("XR_APILAYER_NOVA314_vr_overlay")]).Single() is { Id: "layer-known", State: CheckState.Pass, Detail: "DesktopXR, NOVA VR Overlay are on. They work alongside these settings." }, "DesktopXR and NOVA VR Overlay");
            Require(OtherLayers.AddOns(qv, new InventorySnapshot { Layers = [Layer("XR_APILAYER_DESKTOPXR"), Layer("XR_APILAYER_NOVA314_vr_overlay")] }).All(l => l is { State: "ok", Note: "Works alongside these settings." }), "their lines are not marked, so Setup has no warning sign");
            Require(OtherLayers.Classify(Layer("XR_APILAYER_SOMEONE_VirtualDesktopXR")) == OtherLayerKind.Unknown, "another program with DesktopXR in its name");
            Require(!OtherLayers.Checks(qv with { Desktop = true }, [Layer("XR_APILAYER_MBUCCHIA_toolkit")]).Any(), "Optimizations only: the pilot's own layers");
            var streamer = Layer("XR_APILAYER_VIRTUALDESKTOP_oculus_compatibility", "openxr-oculus-compatibility.json"); var quest = qv with { Runtime = RuntimeKind.VirtualDesktop };
            Require(OtherLayers.Checks(quest, [streamer]).Single() is { Id: "layer-known", State: CheckState.Pass } && OtherLayers.AddOns(quest, new InventorySnapshot { Layers = [streamer] }).Single() is { State: "ok", Title: "Virtual Desktop" },
                "Virtual Desktop Streamer's own layer is no unknown add-on");
            Require(OtherLayers.Checks(qv with { QuadViews = QuadProvider.None }, [Layer("XR_APILAYER_MBUCCHIA_toolkit")]).Single().Detail.Contains("clash"), "stereo: the Toolkit can still clash");
            // Through the Checks: nothing is turned off for DCS (no disable variable in the plan's environment is asked for).
            var report = Readiness.Check(qv, new InventorySnapshot { Layers = [Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard"), Layer("XR_APILAYER_MBUCCHIA_toolkit")] }, new ControlService(root, Path.Combine(root, "layers-check/state")));
            Require(report.Checks.Any(c => c.Id == "layer-known") && report.Checks.Any(c => c.Id == "layer-openxr-toolkit") && !report.Checks.Any(c => c.Id == "implicit-layers"), string.Join("; ", report.Checks.Select(c => c.Id)));
        });

        test("Launch DCS passes -w with the selected Saved Games folder when it is not DCS's default one", () =>
        {
            var previous = LaunchArguments.SavedGamesRoots;
            var savedGames = Path.Combine(root, "launch-w/Saved Games");
            LaunchArguments.SavedGamesRoots = () => [savedGames];
            try
            {
                var stable = Make("launch-w/DCS World/bin/DCS.exe", "fixture");
                var beta = Make("launch-w/DCS World OpenBeta/bin/DCS.exe", "fixture"); Make("launch-w/DCS World OpenBeta/dcs_variant.txt", "openbeta\r\n");
                string Options(string folder) => Path.Combine(savedGames, folder, "Config", "options.lua");
                var launch = new LaunchConfiguration(stable, new() { ["XR_ENABLE_API_LAYERS"] = "a" });
                IReadOnlyList<string> Args(string exe, params string?[] paths) => [.. ControlService.BuildStartInfo(launch with { Executable = exe }, paths).ArgumentList];
                Require(Args(stable, Options("DCS")).Count == 0, "the default folder: no argument, as before");
                Require(Args(stable, Options("DCS.server")) is ["-w", "DCS.server"], "another folder: -w <its name>");
                Require(Args(beta, Options("DCS.openbeta")).Count == 0, "an open beta's own folder (dcs_variant.txt): no argument");
                Require(Args(beta, Options("DCS")) is ["-w", "DCS"], "an open beta pointed at Saved Games\\DCS");
                Require(Args(stable, Path.Combine(root, "launch-w/managed/profile.json"), Path.Combine(savedGames, "DCS.test", "Scripts", "Hooks", "DcsQvCull.lua")) is ["-w", "DCS.test"], "the first applied file in Saved Games decides");
                Require(Args(stable, Path.Combine(root, "elsewhere/Config/options.lua")).Count == 0 && Args(stable).Count == 0 && ControlService.BuildStartInfo(launch).ArgumentList.Count == 0, "outside Saved Games, or no files: nothing (-w names a folder there)");
                var start = ControlService.BuildStartInfo(launch, [Options("DCS.server")]);
                Require(start.FileName == stable && start.Environment["XR_ENABLE_API_LAYERS"] == "a" && !start.UseShellExecute, "the environment and the rest stay as they were");
            }
            finally { LaunchArguments.SavedGamesRoots = previous; }
        });

        test("Launch in 2D adds --force_disable_VR, keeps -w when it is needed and never passes both force switches", () =>
        {
            var previous = LaunchArguments.SavedGamesRoots;
            var savedGames = Path.Combine(root, "launch-2d/Saved Games");
            LaunchArguments.SavedGamesRoots = () => [savedGames];
            try
            {
                var exe = Make("launch-2d/DCS World/bin/DCS.exe", "fixture");
                string Options(string folder) => Path.Combine(savedGames, folder, "Config", "options.lua");
                var launch = new LaunchConfiguration(exe, new() { ["XR_ENABLE_API_LAYERS"] = "a" });
                IReadOnlyList<string> Args(bool in2D, params string?[] paths) => [.. ControlService.BuildStartInfo(launch, paths, in2D).ArgumentList];
                Require(Args(true, Options("DCS")) is ["--force_disable_VR"], "the default folder: the switch alone");
                Require(Args(true, Options("DCS.server")) is ["-w", "DCS.server", "--force_disable_VR"], "another folder: -w <its name>, then the switch");
                Require(Args(true) is ["--force_disable_VR"] && Args(true, Path.Combine(root, "elsewhere/Config/options.lua")) is ["--force_disable_VR"], "no folder to name: the switch alone");
                Require(Args(false, Options("DCS.server")) is ["-w", "DCS.server"] && Args(false, Options("DCS")).Count == 0, "Launch DCS: unchanged, no force switch");
                foreach (var in2D in new[] { false, true })
                    foreach (var paths in new[] { new[] { Options("DCS") }, new[] { Options("DCS.server") }, Array.Empty<string?>() })
                    {
                        var args = Args(in2D, paths);
                        Require(!args.Contains(LaunchArguments.ForceEnableVr) && args.Count(a => a == LaunchArguments.ForceDisableVr) == (in2D ? 1 : 0), "at most one force switch, and never VR on: " + string.Join(" ", args));
                    }
                var start = ControlService.BuildStartInfo(launch, [Options("DCS.server")], in2D: true);
                Require(start.FileName == exe && start.Environment["XR_ENABLE_API_LAYERS"] == "a" && !start.UseShellExecute, "the same executable and environment as Launch DCS");
            }
            finally { LaunchArguments.SavedGamesRoots = previous; }
        });

        test("CPU Boost keeps pi_server, PiPlayService and Tobii.Service off the efficiency cores of a hybrid CPU; a dual-CCD X3D as before", () =>
        {
            var snapshot = new BoostSnapshot([new(100, "DCS", 1, true), new(200, "pi_server", 1, true), new(201, "PiPlayService", 1, true), new(202, "pi_overlay", 1, true), new(203, "Tobii.Service", 1, true)], DcsPid: 100);
            var profile = new VrProfile { CpuBoost = true };
            var intel = CpuTopology.ParseDcsLog(IntelHybridCpuInfo);
            Require(intel is { HasRanking: true, MixedCoreTypes: true } && intel.VrRuntimeCores.SequenceEqual(Enumerable.Range(16, 16)), "hybrid: parsed, two kinds of cores");
            var plan = BoostPlanner.Compose(profile, intel!, snapshot);
            var moved = plan.Processes.Where(p => p.Category == "VR runtime").Select(p => p.Name).ToArray();
            Require(!moved.Contains("pi_server") && !moved.Contains("PiPlayService") && !moved.Contains("Tobii.Service") && moved.Contains("pi_overlay") && moved.Contains("PimaxClient"), string.Join(",", moved));
            Require(plan.Notes.Any(n => n.Contains("performance and efficiency cores") && n.Contains("pi_server")), "the plan says why");
            Require(!BoostPlanner.VrRuntimeServices(profile, intel).Contains("pi_server") && BoostPlanner.VrRuntimeServices(profile).Contains("pi_server"), "the helper confines the same list");
            // A dual-CCD X3D: one kind of core, so the headset's services go to the common cores as before.
            var x3d = CpuTopology.ParseDcsLog(DualCcdX3dCpuInfo);
            Require(x3d is { HasRanking: true, MixedCoreTypes: false } && x3d.RenderCores.SequenceEqual(Enumerable.Range(0, 16)), "X3D: one kind of core");
            var x3dPlan = BoostPlanner.Compose(profile, x3d!, snapshot);
            Require(x3dPlan.Processes.Any(p => p.Name == "pi_server" && p.Category == "VR runtime") && x3dPlan.Processes.Any(p => p.Name == "Tobii.Service") && !x3dPlan.Notes.Any(n => n.Contains("efficiency cores")), "X3D: today's plan");
            // A log that does not say: unknown (Detect asks Windows), and the plan stays as today.
            Require(CpuTopology.MixedFromLog("logical cores with performance class 1: {0, 1}") is null && CpuTopology.MixedFromLog("all CPU cores have the same efficiency class 0") == false
                && CpuTopology.MixedFromLog("logical cores with efficiency class 1: {0}\nlogical cores with efficiency class 0: {1}") == true, "the log's three answers");
            // Limited to this PC's mask, the kind of core is kept.
            Require(CpuTopology.LimitToSystem(intel!, 1, uint.MaxValue, 32).MixedCoreTypes == true, "kept through LimitToSystem");
        });

        test("The eye lead keeps the flown values at every refresh rate (its dependence on the rate is unmeasured)", () =>
        {
            VrProfile Tracked(double hz) => new() { HeadsetRefreshHz = hz };
            (int Tail, int NoTail, int TwoX, int ThreeX) Leads(double hz) => (Tracked(hz).QuadSaccadeLeadMs, (Tracked(hz) with { QuadSaccadeTail = false }).QuadSaccadeLeadMs,
                (Tracked(hz) with { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 }).QuadSaccadeLeadMs, (Tracked(hz) with { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 3 }).QuadSaccadeLeadMs);
            foreach (var hz in new[] { 72.0, 90, 120 }) Require(Leads(hz) == (40, 25, 55, 85), hz + " Hz: " + Leads(hz));
            bool Line(string text, string line) => text.ReplaceLineEndings("\n").Split('\n').Any(l => l.Trim() == line);
            Require(Line(ConfigurationWriters.QuadViews(Tracked(72) with { FrameGen = FrameGeneration.Nvidia }), "dcsvr_saccade_lead_ms=85"), "written to Quad Views unchanged");
        });

        test("Tobii pause reads the service state from Windows, not from sc.exe's translated text", () =>
        {
            Require(TobiiDesktop.StateName(4) == "RUNNING" && TobiiDesktop.StateName(1) == "STOPPED" && TobiiDesktop.StateName(3) == "STOP_PENDING" && TobiiDesktop.StateName(99) is null);
            // The RPC service runs on every Windows, whatever its language; a name that is no service has no state.
            Require(TobiiDesktop.State("RpcSs") == "RUNNING", "RpcSs: " + TobiiDesktop.State("RpcSs"));
            Require(TobiiDesktop.State("DcsControlTests-no-such-service-" + Guid.NewGuid().ToString("N")[..8]) is null);
            Require(!File.ReadAllText(Path.Combine(workspace, "src", "DcsVr.Core", "TobiiDesktop.cs")).Contains("\"STATE\""), "no label parse is left");
        });

        test("DCS_updater.exe of the same install stops changes to it; DCS_server.exe only writes into its bin folder; both named in the message", () =>
        {
            var install = Path.Combine(root, "helpers/DCS World"); var bin = Path.Combine(install, "bin"); Directory.CreateDirectory(bin);
            var managed = Path.Combine(root, "helpers/managed"); var other = Path.Combine(root, "helpers/Other DCS/bin");
            var previous = DcsProcess.HelperProvider;
            try
            {
                DcsProcess.HelperProvider = () => [new(41, "DCS_updater", Path.Combine(bin, "DCS_updater.exe"))];
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(bin, "dxgi.dll")], managed), e => e.Message.Contains("DCS_updater.exe") && e.Message.Contains("updated or repaired"));
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed(null, managed), e => e.Message.Contains("DCS_updater.exe"));
                ControlService.EnsureDcsClosed([Path.Combine(other, "dxgi.dll")], managed); // another install's bin
                ControlService.EnsureDcsClosed([Path.Combine(root, "helpers/Saved Games/DCS/Config/options.lua")], managed); // not its bin
                ControlService.EnsureDcsClosed([Path.Combine(bin, "dxgi.dll")], managed, binHelpers: false); // launching writes nothing
                DcsProcess.HelperProvider = () => [new(42, "DCS_server", Path.Combine(bin, "DCS_server.exe"))];
                // The dedicated server: launching (nothing written) and writes outside its bin folder go ahead.
                ControlService.EnsureDcsClosed([Path.Combine(bin, "nvngx_dlssnr.dll"), Path.Combine(bin, "DCS.exe")], managed);
                ControlService.EnsureDcsClosed(null, managed);
                ControlService.EnsureDcsClosed([Path.Combine(bin, "DCS.exe")], managed, writes: () => [Path.Combine(root, "helpers/Saved Games/DCS/Config/options.lua"), Path.Combine(install, "Mods/x.lua")]);
                ControlService.EnsureDcsClosed([Path.Combine(bin, "DCS.exe")], managed, writes: () => [Path.Combine(other, "dxgi.dll")]); // another install's bin
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(bin, "DCS.exe")], managed, writes: () => [Path.Combine(bin, "nvngx_dlssnr.dll")]), e => e.Message.Contains("DCS_server.exe") && e.Message.Contains("dedicated server") && e.Message.Contains("bin folder"));
                DcsProcess.HelperProvider = () => [new(44, "DCS_server", null)]; // where it runs is unknown: any bin folder
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed(null, managed, writes: () => [Path.Combine(other, "dxgi.dll")]), e => e.Message.Contains("DCS_server.exe"));
                ControlService.EnsureDcsClosed(null, managed, writes: () => [Path.Combine(root, "helpers/Saved Games/DCS/Config/options.lua")]);
                DcsProcess.HelperProvider = () => [new(43, "DCS_updater", null)];
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(other, "dxgi.dll")], managed), e => e.Message.Contains("DCS_updater.exe")); // where it runs is unknown
                // Checks: an update or repair blocks, a dedicated server is a warning.
                var exe = Make("helpers/DCS World/bin/DCS.exe", "fixture");
                var service = new ControlService(root, Path.Combine(root, "helpers/state"));
                DcsProcess.HelperProvider = () => [new(41, "DCS_updater", Path.Combine(bin, "DCS_updater.exe")), new(42, "DCS_server", Path.Combine(other, "DCS_server.exe"))];
                var report = Readiness.Check(new VrProfile(), new InventorySnapshot { DcsExecutable = exe }, service);
                Require(report.Checks.Single(c => c.Id == "dcs-helper-dcs_updater").State == CheckState.Error && !report.Checks.Any(c => c.Id == "dcs-helper-dcs_server") && !report.CanPrepare, string.Join("; ", report.Checks.Select(c => c.Id)));
                DcsProcess.HelperProvider = () => [new(42, "DCS_server", Path.Combine(bin, "DCS_server.exe"))];
                var serverCheck = Readiness.Check(new VrProfile(), new InventorySnapshot { DcsExecutable = exe }, service).Checks.Single(c => c.Id == "dcs-helper-dcs_server");
                Require(serverCheck.State == CheckState.Warning && serverCheck.Detail.Contains("Launch DCS works next to it") && serverCheck.Detail.Contains("bin folder") && !serverCheck.Detail.Contains("Close it, then try again"), "server: a warning that says what it blocks: " + serverCheck.Detail);
            }
            finally { DcsProcess.HelperProvider = previous; }
        });

        test("Workstation cards (RTX 4000 Ada, RTX 5000 Ada) are not read as GeForce RTX 40 or RTX 50", () =>
        {
            Require(WithAdapters([new("NVIDIA RTX 5000 Ada Generation", "NVIDIA", "32.0")], () => !GpuInfo.OnlyRtx50 && !GpuInfo.OnlyRtx20To40 && GpuInfo.HasNvidiaRtx && GpuInfo.RuntimeNote(false) is null && GpuInfo.PatchedRuntimeNote(true) is null), "RTX 5000 Ada");
            string? Hint(params GpuAdapter[] cards) => WithAdapters(cards, () => GpuInfo.RuntimeSearchHint);
            Require(Hint(new GpuAdapter("NVIDIA GeForce RTX 5080", "NVIDIA", "32.0"))!.Contains("NVIDIA's original") && Hint(new GpuAdapter("NVIDIA GeForce RTX 2080 Ti", "NVIDIA", "32.0"))!.Contains("unofficial"), "The DLSS 5 file's search hint is for the card in the PC");
            Require(Hint(new GpuAdapter("NVIDIA RTX 5000 Ada Generation", "NVIDIA", "32.0")) is { } any && !any.Contains("unofficial") && !any.Contains("original") && Hint(new GpuAdapter("AMD Radeon RX 7900 XTX", "AMD", "32.0")) is null && Hint() is null, "Unknown RTX card, no RTX card");
            Require(WithAdapters([new("NVIDIA RTX 4000 Ada Generation", "NVIDIA", "32.0")], () => !GpuInfo.OnlyRtx20To40 && !GpuInfo.OnlyRtx50 && GpuInfo.RuntimeNote(false) is null), "RTX 4000 Ada");
            Require(WithAdapters([new("NVIDIA RTX 2000 Ada Generation", "NVIDIA", "32.0")], () => !GpuInfo.OnlyRtx20To40), "RTX 2000 Ada");
            foreach (var name in new[] { "NVIDIA GeForce RTX 5050", "NVIDIA GeForce RTX 5090", "NVIDIA GeForce RTX 5070 Ti Laptop GPU" })
                Require(WithAdapters([new(name, "NVIDIA", "32.0")], () => GpuInfo.OnlyRtx50), name);
            foreach (var name in new[] { "NVIDIA GeForce RTX 2050", "NVIDIA GeForce RTX 2080 Ti", "NVIDIA GeForce RTX 3050", "NVIDIA GeForce RTX 4090" })
                Require(WithAdapters([new(name, "NVIDIA", "32.0")], () => GpuInfo.OnlyRtx20To40 && !GpuInfo.OnlyRtx50), name);
        });

        test("The boost helper keeps itself off DCS's render cores, by CPU sets: its affinity mask, which reopened programs inherit, stays", () =>
        {
            int[] Range(int from, int count) => [.. Enumerable.Range(from, count)];
            var single = CpuTopology.LimitToSystem(CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo)!, 1, 0xFFFF, 16);
            Require(CpuTopology.HelperCores(single).SequenceEqual(Range(0, 16).Except(single.RenderCores)) && CpuTopology.HelperCores(single).Count == 16 - single.RenderCores.Count, "9800X3D: " + string.Join(",", CpuTopology.HelperCores(single)));
            var x3d = CpuTopology.LimitToSystem(CpuTopology.ParseDcsLog(DualCcdX3dCpuInfo)!, 1, 0xFFFFFFFF, 32);
            Require(CpuTopology.HelperCores(x3d).SequenceEqual(Range(16, 16)), "dual-CCD X3D: the other chiplet");
            Require(CpuTopology.HelperCores(CpuTopology.None("test")).Count == 0 && !CpuTopology.PreferCoresForThisProcess([]), "no ranking: nothing changes");
        });
        test("CPU Boost background cores skip DCS's render cores: a dual-CCD X3D keeps a ranking, Intel hybrid and single-CCD as before", () =>
        {
            int[] Range(int from, int count) => [.. Enumerable.Range(from, count)];
            // Dual-CCD X3D: the lowest CPPC classes (0 and 1) are inside the render set; background is the lowest class outside it.
            var x3d = CpuTopology.ParseDcsLog(DualCcdX3dCpuInfo)!;
            Require(x3d.BackgroundCores.SequenceEqual(Range(24, 8)), "X3D background: " + string.Join(",", x3d.BackgroundCores));
            var x3dLimited = CpuTopology.LimitToSystem(x3d, 1, 0xFFFFFFFF, 32);
            Require(x3dLimited is { HasRanking: true, Source: CoreRankingSource.DcsLog, AllCpusMask: 0xFFFFFFFF, LogicalCount: 32 }
                && x3dLimited.RenderCores.SequenceEqual(Range(0, 16)) && x3dLimited.VrRuntimeCores.SequenceEqual(Range(16, 16)) && x3dLimited.BackgroundCores.SequenceEqual(Range(24, 8)),
                "X3D through LimitToSystem: " + x3dLimited.Description + " bg " + string.Join(",", x3dLimited.BackgroundCores));
            // Intel hybrid: the efficiency cores, as before.
            var intel = CpuTopology.ParseDcsLog(IntelHybridCpuInfo)!;
            var intelLimited = CpuTopology.LimitToSystem(intel, 1, 0xFFFFFFFF, 32);
            Require(intel.BackgroundCores.SequenceEqual(Range(16, 16)) && intelLimited.HasRanking && intelLimited.BackgroundCores.SequenceEqual(Range(16, 16)) && intelLimited.RenderCores.SequenceEqual(Range(0, 16)), "Intel unchanged");
            // Single-CCD 9800X3D (BoostTests.cs's block): the lowest class, two CPUs, as before.
            var single = CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo)!;
            var singleLimited = CpuTopology.LimitToSystem(single, 1, 0xFFFF, 16);
            Require(single.BackgroundCores.SequenceEqual(new[] { 14, 15 }) && singleLimited.HasRanking && singleLimited.BackgroundCores.SequenceEqual(new[] { 14, 15 }), "9800X3D unchanged");
            Require(!CpuTopology.LimitToSystem(single, 1, 0x3FFF, 14).HasRanking, "background outside the system mask: still no ranking");
            foreach (var t in new[] { x3d, intel, single }) Require(!t.BackgroundCores.Intersect(t.RenderCores).Any(), "never a render core in the background: " + t.Description);
            // Detect from a dcs.log, limited to this PC's own mask: the X3D block ranks whenever this PC has its 32 CPUs.
            var log = Make("cpu-x3d/Saved Games/DCS/Logs/dcs.log", DualCcdX3dCpuInfo);
            var detected = CpuTopology.Detect(log);
            Require(!detected.BackgroundCores.Intersect(detected.RenderCores).Any(), "Detect: " + detected.Description);
            if (Environment.ProcessorCount is >= 32 and <= 64)
                Require(detected.HasRanking && detected.Source == CoreRankingSource.DcsLog && detected.BackgroundCores.SequenceEqual(Range(24, 8)), "Detect on this PC: " + detected.Description);
        });

        test("CPU Boost moves other programs only where DCS's common cores are apart from its render and IO cores, per CPU", () =>
        {
            // Core sets as stored dcs.logs of these CPUs name them; the physical cores as Windows numbers them (two threads each unless said).
            IReadOnlyList<int> Apart(string log, int cpus, bool? mixed = false, Func<int, int>? core = null, bool ranking = false)
            {
                var topology = CpuTopology.ParseDcsLog(log) ?? CpuTopology.None("no ranking") with { DcsCores = CpuTopology.ParseCoreSets(log) };
                Require(topology.HasRanking == ranking, "ranking: " + topology.Description);
                var limited = CpuTopology.LimitToSystem(topology with { MixedCoreTypes = mixed }, 1, cpus == 64 ? ulong.MaxValue : (1UL << cpus) - 1, cpus);
                return CpuTopology.ApartCores(limited, Enumerable.Range(0, cpus).ToDictionary(c => c, core ?? (c => c / 2)));
            }
            static string Sets(string common, string render, string io = "", string unavailable = "") =>
                $"common cores: {{{common}}}\nrender cores: {{{render}}}\nIO cores: {{{io}}}\nunavailable cores: {{{unavailable}}}\n";
            void Is(IReadOnlyList<int> cores, int[] expected, string cpu) => Require(cores.SequenceEqual(expected), cpu + ": " + string.Join(",", cores));
            int[] Range(int from, int count) => [.. Enumerable.Range(from, count)];
            int Hybrid(int cpu) => cpu < 16 ? cpu / 2 : cpu;
            Is(Apart(Ryzen9800X3DCpuInfo, 16, ranking: true), [0, 1, 10, 11, 12, 13, 14, 15], "9800X3D");
            Is(Apart(DualCcdX3dCpuInfo, 32, ranking: true), Range(16, 16), "dual-CCD X3D: the other chiplet");
            // One performance class (11900KF): no ranking, but DCS names its cores.
            Is(Apart(Sets("8, 9, 10, 11, 12, 13, 14, 15", "0, 1, 2, 3, 4, 5, 6, 7"), 16), Range(8, 8), "11900KF");
            // Efficiency cores are DCS's IO cores: the common ones are performance cores.
            Is(Apart(Sets("6, 7, 8, 9, 10, 11, 14, 15", "4, 5, 12, 13, 0, 1, 2, 3", "16, 17, 18, 19"), 20, true, Hybrid), [6, 7, 8, 9, 10, 11, 14, 15], "12700KF");
            Is(Apart(Sets("12, 13, 22, 23", "1, 10, 0, 11", "2, 3, 4, 5, 6, 7, 8, 9, 14, 15, 16, 17, 18, 19, 20, 21"), 24, true, c => c), [12, 13, 22, 23], "285K, one thread per core");
            Is(Apart(IntelHybridCpuInfo, 32, true, Hybrid, ranking: true), [], "two kinds of cores and no IO cores named");
            // Six cores: three are left. Two are too few (13600KF's performance cores, 4790K).
            Is(Apart(Sets("2, 3, 10, 11, 0, 1", "4, 5, 6, 7, 8, 9", "", "12, 13, 14, 15"), 16), [0, 1, 2, 3, 10, 11], "six cores");
            Is(Apart(Sets("8, 9, 10, 11", "0, 1, 2, 3, 4, 5, 6, 7", "12, 13, 14, 15, 16, 17, 18, 19"), 20, true, c => c < 12 ? c / 2 : c), [], "13600KF");
            Is(Apart(Sets("4, 5, 6, 7", "0, 1, 2, 3"), 8), [], "4790K");
            // Common CPUs that are the second thread of a render or IO core are not apart from it.
            Is(Apart(Sets("1, 3, 5, 7, 9, 11", "0, 2, 4, 6, 8, 10"), 12), [], "second threads of the render cores");
            Is(Apart(Sets("4, 5, 6, 7, 8, 9, 11", "0, 1, 2, 3", "10"), 12), [4, 5, 6, 7, 8, 9], "second thread of an IO core");
            // A log of another CPU, one that names no IO or common cores, several processor groups, no log: nothing.
            Is(Apart(Sets("8, 9, 10, 11, 12, 13, 14, 15", "0, 1, 2, 3, 4, 5, 6, 7"), 12), [], "a CPU this PC does not have");
            Require(CpuTopology.ParseCoreSets("common cores: {8, 9}\nrender cores: {0, 1}\n") is null && CpuTopology.ParseCoreSets(Sets("", "0, 1")) is null && CpuTopology.ParseCoreSets("") is null, "not named");
            var groups = CpuTopology.LimitToSystem(CpuTopology.ParseDcsLog(DualCcdX3dCpuInfo)!, 2, ulong.MaxValue, 128);
            Require(CpuTopology.ApartCores(groups, new Dictionary<int, int>()).Count == 0 && CpuTopology.ApartCores(CpuTopology.None("test") with { AllCpusMask = 0xFFFF }, new Dictionary<int, int>()).Count == 0, "groups, no log");
        });

        test("CPU Boost's other programs: Razer and SimHaptic by folder, late starters, no rights, and never next to another list", () =>
        {
            const string razer = @"C:\Program Files\Razer\RazerAppEngine\RazerAppEngine.exe", cef = @"C:\Program Files (x86)\Razer\Razer Services\Razer Central\CefSharp.BrowserSubprocess.exe", haptic = @"C:\Program Files\SimHaptic\SimHaptic.exe";
            var topology = CpuTopology.LimitToSystem(CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo)!, 1, 0xFFFF, 16) with { OtherProgramCores = [0, 1, 10, 11] };
            var profile = new VrProfile { CpuBoost = true };
            BoostProcessFact[] facts =
            [
                new(100, "DCS", 1, true, 1), new(200, "RazerAppEngine", 1, true, 1, razer), new(201, "CefSharp.BrowserSubprocess", 200, true, 1, cef),
                new(202, "CefSharp.BrowserSubprocess", 1, true, 1, @"C:\Program Files\Other\CefSharp.BrowserSubprocess.exe"), new(203, "RazerAppEngine", 1, true, 1),
                new(204, "RazerAppEngine", 1, true, 2, razer), new(205, "FanatecService", 1, true, 1), new(206, "TobiiGameHub", 1, true, 1)
            ];
            var before = new BoostSnapshot(facts, 100, OwnSession: 1);
            int[] Targets(VrProfile p, BoostSnapshot s, CpuTopology? t = null) => [.. BoostPlanner.OtherTargets(p, t ?? topology, s, new HashSet<int>()).Select(f => f.Pid)];
            BoostProcess[] Rows(VrProfile p, BoostSnapshot s, CpuTopology? t = null) => [.. BoostPlanner.Compose(p, t ?? topology, s).Processes.Where(r => r.Category == BoostPlanner.OtherCategory)];
            Require(Targets(profile, before).SequenceEqual([200, 201]), "Razer's own only; not another maker's CefSharp, an unreadable folder, another user's, force feedback or tracking");
            Require(Rows(profile, before) is [{ Name: "Razer", Running: true, NeedsAdministrator: false, Action: "Common cores (0, 1, 10, 11), priority unchanged" }, { Name: "SimHaptic", Running: false }], "one row per program");
            // SimHaptic starts with the mission: the next scan has it. The ledger takes each process once.
            var later = before with { Processes = [.. facts, new(300, "SimHaptic", 100, true, 1, haptic)] };
            Require(Targets(profile, later).SequenceEqual([200, 201, 300]) && Rows(profile, later).Single(r => r.Name == "SimHaptic").Running, "late start");
            var ledger = new BoostLedger();
            Require(ledger.RecordCpuSets(300, "SimHaptic", 5, [256]) && !ledger.RecordCpuSets(300, "SimHaptic", 5, [256]) && ledger.RecordCpuSets(300, "SimHaptic", 6, [256]) && ledger.Changes.Count == 1, "once; a new process with the same PID anew");
            Require(!ledger.TryRecordInherited(301, "child", 7, 300, 0xFFFF, "Normal", 0xFFFF), "its children inherit nothing");
            ledger.Forget(300, 6); Require(ledger.Changes.Count == 0, "forgotten");
            // As administrator without the rights: no row, no question. With them: a row that says so.
            var elevated = before with { Processes = [.. facts, new(300, "SimHaptic", 100, false, 1, haptic)] };
            Require(!Rows(profile, elevated).Any(r => r.Name == "SimHaptic") && Rows(profile with { BoostElevated = true }, elevated).Single(r => r.Name == "SimHaptic") is { Running: true, NeedsAdministrator: true }, "administrator");
            // In the user's Background apps list: that list decides. Move background apps off, or no cores: nothing.
            var listed = profile with { BoostBackgroundApps = ["simhaptic.exe", "Razer*", "CefSharp*"] };
            Require(Targets(listed, later).Length == 0 && Rows(listed, later).Length == 0 && BoostPlanner.Compose(listed, topology, later).Processes.Single(r => r.Name == "simhaptic.exe") is { Category: "Background", Running: true }, "listed as background app");
            Require(Targets(profile with { BoostMoveBackgroundApps = false }, later).Length == 0 && Rows(profile with { BoostMoveBackgroundApps = false }, later).Length == 0, "Move background apps off");
            Require(Targets(profile, later, topology with { OtherProgramCores = [] }).Length == 0 && Rows(profile, later, topology with { OtherProgramCores = [] }).Length == 0, "no cores apart");
            // Free VRAM closes Razer first: the row says what is moved is what stays open.
            Require(Rows(profile with { FreeVram = true }, later) is [{ Name: "Razer" } closes, { Name: "SimHaptic" } stays] && closes.Action.EndsWith("if Free video memory leaves it open", StringComparison.Ordinal) && stays.Action.EndsWith("unchanged", StringComparison.Ordinal), "Free VRAM");
            // DCS's ancestors stay out, and no headset service is in both groups.
            Require(!BoostPlanner.OtherTargets(profile, topology, later, new HashSet<int> { 300 }).Any(f => f.Pid == 300), "excluded");
            Require(!BoostPlanner.VrRuntimeServices(profile).Any(s => BoostPlanner.OtherPrograms.Any(p => BoostPlanner.MatchesProcessName(s, p.Process))), "headset services");
            // One performance class: no ranking, only these programs move.
            var oneClass = CpuTopology.None("one class") with { OtherProgramCores = [8, 9, 10, 11, 12, 13] };
            var plan = BoostPlanner.Compose(profile, oneClass, later);
            Require(plan.Processes.Count(p => p.Category == BoostPlanner.OtherCategory) == 2 && !plan.Processes.Any(p => p.Category is "Background" or "VR runtime") && plan.Notes.Any(n => n.Contains("No CPU core ranking") && !n.Contains("no process is moved")), "one class");
        });

        test("CPU Boost sets and takes back CPU sets on the same process only, also from the record of a helper that was ended", () =>
        {
            using var self = System.Diagnostics.Process.GetCurrentProcess();
            var affinity = (ulong)(long)self.ProcessorAffinity;
            var sets = CpuTopology.CpuSetIds([.. Enumerable.Range(0, 64).Where(c => (affinity & (1UL << c)) != 0)]);
            if (sets.Length == 0 || ProcessCpuSets.Read(self.Id) is not { Length: 0 }) return; // several processor groups, or this run has CPU sets of its own
            var priority = self.PriorityClass;
            try
            {
                Require(ProcessCpuSets.Inspect(self.Id, affinity, sets, out var start) == ProcessCpuSets.State.Free && start == BoostRuntime.StartTicks(self.StartTime), "free, and the ledger's start time");
                Require(!ProcessCpuSets.Set(self.Id, start - 1, sets) && ProcessCpuSets.Read(self.Id) is { Length: 0 }, "another process with this PID is left alone");
                Require(ProcessCpuSets.Set(self.Id, start, sets) && ProcessCpuSets.Read(self.Id)!.Order().SequenceEqual(sets.Order()), "set");
                Require(ProcessCpuSets.Inspect(self.Id, affinity, sets, out _) == ProcessCpuSets.State.Moved, "ours already");
                Require(ProcessCpuSets.Inspect(self.Id, affinity, [uint.MaxValue], out _) == ProcessCpuSets.State.Pinned, "CPU sets chosen elsewhere");
                // Something else chose CPU sets since: they stay.
                Require(ProcessCpuSets.Clear(self.Id, start, [uint.MaxValue]) == true && ProcessCpuSets.Read(self.Id)!.Length == sets.Length, "not ours any more");
                var ledger = new BoostLedger(); ledger.RecordCpuSets(self.Id, self.ProcessName, start, sets);
                var path = Make("boost-cpusets/ledger.json", JsonData.Serialize(ledger.Changes.Append(new BoostChange(self.Id, self.ProcessName, start - 1, 0, "Unchanged", 0, "Unchanged", sets)).ToArray()));
                Require(BoostRuntime.RestoreLedgerFile(path) == 1 && !File.Exists(path) && ProcessCpuSets.Read(self.Id) is { Length: 0 }, "restored from the record");
                self.Refresh();
                Require((ulong)(long)self.ProcessorAffinity == affinity && self.PriorityClass == priority, "affinity and priority never changed");
                Require(ProcessCpuSets.Clear(self.Id, start, sets) == true && ProcessCpuSets.Clear(self.Id, start - 1, sets) == false, "nothing left to do; another process");
            }
            finally { ProcessCpuSets.Set(self.Id, BoostRuntime.StartTicks(self.StartTime), []); }
            // A process this user may not change (System): left alone, and its record waits for a helper with rights.
            if (!FreeVram.IsElevated())
            {
                Require(ProcessCpuSets.Inspect(4, affinity, sets, out _) == ProcessCpuSets.State.Denied, "denied");
                var path = Make("boost-cpusets/denied.json", JsonData.Serialize(new[] { new BoostChange(4, "System", 1, 0, "Unchanged", 0, "Unchanged", sets) }));
                Require(BoostRuntime.RestoreLedgerFile(path) == 0 && JsonData.Deserialize<BoostChange[]>(File.ReadAllText(path)).Single().CpuSets!.SequenceEqual(sets), "kept");
            }
            // The other changes are written as before, and a ledger without CPU sets loads.
            var plain = JsonData.Serialize(new BoostChange(1, "a", 2, 3, "Normal", 4, "BelowNormal"));
            Require(!plain.Contains("cpuSets", StringComparison.OrdinalIgnoreCase) && JsonData.Deserialize<BoostChange>(plain).CpuSets is null, "an older record");
        });

        test("CPU Boost's other programs: CPUs someone chose stay, an earlier helper's are put back, and a program skipped once is tried again", () =>
        {
            using var self = System.Diagnostics.Process.GetCurrentProcess();
            var affinity = (ulong)(long)self.ProcessorAffinity;
            var all = CpuTopology.CpuSetIds([.. Enumerable.Range(0, 64).Where(c => (affinity & (1UL << c)) != 0)]);
            if (all.Length < 2 || ProcessCpuSets.Read(self.Id) is not { Length: 0 }) return; // several processor groups, one CPU, or this run has CPU sets of its own
            var sets = all[..(all.Length / 2)];
            var start = BoostRuntime.StartTicks(self.StartTime);
            var topology = CpuTopology.None("planted") with { OtherProgramCores = [0] };
            // This process stands in for SimHaptic.
            BoostSnapshot Scan(string? path = @"C:\Program Files\SimHaptic\SimHaptic.exe") => new([new(self.Id, "SimHaptic", 1, true, 1, path)], null, OwnSession: 1);
            string Root(string name, params BoostChange[] record) => Path.GetDirectoryName(Path.GetDirectoryName(Make($"boost-others-{name}/boost/ledger.json", JsonData.Serialize(record)))!)!;
            BoostRuntime Helper(string root) => BoostRuntime.ForOtherPrograms(new VrProfile { CpuBoost = true }, root, topology, affinity, sets);
            string[] Lines(string root) => File.Exists(Path.Combine(root, "boost", "boost.log")) ? File.ReadAllLines(Path.Combine(root, "boost", "boost.log")) : [];
            bool Has(uint[] wanted) => ProcessCpuSets.Read(self.Id) is { } now && now.Order().SequenceEqual(wanted.Order());
            var ours = new BoostChange(self.Id, "SimHaptic", start, 0, "Unchanged", 0, "Unchanged", sets);
            try
            {
                // Someone chose exactly these CPUs: not recorded, logged once, and still there after the flight. A record of
                // another process with this PID, or of other CPUs, does not make them ours.
                foreach (var (name, record) in new (string, BoostChange[])[] { ("chosen", []), ("other-start", [ours with { StartTicks = start - 1 }]), ("other-sets", [ours with { CpuSets = all }]) })
                {
                    Require(ProcessCpuSets.Set(self.Id, start, sets), "planted");
                    var root = Root(name, record);
                    var helper = Helper(root);
                    helper.MoveOthers(Scan(), []); helper.MoveOthers(Scan(), []);
                    Require(Lines(root).Count(l => l.Contains("chosen outside CPU Boost")) == 1 && Lines(root).Length == 1, name + ": logged once");
                    Require(helper.RestoreOnce() == 0 && Has(sets), name + ": the chosen CPUs stay");
                }
                // The same CPUs with an earlier helper's record of this very process: put back at the end.
                var leftover = Root("leftover", ours);
                var later = Helper(leftover);
                later.MoveOthers(Scan(), []); later.MoveOthers(Scan(), []);
                Require(Lines(leftover).Length == 0 && Has(sets) && JsonData.Deserialize<BoostChange[]>(File.ReadAllText(BoostRuntime.LedgerPath(leftover))).Length == 1, "taken over once");
                Require(later.RestoreOnce() == 1 && Has([]) && !File.Exists(BoostRuntime.LedgerPath(leftover)), "put back");

                // Its folder could not be read at first, and this PID was another process that was skipped: moved at a later scan.
                var retried = Root("retried");
                var retry = Helper(retried);
                retry._othersLeft.Add((self.Id, start - 1));
                retry.MoveOthers(Scan(null), []); retry.MoveOthers(Scan(null), []);
                Require(Has([]) && Lines(retried).Length == 1 && Lines(retried)[0].Contains("not moved for now"), "unreadable: logged once");
                retry.MoveOthers(Scan(), []); retry.MoveOthers(Scan(), []);
                Require(Has(sets) && Lines(retried).Length == 2 && Lines(retried)[1].Contains("Moved to DCS's common cores"), "moved once it can be read");
                Require(retry.RestoreOnce() == 1 && Has([]), "and put back");

                // Skipped as this very process: left alone also when its CPUs are free again.
                var skipped = Root("skipped");
                var skip = Helper(skipped);
                Require(ProcessCpuSets.Set(self.Id, start, all[^1..]), "planted elsewhere");
                skip.MoveOthers(Scan(), []);
                Require(ProcessCpuSets.Set(self.Id, start, []), "free again");
                skip.MoveOthers(Scan(), []);
                Require(Has([]) && Lines(skipped).Length == 1, "still left alone");
            }
            finally { ProcessCpuSets.Set(self.Id, start, []); }
        });

        test("CPU Boost gives up waiting once the launched DCS is gone and none started within the restart window; a launcher window keeps it waiting", () =>
        {
            var exe = @"C:\DCS World\bin\DCS.exe";
            var t0 = new DateTime(2026, 12, 13, 12, 0, 0, DateTimeKind.Utc);
            var grace = TimeSpan.FromSeconds(30);
            var lastSeen = t0;
            DcsCandidate Dcs(int pid, string? image = @"C:\DCS World\bin\DCS.exe", bool server = false) => new(pid, t0.ToLocalTime(), image, server);
            // The launched process (DCS's launcher window, any length of time) keeps the wait going.
            Require(!BoostRuntime.LaunchedDcsGone([Dcs(100)], 100, exe, ref lastSeen, t0.AddMinutes(4), grace) && lastSeen == t0.AddMinutes(4), "launcher alive");
            // It ended: 30 s for DCS to start again (the Steam edition's restart, the launcher's Play).
            Require(!BoostRuntime.LaunchedDcsGone([], 100, exe, ref lastSeen, t0.AddMinutes(4).AddSeconds(29), grace), "inside the restart window");
            Require(!BoostRuntime.LaunchedDcsGone([Dcs(200)], 100, exe, ref lastSeen, t0.AddMinutes(4).AddSeconds(29), grace) && lastSeen == t0.AddMinutes(4).AddSeconds(29), "DCS --restarted from the same executable");
            Require(!BoostRuntime.LaunchedDcsGone([], 100, exe, ref lastSeen, t0.AddMinutes(4).AddSeconds(50), grace), "the restarted one counts from when it was last seen");
            Require(BoostRuntime.LaunchedDcsGone([], 100, exe, ref lastSeen, t0.AddMinutes(5), grace), "nothing for 30 s: give up");
            // Neither a dedicated server, another install, nor a DCS whose path cannot be read keeps it waiting; without an
            // executable any game DCS does.
            lastSeen = t0;
            Require(BoostRuntime.LaunchedDcsGone([Dcs(300, server: true), Dcs(301, @"D:\Other DCS\bin\DCS.exe"), Dcs(302, image: null)], 100, exe, ref lastSeen, t0.AddSeconds(31), grace), "server, other install, unreadable path");
            lastSeen = t0;
            Require(!BoostRuntime.LaunchedDcsGone([Dcs(301, @"D:\Other DCS\bin\DCS.exe")], 100, null, ref lastSeen, t0.AddSeconds(31), grace), "no executable: any game DCS");
        });

        test("CPU Boost ledgers record UTC start times and still restore from ledgers that hold local ones", () =>
        {
            var local = new DateTime(2026, 7, 1, 10, 0, 0, DateTimeKind.Local);
            BoostChange Change(long ticks, string name = "Tobii.Service") => new(10, name, ticks, 0, "Normal", 0, "Normal");
            Require(BoostRuntime.StartTicks(local) == local.ToUniversalTime().Ticks, "UTC ticks");
            Require(BoostRuntime.SameRecordedProcess(Change(local.ToUniversalTime().Ticks), "Tobii.Service", local), "new ledger");
            Require(BoostRuntime.SameRecordedProcess(Change(local.Ticks), "tobii.service", local), "old ledger with local ticks");
            Require(!BoostRuntime.SameRecordedProcess(Change(local.AddSeconds(1).Ticks), "Tobii.Service", local) && !BoostRuntime.SameRecordedProcess(Change(local.Ticks, "other"), "Tobii.Service", local), "another process");
            // Against a real process (this one), nothing to change: both formats match, a wrong start time does not.
            using var self = System.Diagnostics.Process.GetCurrentProcess();
            var priority = self.PriorityClass.ToString();
            int? Restore(long ticks)
            {
                var path = Make("boost-ledger-ticks/" + Guid.NewGuid().ToString("N") + ".json", JsonData.Serialize(new[] { new BoostChange(self.Id, self.ProcessName, ticks, 0, priority, 0, priority) }));
                return BoostRuntime.RestoreLedgerFile(path);
            }
            Require(Restore(BoostRuntime.StartTicks(self.StartTime)) == 1 && Restore(self.StartTime.Ticks) == 1 && Restore(self.StartTime.Ticks - TimeSpan.TicksPerHour * 13) == 0, "restore from new, old and wrong ledgers");
        });

        test("CPU Boost: an elevated helper's mutex and handover event let the signed-in user wait on and signal them (Medium label)", () =>
        {
            var sid = System.Security.Principal.WindowsIdentity.GetCurrent().User!.Value;
            Require(BoostRuntime.SharedSddl(sid, BoostRuntime.EventUserRights) == $"D:(A;;0x100002;;;{sid})(A;;0x100002;;;IU)(A;;GA;;;BA)(A;;GA;;;SY)S:(ML;;NW;;;ME)", "event SDDL");
            Require(BoostRuntime.SharedSddl(sid, BoostRuntime.MutexUserRights).StartsWith($"D:(A;;0x100001;;;{sid})", StringComparison.Ordinal), "mutex SDDL");
            // The secured creation is exercised here without elevation: the object gets exactly the user rights asked for.
            var mutexName = @"Local\DcsControlTests.Boost." + Guid.NewGuid().ToString("N");
            using (var mutex = BoostRuntime.OpenOrCreateMutex(mutexName, elevated: true))
            {
                var rules = mutex.GetAccessControl().GetAccessRules(true, false, typeof(System.Security.Principal.SecurityIdentifier)).Cast<System.Security.AccessControl.MutexAccessRule>().ToArray();
                Require(rules.Any(r => r.IdentityReference.Value == sid && (int)r.MutexRights == 0x100001) && rules.Any(r => r.IdentityReference.Value == "S-1-5-4"), "user and interactive: synchronize + modify");
                Require(mutex.WaitOne(0), "owned"); mutex.ReleaseMutex();
                Require(Mutex.TryOpenExisting(mutexName, out var again), "opened by name"); again!.Dispose();
            }
            var eventName = @"Local\DcsControlTests.Handover." + Guid.NewGuid().ToString("N");
            using (var handover = BoostRuntime.OpenOrCreateHandover(eventName, elevated: true))
            {
                var rules = handover.GetAccessControl().GetAccessRules(true, false, typeof(System.Security.Principal.SecurityIdentifier)).Cast<System.Security.AccessControl.EventWaitHandleAccessRule>().ToArray();
                Require(rules.Any(r => r.IdentityReference.Value == sid && (int)r.EventWaitHandleRights == 0x100002), "user: synchronize + modify state");
                Require(!handover.WaitOne(0), "created not set");
                Require(EventWaitHandle.TryOpenExisting(eventName, out var other), "opened by name");
                using (other) other!.Set();
                Require(handover.WaitOne(0) && !handover.WaitOne(0), "auto-reset, as before");
            }
            // Not elevated: created as before (default security).
            using (var plain = BoostRuntime.OpenOrCreateHandover(@"Local\DcsControlTests.Plain." + Guid.NewGuid().ToString("N"), elevated: false)) Require(!plain.WaitOne(0));
        });
    }

    // BoostTests.cs's single-CCD 9800X3D block (a const there, so repeated here).
    const string Ryzen9800X3DCpuInfo =
        "CPU cores: 8, threads: 16\nCPU: AMD Ryzen 7 9800X3D 8-Core Processor\n" +
        "logical cores with performance class 6: {4, 5, 6, 7}\nlogical cores with performance class 5: {8, 9}\n" +
        "logical cores with performance class 4: {2, 3}\nlogical cores with performance class 3: {10, 11}\n" +
        "logical cores with performance class 2: {0, 1}\nlogical cores with performance class 1: {12, 13}\n" +
        "logical cores with performance class 0: {14, 15}\ncommon cores: {10, 11, 0, 1, 12, 13, 14, 15}\n" +
        "render cores: {4, 5, 6, 7, 8, 9, 2, 3}\nIO cores: {}\nunavailable cores: {}\n";
}
