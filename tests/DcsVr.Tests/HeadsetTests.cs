using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Headsets and routes: setup detection, readiness, refresh rates, the Sboys driver and Virtual Desktop.</summary>
static class HeadsetTests
{
    internal const string Vdxr = @"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json";
    internal const string MetaRuntime = @"C:\Program Files\Oculus\Support\oculus-runtime\oculus_openxr_64.json", SteamVrRuntime = @"C:\Program Files (x86)\Steam\steamapps\common\SteamVR\steamxr_win64.json";

    public static void Register()
    {
        Test("The app and Match refresh use the rate DCS is told: the panel's, confirmed by the compositor just now, else none", () =>
        {
            var (previous, clock) = (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.Clock);
            void Headset(string name, double? panel, double[] rates, int age = 0)
            {
                PimaxLog(HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(root, "pimax-app-" + name), panel, rates, age);
            }
            var match = new VrProfile { FrameGen = FrameGeneration.Off, FpsLimit = FpsLimitMode.MatchRefresh };
            var own = new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["graphics.maxFPS"] = "180" } };
            try
            {
                Headset("90", 89.999863, SteadyHz(89.996));
                Require(HeadsetRefresh.Detect(RuntimeKind.Pimax) is { Hz: 90, Source: "Pimax Play" }, "read");
                var read = HeadsetRefresh.Resolve(match with { HeadsetRefreshHz = 72 });
                Require(read is { HeadsetRefreshHz: 90, RefreshUnknown: false } && FramePacing.RequestedCap(read) == 90, "Match refresh follows the headset");
                Require(FramePacing.Checks(read, own).Single(c => c.Id == "refresh-rate").State == CheckState.Pass, "a read rate needs no confirmation");
                var hand = HeadsetRefresh.Resolve(match with { HeadsetRefreshHz = 72, RefreshFromHeadset = false });
                Require(FramePacing.RequestedCap(hand) == 72 && FramePacing.Checks(hand, own).Single(c => c.Id == "refresh-rate").State == CheckState.Manual, "a rate set by hand is used as set");
                // Each of these gave a rate before: 60 for a 120 Hz headset just after a Pimax start, and the last one for a past session.
                foreach (var (name, panel, rates, age) in new (string, double?, double[], int)[] { ("half", 120, SteadyHz(60), 0), ("old", 90, SteadyHz(90), 60), ("standby", 90, [.. SteadyHz(90), .. SteadyHz(12.86, 5)], 0), ("nopanel", null, SteadyHz(90), 0) })
                {
                    Headset(name, panel, rates, age);
                    Require(HeadsetRefresh.Detect(RuntimeKind.Pimax) is null, name + ": unknown");
                    foreach (var limit in new[] { match, match with { FrameGen = FrameGeneration.Nvidia, FpsLimit = FpsLimitMode.Preserve } })
                    {
                        var unknown = HeadsetRefresh.Resolve(limit);
                        Require(unknown.RefreshUnknown && FramePacing.RequestedCap(unknown) is null, name + ": no limit is derived, neither from 60 nor from the profile's 90");
                        var plan = FramePacing.Describe(unknown, own);
                        Require(plan is { RefreshHz: null, RequiredRenderedFps: null, ConfiguredOutputCeiling: null, DcsCap: 180 } && plan.CapDescription.Contains("not known now"), name + ": said as such, " + plan.CapDescription);
                        var checks = FramePacing.Checks(unknown, new() { DcsSettings = new Dictionary<string, string> { ["graphics.maxFPS"] = "45" } });
                        Require(checks.Single(c => c.Id == "refresh-rate") is { State: CheckState.Manual } check && check.Detail.StartsWith("Not known now.", StringComparison.Ordinal)
                            && checks.All(c => c.Id is not ("adaptive-cadence-cap" or "fg-key-cap")) && checks.Single(c => c.Id == "fps-under-target").Detail.StartsWith("DCS keeps your own limit of 45 FPS", StringComparison.Ordinal)
                            && FramePacing.Checks(unknown, own).All(c => c.Id != "fps-under-target"), name + ": the pilot's own limit is named, and questioned only when it is low");
                    }
                    Require(HeadsetRefresh.Resolve(match with { RefreshFromHeadset = false }) is { RefreshUnknown: false, HeadsetRefreshHz: 90 }, "set by hand stays");
                    Require(HeadsetRefresh.Resolve(match with { Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 72 }) is { RefreshUnknown: false, HeadsetRefreshHz: 72 }, "Virtual Desktop's is the profile's");
                    Require(HeadsetRefresh.Resolve(match with { Runtime = RuntimeKind.SboysSteamVr, HeadsetRefreshHz = 72 }) is { RefreshUnknown: false, HeadsetRefreshHz: 72 }, "and so is SteamVR's while it has none set");
                }
                Require(!JsonData.Serialize(HeadsetRefresh.Resolve(match)).Contains("refreshUnknown", StringComparison.OrdinalIgnoreCase), "never saved");
            }
            finally { (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.Clock) = (previous, clock); }
        });
        Test("DCS is told the headset's refresh rate at launch only when the panel's line and the compositor's last reports agree", () =>
        {
            var folder = Path.Combine(root, "pimax-panel"); Directory.CreateDirectory(folder);
            void Log(double? panel, double[] rates, int age = 0, int missed = 0) => PimaxLog(folder, panel, rates, age, missed);
            double[] Steady(double hz, int n = 15) => SteadyHz(hz, n);
            var clock = HeadsetRefresh.Clock;
            var previous = HeadsetRefresh.PimaxRuntimeFolder; HeadsetRefresh.PimaxRuntimeFolder = folder;
            try
            {
                string? Told(VrProfile? p = null) => HeadsetRefresh.ForModule(p ?? new VrProfile());
                Log(89.999863, Steady(89.996));
                Require(Told() == "90" && Told(new VrProfile { RefreshFromHeadset = false }) == "90", "both agree");
                Require(Told(new VrProfile { Desktop = true }) is null && Told(new VrProfile { Runtime = RuntimeKind.VirtualDesktop }) is null && Told(new VrProfile { Runtime = RuntimeKind.SboysSteamVr }) is null, "only where it is measured");
                var f = LaunchFixture("headset-rate");
                Require(f.Service.PrepareLaunchApplied().Environment.TryGetValue(HeadsetRefresh.LaunchVariable, out var told) && told == "90", "passed to DCS at launch");
                Require(!f.Service.PrepareLaunchApplied(in2D: true).Environment.ContainsKey(HeadsetRefresh.LaunchVariable), "not in 2D");
                Log(120, Steady(60)); Require(Told() is null, "half the panel's rate after a Pimax start");
                Require(!f.Service.PrepareLaunchApplied().Environment.ContainsKey(HeadsetRefresh.LaunchVariable), "nothing passed then");
                Log(120, [.. Steady(60), .. Steady(120, 4)]); Require(Told() is null, "four full-rate reports after it are not enough");
                Log(120, [.. Steady(60), .. Steady(119.9, 5)]); Require(Told() == "120", "five are");
                Log(90, [.. Steady(90), .. Steady(12.86, 5)]); Require(Told() is null, "13 Hz with no frame missed");
                Log(90, [.. Steady(90), .. Steady(12.86, 5)], missed: 77); Require(Told() == "90", "standby: 13 drawn and 77 missed are 90");
                Log(90, Steady(12.86), missed: 72); Require(Told() == "90", "the lower count of some standby phases");
                Log(120, Steady(12.86), missed: 77); Require(Told() is null, "standby at another rate than the panel's line");
                Log(90, [.. Steady(90), .. Steady(12.86, 2), 50, .. Steady(90, 2)], missed: 77); Require(Told() is null, "the second the headset wakes up");
                Log(90, Steady(72.4)); Require(Told() is null, "the rate was changed, the panel's line is older");
                Log(90, Steady(90), age: 60); Require(Told() is null, "the last report is a minute old");
                Log(90, Steady(90, 3)); Require(Told() is null, "too few reports");
                Log(null, Steady(90)); Require(Told() is null, "no line of the panel (the camera's refresh_rate is not it)");
                // Only what was added is read; a line still being written waits for the next reading.
                Log(90, Steady(90)); Require(Told() == "90");
                var open = Directory.GetFiles(folder).Single(); var stamp = HeadsetRefresh.Clock().ToString("yy-MM-dd HH:mm:ss.fff", System.Globalization.CultureInfo.InvariantCulture);
                File.AppendAllText(open, "[" + stamp + "][1][info][PSRV] 0 Normal rendering fps:(a:45.1,c:60.0"); Require(Told() == "90", "a half-written report");
                File.AppendAllText(open, "00) Missed:(a:0,c:0,bl:0)\n"); Require(Told() is null, "it disagrees once complete");
                File.AppendAllText(open, string.Concat(Enumerable.Repeat("[" + stamp + "][1][info][PSRV] 0 Normal rendering fps:(a:45.1,c:90.0) Missed:(a:0,c:0,bl:0)\n", 5))); Require(Told() == "90", "five later ones agree");
                File.AppendAllText(open, "[" + stamp + "][1][info][PSRV] eyeSize h: 4814 eyeSize w: 5200 refresh_rate:72.400000 driver_value: 1\n"); Require(Told() is null, "a new panel line starts over");
                Directory.Delete(folder, true); Require(Told() is null, "no log");
            }
            finally { (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.Clock) = (previous, clock); }
        });
        Test("GPU detection counts only the graphics cards present now, not a removed one Windows still lists", () =>
        {
            // A fake display class: the NVIDIA card this PC had before (its subkey stays), the AMD card now, a virtual display.
            var keyPath = @"Software\DcsControlTests\display-" + Guid.NewGuid().ToString("N");
            using (var display = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(keyPath))
                try
                {
                    void Adapter(string sub, string name, string device) { using var k = display.CreateSubKey(sub); k.SetValue("DriverDesc", name); k.SetValue("MatchingDeviceId", device); k.SetValue("DriverVersion", "1.0"); }
                    Adapter("0000", "NVIDIA GeForce RTX 3080", @"pci\ven_10de&dev_2206");
                    Adapter("0001", "AMD Radeon RX 7900 XTX", @"pci\ven_1002&dev_744c");
                    Adapter("0002", "Parsec Virtual Display Adapter", @"root\parsecvda");
                    using (display.CreateSubKey("Properties")) { }
                    var present = GpuInfo.ReadAdapters(display, new HashSet<string>(["0001", "0002"]));
                    Require(present is [{ Name: "AMD Radeon RX 7900 XTX", Vendor: "AMD" }] && EngineOptimizations.AmdOnly(present), "the removed NVIDIA card does not count: " + string.Join(", ", present));
                    var unknown = GpuInfo.ReadAdapters(display, null);
                    Require(unknown.Count == 2 && !EngineOptimizations.AmdOnly(unknown), "presence unknown: every real adapter counts, as before");
                    Require(GpuInfo.ReadAdapters(null, null).Count == 0, "no display class");
                    // SetupAPI listing no display driver at all is "unknown", not "none present": every card still counts.
                    var empty = GpuInfo.PresenceFilter(new HashSet<string>(StringComparer.OrdinalIgnoreCase));
                    Require(empty is null && GpuInfo.ReadAdapters(display, empty).Count == 2, "an empty present set does not hide every adapter");
                    Require(GpuInfo.PresenceFilter(new HashSet<string>(["0001"])) is { Count: 1 }, "a found set is kept");
                }
                finally { Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(keyPath, false); }
        });
        Test("Other environments: AMD/Intel graphics, OpenBeta Saved Games, 3× at 72 Hz, small CPUs, short profile names", () =>
        {
            // NVIDIA-only processing on an AMD or Intel card is refused with what to choose instead; FidelityFX is fine.
            var previous = GpuInfo.Adapters;
            try
            {
                GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")];
                var issues = ProfileValidation.Validate(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, NeuralRuntimePath = @"C:\x\nvngx_dlssnr.dll", FrameGen = FrameGeneration.Nvidia });
                Require(issues.Any(i => i.Code == "dlss-gpu" && i.Message.Contains("AMD Radeon")) && issues.Any(i => i.Code == "framegen-gpu" && i.Message.Contains("FidelityFX")));
                Require(!ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.FidelityFx }).Any(i => i.Code.EndsWith("-gpu")), "FidelityFX runs anywhere");
                Require(!ProfileValidation.Validate(new VrProfile { Desktop = true, FrameGen = FrameGeneration.Nvidia }).Any(i => i.Code.EndsWith("-gpu")), "Optimizations only runs none of it");
                GpuInfo.Adapters = () => [];
                Require(!ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Any(i => i.Code.EndsWith("-gpu")), "unknown adapters block nothing");
                GpuInfo.Adapters = () => [new("NVIDIA GeForce GTX 1080 Ti", "NVIDIA", "32.0")];
                Require(!GpuInfo.HasNvidiaRtx && GpuInfo.IsNvidiaRtx(new("NVIDIA RTX A4000", "NVIDIA", null)) && !GpuInfo.IsNvidiaRtx(new("Intel Arc A770", "Intel", null)));
                // GitHub #33: a compatibility-patched DLSS 5 runtime on an RTX 50 card gets one info line; never on RTX 20-40.
                GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5070 Ti", "NVIDIA", "32.0")];
                Require(GpuInfo.PatchedRuntimeNote(true) == "Patched copy for RTX 20-40 cards. Your RTX 50 runs NVIDIA's original file." && GpuInfo.PatchedRuntimeNote(false) is null, "RTX 50 note");
                GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0")];
                Require(GpuInfo.PatchedRuntimeNote(true) is null, "RTX 40 needs the patch: no note");
                // NVIDIA's original file on RTX 20-40 only: DLSS 5 will not apply, said where the saved copy is shown.
                Require(GpuInfo.RuntimeNote(false) is { } original && original.Contains("only on RTX 50") && original.Contains("RTX 4090") && GpuInfo.RuntimeNote(true) is null, "RTX 40 original note");
                GpuInfo.Adapters = () => [new("NVIDIA RTX A4000", "NVIDIA", "32.0")];
                Require(GpuInfo.RuntimeNote(false) is null, "a workstation card is not judged by name");
                GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5070 Ti", "NVIDIA", "32.0")];
                Require(GpuInfo.RuntimeNote(false) is null && GpuInfo.RuntimeNote(true) == GpuInfo.PatchedRuntimeNote(true), "RTX 50: only the patched note");
                GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0")];
                GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5090", "NVIDIA", "32.0"), new("NVIDIA GeForce RTX 3060", "NVIDIA", "32.0")];
                Require(GpuInfo.PatchedRuntimeNote(true) is null, "an older RTX card next to it: no note");
                GpuInfo.Adapters = () => [];
                Require(GpuInfo.PatchedRuntimeNote(true) is null, "unknown adapters: no note");
            }
            finally { GpuInfo.Adapters = previous; }
            // The Saved Games folder DCS uses comes from dcs_variant.txt.
            Make("variant/openbeta/dcs_variant.txt", "openbeta\r\n"); Make("variant/stable/bin/DCS.exe", "fixture");
            Require(WindowsInventory.DcsVariantFolder(Path.Combine(root, "variant/openbeta")) == "DCS.openbeta" && WindowsInventory.DcsVariantFolder(Path.Combine(root, "variant/stable")) is null && WindowsInventory.DcsVariantFolder(null) is null);
            // 3× at 72 Hz asks DCS for no less than its minimum.
            Require(FramePacing.RequestedCap(new() { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 72, FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 3 }) == 30);
            // A small CPU: background apps never land on DCS's render cores, the headset services are not squeezed.
            var small = CpuTopology.LimitToSystem(new CpuTopology(CoreRankingSource.DcsLog, "4 cores", 8, [0, 1, 2, 3], [4, 5], [3, 6, 7]), 1, 0xFF, 8);
            Require(small.HasRanking && !small.BackgroundCores.Contains(3) && small.VrRuntimeCores.Count == 0, "small CPU");
            // ... and the plan says they stay, instead of listing them for "Common cores (none)" (the helper moves none of them).
            var smallPlan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, small, BoostFixture());
            Require(!smallPlan.Processes.Any(p => p.Category == "VR runtime") && smallPlan.Notes.Any(n => n.StartsWith("Headset services stay on every CPU", StringComparison.Ordinal)), "small CPU plan");
            // A missing runtime names the route's own software: SteamVR cannot fix the Pimax route, nor Pimax Play the Sboys one.
            Require(HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("Pimax Play") && !HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("SteamVR") && HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("Optimizations only")
                && HeadsetRoute.RuntimeMissing(RuntimeKind.SboysSteamVr).Contains("SteamVR") && !HeadsetRoute.RuntimeMissing(RuntimeKind.SboysSteamVr).Contains("Pimax"), "runtime missing per route");
            // An 8.3 short name of the profile folder is removed from the diagnostic package too.
            Require(!Diagnostics.Redactor("Giuseppe", @"C:\Users\Giuseppe", "PC-01")(@"TEMP=C:\Users\GIUSEP~1\AppData\Local\Temp").Contains("GIUSEP"));
            // A PC named after its user becomes <pc>, not "<user>-PC" (GitHub #31).
            var namedPc = Diagnostics.Redactor("John", @"C:\Users\John", "JOHN-PC")("COMPUTERNAME=JOHN-PC USERNAME=John");
            Require(namedPc == "COMPUTERNAME=<pc> USERNAME=<user>", namedPc);
        });
        Test("Steam libraries detect escaped paths and ignore app IDs", () =>
        {
            var steam = Path.GetFullPath(Path.Combine(root, "steam-discovery")); var library = Path.GetFullPath(Path.Combine(root, "steam-library"));
            Make("steam-discovery/steamapps/libraryfolders.vdf", "\"libraryfolders\" { \"0\" { \"path\" \"" + library.Replace("\\", "\\\\") + "\" \"apps\" { \"250820\" \"1234\" } } }");
            Require(WindowsInventory.SteamLibraries(steam).SequenceEqual(new[] { steam, library }));
        });
        Test("SteamVR is found past a folder it was moved away from", () =>
        {
            Make("steamvr-old/drivers/gamepad/readme.txt", ""); var real = Make("steamvr-real/steamxr_win64.json", "{}");
            string old = Path.Combine(root, "steamvr-old"), here = Path.Combine(root, "steamvr-real");
            Require(WindowsInventory.SteamVrManifest(["C:\\a\0b", @"C:\" + new string((char)120, 40000), here]) == Path.GetFullPath(real), "a broken folder in Windows is passed over");
            Require(WindowsInventory.SteamVrManifest([null, "", old, here]) == Path.GetFullPath(real), "the folder that holds the manifest");
            Require(WindowsInventory.SteamVrManifest([null, "", old]) is null, "leftovers alone are not SteamVR");
        });
        Test("Driver checks distinguish registration, missing DLL and SteamVR blocking", () =>
        {
            var directory = Path.Combine(root, "registered-driver"); Make("registered-driver/driver.vrdrivermanifest", "{\"name\":\"CustomHeadsetOpenVR\"}");
            var config = Path.Combine(root, "driver-config");
            var registration = Make("driver-registration.json", JsonData.Serialize(new { external_drivers = new[] { directory }, config = new[] { config } }));
            var facts = WindowsInventory.ReadDrivers(registration, null, []); Require(facts.Count == 1 && !facts[0].LibraryExists && !facts[0].Blocked);
            var dll = Path.Combine(directory, "bin/win64/driver_CustomHeadsetOpenVR.dll"); Directory.CreateDirectory(Path.GetDirectoryName(dll)!);
            File.Copy(Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), dll);
            Make("driver-config/steamvr.vrsettings", "{\"driver_CustomHeadsetOpenVR\":{\"blocked_by_safe_mode\":true}}");
            facts = WindowsInventory.ReadDrivers(registration, null, []); Require(facts[0].LibraryExists && facts[0].Blocked);
        });
        Test("Readiness rejects absent Sboys registration and gaze instead of claiming success", () =>
        {
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
            var report = Readiness.Check(p, new(), new ControlService(root, Path.Combine(root, "readiness-missing/state")));
            Require(!report.CanPrepare && report.Checks.Any(c => c.Id == "sboys-registration" && c.State == CheckState.Error) && report.Checks.Any(c => c.Id == "gaze-bridge" && c.State == CheckState.Error));
        });
        Test("Readiness accepts registered driver and enabled gaze DLL as file facts only", () =>
        {
            var dll = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
            var report = Readiness.Check(p, new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false)], Layers = [new("Fixture", Make("readiness-present/gaze.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"x.dll\",\"api_version\":\"1.0\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers\"}}"), true, "XR_APILAYER_MBUCCHIA_eye_trackers", dll, true)] }, new ControlService(root, Path.Combine(root, "readiness-present/state")));
            Require(report.Checks.Single(c => c.Id == "sboys-registration").State == CheckState.Pass && report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Pass);
            Require(report.Checks.All(c => c.Id != "sboys-tracking")); // tracking does not change deployment
        });
        Test("Readiness rejects a Sboys beta driver when preparing the pinned release", () =>
        {
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, Gaze = GazeMode.Fixed };
            var report = Readiness.Check(p, new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, "1.3.0-beta.2")] }, new ControlService(root, Path.Combine(root, "readiness-beta/state")));
            Require(report.Checks.Single(c => c.Id == "sboys-version").State == CheckState.Error && !report.CanPrepare);
        });
        Test("Fixed focus avoids a gaze dependency without silently switching mode", () =>
        {
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, Gaze = GazeMode.Fixed };
            var report = Readiness.Check(p, new(), new ControlService(root, Path.Combine(root, "readiness-fixed/state")));
            Require(report.Checks.All(c => c.Id != "gaze-bridge") && p.Gaze == GazeMode.Fixed);
        });
        Test("The Sboys tool keeps one folder: SteamVR runs its driver from there", () =>
        {
            var package = PackageCatalog.Get("sboys"); var state = Path.GetFullPath(Path.Combine(root, "sboys-tool/state")); var cache = new ComponentCache(Path.Combine(state, "cache"));
            var archive = Path.Combine(workspace, ".cache/packages", package.ArchiveName);
            // A test's state folder keeps the tool inside itself; the pilot's own is outside the state folder, which can be deleted.
            var folder = PackageCatalog.SboysFolder(state);
            Require(folder == Path.Combine(state, "tools", "CustomHeadset-" + package.Version), folder);
            Require(!PackageCatalog.SboysFolder(ControlService.DefaultStateRoot).StartsWith(ControlService.DefaultStateRoot + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)
                && PackageCatalog.SboysFolder(ControlService.DefaultStateRoot).EndsWith(Path.Combine("Programs", "CustomHeadset-" + package.Version), StringComparison.Ordinal), "outside the state folder");
            Require(cache.Unpack(package, archive, folder) == folder);
            var driver = Directory.EnumerateDirectories(folder, "CustomHeadsetOpenVR", SearchOption.AllDirectories).Single();
            var tool = Directory.EnumerateFiles(folder, "custom-headset-gui.exe", SearchOption.AllDirectories).Single();
            // The tool looks for the driver next to its own folder, and SteamVR's registration names that folder.
            Require(Path.GetFullPath(Path.Combine(Path.GetDirectoryName(tool)!, "../CustomHeadsetOpenVR")) == driver);
            var registration = Make("sboys-tool/openvrpaths.vrpath", JsonData.Serialize(new { external_drivers = new[] { driver } }));
            var found = WindowsInventory.ReadDrivers(registration, null, []);
            Require(found.Count == 1 && found[0] is { Name: "CustomHeadsetOpenVR", LibraryExists: true, Blocked: false } && found[0].Version == package.Version
                && GazeBridge.RuntimeProvidesGaze(new() { Drivers = found }), "registered in place");
            // Again while SteamVR has the driver open: nothing is written. A changed file is refused while it is in use, mended after.
            var library = Path.Combine(driver, "bin/win64/driver_CustomHeadsetOpenVR.dll"); var written = File.GetLastWriteTimeUtc(library);
            using (new FileStream(library, FileMode.Open, FileAccess.Read, FileShare.Read)) cache.Unpack(package, archive, folder);
            Require(File.GetLastWriteTimeUtc(library) == written && !Directory.EnumerateDirectories(Path.Combine(cache.DirectoryPath, "staging")).Any(), "kept as it is, no copy left");
            var original = Hashing.FileSha256(library); File.AppendAllText(library, "changed");
            using (new FileStream(library, FileMode.Open, FileAccess.Read, FileShare.Read)) Throws<InvalidOperationException>(() => cache.Unpack(package, archive, folder));
            cache.Unpack(package, archive, folder); Require(Hashing.FileSha256(library) == original, "mended");
            // The clean-up of old copies never reaches it; a library the package does not have is refused.
            cache.RemoveStaleStaging(TimeSpan.Zero, TimeSpan.Zero); Require(File.Exists(library));
            var stranger = Make(Path.GetRelativePath(root, Path.Combine(driver, "bin/win64/version.dll")), "x");
            Throws<InvalidDataException>(() => cache.Unpack(package, archive, folder)); File.Delete(stranger);
            Throws<InvalidDataException>(() => cache.Unpack(package, Make("sboys-tool/bad.zip", "bad"), folder));
        });
        Test("Pimax Smart Smoothing is read from Pimax Play's runtime settings (GitHub #37)", () =>
        {
            var folder = Path.Combine(root, "pimax-runtime-smoothing"); Directory.CreateDirectory(folder);
            var file = Path.Combine(folder, "profile.json");
            var previous = HeadsetRefresh.PimaxRuntimeFolder;
            HeadsetRefresh.PimaxRuntimeFolder = folder;
            try
            {
                CheckState StateOf(VrProfile p) => FramePacing.Checks(p, new()).Single(c => c.Id == "runtime-reprojection").State;
                var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia };
                // The shape Pimax Play writes: an empty key, nulls, the switch among other dbg_ keys.
                File.WriteAllText(file, "{\n   \"\" : null,\n   \"DebugOnly\" : null,\n   \"dbg_asw_enable\" : 0,\n   \"ipd\" : 0.0635\n}\n");
                Require(FramePacing.PimaxSmartSmoothing(folder) == false && StateOf(fg) == CheckState.Pass, "off is read as off");
                // Worded as what the file says, not as a certainty: the file could be stale or read wrong.
                Require(FramePacing.Checks(fg, new()).Single(c => c.Id == "runtime-reprojection").Detail.StartsWith("According to Pimax's settings file, Smart Smoothing is off in Pimax Play", StringComparison.Ordinal));
                File.WriteAllText(file, "{ \"dbg_asw_enable\" : 1 }");
                Require(FramePacing.PimaxSmartSmoothing(folder) == true && StateOf(fg) == CheckState.Warning, "on is a warning");
                Require(FramePacing.Checks(fg, new()).Single(c => c.Id == "runtime-reprojection").Detail.StartsWith("According to Pimax's settings file, Smart Smoothing is on in Pimax Play", StringComparison.Ordinal));
                // Not read on another route: Virtual Desktop keeps its SSW reminder, the Sboys route its SteamVR one.
                Require(StateOf(fg with { Runtime = RuntimeKind.VirtualDesktop }) == CheckState.Manual && StateOf(fg with { Runtime = RuntimeKind.SboysSteamVr }) == CheckState.Manual);
                foreach (var unknown in new[] { "{ \"ipd\" : 0.06 }", "{ \"dbg_asw_enable\" : 2 }", "{ \"dbg_asw_enable\" : \"0\" }", "not json", "[]" })
                {
                    File.WriteAllText(file, unknown);
                    Require(FramePacing.PimaxSmartSmoothing(folder) is null && StateOf(fg) == CheckState.Manual, "unknown stays manual: " + unknown);
                }
                File.Delete(file);
                Require(FramePacing.PimaxSmartSmoothing(folder) is null && StateOf(fg) == CheckState.Manual, "no file stays manual");
                // The lock to half the refresh rate: from the runtime's file, else from Pimax Play's; said only when it is on.
                var settings = Path.Combine(folder, "global.json"); var settingsBefore = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = settings;
                try
                {
                    bool Said(VrProfile p) => FramePacing.Checks(p, new()).Any(c => c.Id == "pimax-half-rate" && c.State == CheckState.Warning);
                    Require(!Said(fg), "no file");
                    File.WriteAllText(settings, "{\"runtime_dbg_force_framerate_divide_by\":1}"); Require(!Said(fg), "off");
                    File.WriteAllText(settings, "{\"runtime_dbg_force_framerate_divide_by\":2}"); Require(Said(fg) && !Said(fg with { Runtime = RuntimeKind.VirtualDesktop }) && !Said(fg with { Desktop = true }), "on");
                    File.WriteAllText(file, "{\"dbg_force_framerate_divide_by\":1}"); Require(!Said(fg), "the runtime's own value first");
                    File.WriteAllText(settings, "{\"runtime_dbg"); File.Delete(file); Require(!Said(fg), "half written: nothing said");
                    // Pimax's GPU upscaling: only where DCS already runs DLSS. Center Rendering: only with SteamVR, next to Quad Views or foveated DLSS.
                    var dlss = new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["graphics.Upscaling"] = "\"DLSS\"" } };
                    bool Says(string id, VrProfile p, InventorySnapshot? i = null) => FramePacing.Checks(p, i ?? dlss).Any(c => c.Id == id && c.State == CheckState.Warning);
                    var steam = fg with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
                    Require(!Says("pimax-upscaling", fg) && !Says("pimax-center-rendering", steam) && PimaxSettings.Describe(folder) is null, "no file");
                    File.WriteAllText(settings, "{\"runtime_gpu_upscaling_algorithm\":1,\"runtime_enable_foveated_rendering\":1}");
                    Require(Says("pimax-upscaling", fg) && !Says("pimax-upscaling", fg, new()) && !Says("pimax-upscaling", steam) && !Says("pimax-upscaling", fg with { Desktop = true }), "upscaling");
                    Require(Says("pimax-center-rendering", steam) && !Says("pimax-center-rendering", fg) && !Says("pimax-center-rendering", steam with { QuadViews = QuadProvider.None, NeuralRendering = false, FoveatedDlss = false }), "Center Rendering");
                    File.WriteAllText(file, "{\"gpu_upscaling_algorithm\":0,\"enable_foveated_rendering\":0,\"Pimax K11\":{\"fov_level\":0}}");
                    Require(!Says("pimax-upscaling", fg) && !Says("pimax-center-rendering", steam) && PimaxSettings.Describe(folder) == "at their defaults" && PimaxFovea.NativeOffText() == PimaxFovea.NativeOffWarning, "the values in force first");
                    // What the report names: lens offsets give the eyes images of different sizes (GitHub #78).
                    File.WriteAllText(file, "{\"pixels_per_display_pixel_rate\":1.25,\"Pimax P3C9\":{\"lens_horizontal_offset_0\":0.0016,\"lens_horizontal_offset_1\":0,\"fov_level\":9},\"Pimax K11\":{\"fov_level\":0}}");
                    Require(PimaxSettings.Describe(folder) == "Pimax P3C9: lens offset across 1.6 mm left eye, 0 mm right eye, field of view level 9; render quality 1.25", PimaxSettings.Describe(folder) ?? "none");
                    Require(PimaxFovea.NativeOffText().StartsWith("Pimax turns its own Quad Views off while a custom field of view is set", StringComparison.Ordinal), "why Pimax's own is off");
                }
                finally { PimaxFovea.SettingsPath = settingsBefore; }
            }
            finally { HeadsetRefresh.PimaxRuntimeFolder = previous; }
        });
        Test("Other limiters and motion smoothing stay manual checks", () =>
        {
            var checks = FramePacing.Checks(new() { FrameGen = FrameGeneration.Nvidia }, new());
            Require(checks.Single(c => c.Id == "external-limiters").State == CheckState.Manual && checks.Single(c => c.Id == "runtime-reprojection").State == CheckState.Manual);
            Require(FramePacing.Checks(new(), new()).All(c => c.Id != "runtime-reprojection"));
            // Foveated frame generation: both halves are written together, only where it was flown; the buffer keeps the pilot's choice.
            var fov = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, FrameGenFoveated = true };
            Require(fov.UsesFoveatedFrameGen && fov.FrameGenDeepPipeline);
            var fovOfxr = ConfigurationWriters.Ofxr(fov);
            Require(ConfigurationWriters.QuadViews(fov).Contains("dcsvr_two_layers=2") && fovOfxr.Contains("\nfoveated_layers=1\n") && fovOfxr.Contains("\nfoveated_uncovered_fill=2\n") && fovOfxr.Contains("\nfoveated_periphery_flow_scale=100\n") && fovOfxr.Contains("\ndeep_pipeline=1\n") && fovOfxr.Contains("\npipelined_deep_hold=1\n"), "two layers, per-layer generation, the buffer as chosen");
            Require(ConfigurationWriters.Ofxr(fov with { BidirectionalFlow = true }).Contains("\nfoveated_uncovered_fill=1\n") && ConfigurationWriters.Ofxr(fov with { FrameGenDeepPipeline = false }).Contains("\ndeep_pipeline=0\n"), "the periphery-flow fill is not for bidirectional flow");
            // Focus layer: no choice any more. Foveated frame generation always writes Opaque focus (dcsvr_two_layers=2 with
            // dcsvr_two_layers_alpha=3), without it nothing; OFXR's file does not depend on it. A draft or preset of an earlier 0.7
            // build with frameGenFocusLayer (any value, Standard included) loads, the key is dropped, and Opaque focus is written.
            {
                var quad = ConfigurationWriters.QuadViews(fov);
                Require(quad.Contains("\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\ndcsvr_saccade_widening="), "foveated frame generation: Opaque focus");
                var off = ConfigurationWriters.QuadViews(fov with { FrameGenFoveated = false });
                Require(!off.Contains("dcsvr_two_layers_alpha") && !off.Contains("dcsvr_two_layers=1") && !off.Contains("dcsvr_two_layers=2"), "without foveated frame generation no two-layer line");
                foreach (var old in new[] { "Standard", "Premultiplied", "PremultipliedSrgb", "PerEye", "OpaqueFocus" })
                {
                    var oldJson = JsonData.Serialize(fov).Replace("\"frameGenFoveated\": true", "\"frameGenFoveated\": true, \"frameGenFocusLayer\": \"" + old + "\"");
                    Require(oldJson.Contains("\"frameGenFocusLayer\": \"" + old + "\""), "the older draft carries frameGenFocusLayer");
                    var loaded = JsonData.Deserialize<VrProfile>(oldJson);
                    Require(loaded.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(loaded) == quad && ConfigurationWriters.Ofxr(loaded) == fovOfxr, "an older Focus layer " + old + " loads and ends up as Opaque focus");
                    Require(!JsonData.Serialize(loaded).Contains("frameGenFocusLayer", StringComparison.OrdinalIgnoreCase), "frameGenFocusLayer is not written again");
                }
            }
            // A flight starts with a shorter hitch when the private images are named once during the loading screen and the
            // runtime swapchains are kept through the load (measured 2026-11-16: 105 ms against 483-528).
            Require(fovOfxr.Contains("\nwarm_private_images=1\n") && fovOfxr.Contains("\nlazy_runtime_reclaim_ms=60000\n") && ConfigurationWriters.Ofxr(fov with { FrameGenFoveated = false }).Contains("\nwarm_private_images=0\n") && ConfigurationWriters.Ofxr(fov with { FrameGenFoveated = false }).Contains("\nlazy_runtime_reclaim_ms=5000\n"), "the start-up keys go with foveated frame generation only");
            foreach (var no in new[] { fov with { FrameGenFoveated = false }, fov with { FrameGen = FrameGeneration.FidelityFx }, fov with { FrameGen = FrameGeneration.Off }, fov with { QuadViews = QuadProvider.PimaxNative }, fov with { QuadViews = QuadProvider.None }, fov with { QuadViewsLayerDirectory = @"C:\other" }, fov with { Desktop = true } })
                Require(!no.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(no).Contains("dcsvr_two_layers=0") && ConfigurationWriters.Ofxr(no).Contains("\nfoveated_layers=0\n") && ConfigurationWriters.Ofxr(no).Contains("\nfoveated_uncovered_fill=0\n"), "never one half without the other");
            // On where it cannot run: the profile says so (the switch stays on, so it can be turned off); not while frame generation is off.
            bool FovNeeds(VrProfile p) => ProfileValidation.Validate(p).Any(i => i.Code == "foveated-fg-needs" && i.Severity == IssueSeverity.Warning);
            Require(!FovNeeds(fov) && !FovNeeds(fov with { FrameGenFoveated = false, FrameGen = FrameGeneration.FidelityFx }) && !FovNeeds(fov with { FrameGen = FrameGeneration.Off }) && !FovNeeds(fov with { Desktop = true }), "no warning while it runs, is off, or frame generation is off");
            foreach (var idle in new[] { fov with { FrameGen = FrameGeneration.FidelityFx }, fov with { QuadViews = QuadProvider.PimaxNative }, fov with { QuadViews = QuadProvider.None }, fov with { QuadViewsLayerDirectory = @"C:\other" } })
                Require(FovNeeds(idle) && !idle.UsesFoveatedFrameGen, "on but not running: warned");
            { var vd = HeadsetRoute.WithQuest3Focus(fov with { Runtime = RuntimeKind.VirtualDesktop }); Require(vd.UsesFoveatedFrameGen && !FovNeeds(vd), "Quest 3 VD runs it too"); }
            { var sboys = fov with { Runtime = RuntimeKind.SboysSteamVr }; Require(sboys.UsesFoveatedFrameGen && !FovNeeds(sboys) && ConfigurationWriters.QuadViews(sboys).Contains("dcsvr_two_layers=2") && ConfigurationWriters.Ofxr(sboys).Contains("\nfoveated_layers=1\n"), "the Sboys route runs it too (0.7.4)"); }
            // Pimax native Quad Views with frame generation and the buffer off: said once, as a warning (GitHub #23).
            var native = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.PimaxNative, FrameGenDeepPipeline = false };
            Require(FramePacing.Checks(native, new()).Single(c => c.Id == "native-quad-buffer").State == CheckState.Warning, "native Quad Views without the buffer is warned about");
            // The frame rates it names are a third and half of this headset's refresh rate (90 Hz: 30 and 45), not always those of 90 Hz.
            Require(FramePacing.Checks(native with { RefreshFromHeadset = false, HeadsetRefreshHz = 90 }, new()).Single(c => c.Id == "native-quad-buffer").Detail.Contains("renders 30 FPS or less in scenes where it could hold 45.")
                && FramePacing.Checks(native with { RefreshFromHeadset = false, HeadsetRefreshHz = 72 }, new()).Single(c => c.Id == "native-quad-buffer").Detail.Contains("renders 24 FPS or less in scenes where it could hold 36."), "the rates follow the refresh rate");
            foreach (var fine in new[] { native with { FrameGenDeepPipeline = true }, native with { QuadViews = QuadProvider.QuadViewsFoveated }, native with { FrameGen = FrameGeneration.Off } })
                Require(FramePacing.Checks(fine, new()).All(c => c.Id != "native-quad-buffer"), "no warning with the buffer on, with Bundled, or without frame generation");
        });
        Test("Ultraleap hand tracking loads below the bundled Quad Views, only for this DCS (GitHub #20)", () =>
        {
            var exe = Make("hands-order/bin/DCS.exe", "fixture"); var options = Make("hands-order/options.lua", Lua); var runtime = Make("hands-order/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("hands-order/runtime.dll", "fixture");
            var dll = Make("hands-order/ultraleap/UltraleapHandTracking.dll", "fixture");
            string Manifest(bool canDisable) => "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"instance_extensions\":[{\"name\":\"XR_EXT_hand_tracking\",\"extension_version\":\"4\"}]" + (canDisable ? ",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"" : "") + "}}";
            var manifest = Make("hands-order/ultraleap/UltraleapHandTracking.json", Manifest(true));
            InventorySnapshot Inventory(string path, bool enabled) => new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, Layers = [new("LocalMachine", path, enabled, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] };
            DeploymentPlanner Planner() => new(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release")));
            var p = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Off };
            var plan = Planner().Build(p, Inventory(manifest, true), Path.Combine(root, "hands-order/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking", "directly below Quad Views");
            // Frame generation: OFXR asks the layer below it for global functions before that layer has an instance and Ultraleap
            // crashes on that (GitHub #35), so Ultraleap sits between Quad Views and OFXR, still below Quad Views (#20).
            var ofxr = new ComponentCache(Path.Combine(root, "hands-order/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
            var pupilDll = Make("hands-order/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            DeploymentPlanner FgPlanner() => new(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr, PupilShiftDll: pupilDll));
            var fg = p with { FrameGen = FrameGeneration.Nvidia };
            Require(FgPlanner().Build(fg, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-fg")).LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", "frame generation: above OFXR");
            var pupil = FgPlanner().Build(fg with { Gaze = GazeMode.EyeTracked, PupilShift = true }, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-pupil")).LaunchEnvironment["XR_ENABLE_API_LAYERS"];
            Require(pupil == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", "pupil shift stays first: " + pupil);
            Require(plan.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1", "the registered copy is off for this DCS");
            var written = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("hand-tracking.json")).Content);
            Require(written.Contains("UltraleapHandTracking.dll") && written.Contains("XR_EXT_hand_tracking"), "its own manifest, with the extensions it offers");
            var off = Planner().Build(p, Inventory(manifest, false), Path.Combine(root, "hands-order/managed-off"));
            // Turned off in Windows: not loaded, and its registration stays off for this DCS even if it is turned on again while the
            // profile is applied (it would load above Quad Views, #20).
            Require(!off.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("ULTRALEAP") && off.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1"
                && !off.Files.Any(f => f.Path.EndsWith("hand-tracking.json")), "a layer the user turned off stays off");
            // Registered twice (HKLM and HKCU, another disable_environment): every copy is off for DCS and one is loaded, once.
            var second = Make("hands-order/ultraleap-user/UltraleapHandTracking.json", Manifest(true).Replace("DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking", "DISABLE_ULTRALEAP_USER")); Make("hands-order/ultraleap-user/UltraleapHandTracking.dll", "fixture");
            var twice = Planner().Build(p, Inventory(manifest, true) with { Layers = [new("LocalMachine", manifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true), new("CurrentUser", second, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] }, Path.Combine(root, "hands-order/managed-twice"));
            Require(twice.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking", "loaded once: " + twice.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
            Require(twice.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1" && twice.LaunchEnvironment["DISABLE_ULTRALEAP_USER"] == "1", "both registrations off for DCS");
            // One copy on in Windows that cannot be turned off for one process loads above Quad Views anyway: no second copy below.
            var stuckManifest = Make("hands-order/ultraleap-stuck/UltraleapHandTracking.json", Manifest(false)); Make("hands-order/ultraleap-stuck/UltraleapHandTracking.dll", "fixture");
            var stuck = Planner().Build(p, Inventory(manifest, true) with { Layers = [new("LocalMachine", manifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true), new("CurrentUser", stuckManifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] }, Path.Combine(root, "hands-order/managed-stuck"));
            Require(stuck.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated", "not loaded twice: " + stuck.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
            Require(DeploymentPlanner.RegisteredLayersLoaded(p, Inventory(manifest, true)).SequenceEqual(["XR_APILAYER_ULTRALEAP_hand_tracking"]) && DeploymentPlanner.RegisteredLayersLoaded(p, Inventory(manifest, false)).Count == 0
                && DeploymentPlanner.RegisteredLayersLoaded(p with { QuadViews = QuadProvider.PimaxNative }, Inventory(manifest, true)).Count == 0, "the cheap check decides as Build");
            var native = Planner().Build(p with { QuadViews = QuadProvider.PimaxNative }, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-native"));
            Require(!native.LaunchEnvironment.ContainsKey("DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"), "without the bundled Quad Views it is left as it is");
            var fixedManifest = Make("hands-order/ultraleap-fixed/UltraleapHandTracking.json", Manifest(false)); Make("hands-order/ultraleap-fixed/UltraleapHandTracking.dll", "fixture");
            var kept = Planner().Build(p, Inventory(fixedManifest, true), Path.Combine(root, "hands-order/managed-kept"));
            Require(kept.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated", "a manifest that cannot be turned off for one process is left as it is");
        });
        Test("Sboys gaze bridge loads explicitly below Quad Views", () =>
        {
            var exe = Make("gaze-order/bin/DCS.exe", "fixture"); var options = Make("gaze-order/options.lua", Lua); var runtime = Make("gaze-order/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("gaze-order/runtime.dll", "fixture");
            Make("gaze-order/gaze/eye.dll", "fixture");
            var manifest = Make("gaze-order/gaze/eye.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"eye.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers\"}}");
            var ofxr = new ComponentCache(Path.Combine(root, "gaze-order/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, Gaze = GazeMode.EyeTracked };
            var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, SteamVrRuntime = runtime, Layers = [new("CurrentUser", manifest, true, "XR_APILAYER_MBUCCHIA_eye_trackers", Path.Combine(root, "gaze-order/gaze/eye.dll"), true)] };
            var plan = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr)).Build(p, inv, Path.Combine(root, "gaze-order/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic;XR_APILAYER_MBUCCHIA_eye_trackers");
            Require(plan.LaunchEnvironment["DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers"] == "1");
            Require(plan.Files.Any(f => f.Path.EndsWith("gaze-bridge.json") && Encoding.UTF8.GetString(f.Content).Contains("eye.dll")));
            var fixedGaze = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr)).Build(p with { Gaze = GazeMode.Fixed }, inv, Path.Combine(root, "gaze-order/managed-fixed"));
            Require(!fixedGaze.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("eye_trackers"));
        });
        Test("Readiness rejects a gaze bridge that cannot be reordered", () =>
        {
            var manifest = Make("gaze-unorderable/eye.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"eye.dll\",\"api_version\":\"1.0\"}}");
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
            var dll = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
            var report = Readiness.Check(p, new() { Layers = [new("Fixture", manifest, true, "XR_APILAYER_MBUCCHIA_eye_trackers", dll, true), new("Fixture", "toolkit.json", true, "XR_APILAYER_NOVENDOR_toolkit", dll, true)] }, new ControlService(root, Path.Combine(root, "gaze-unorderable/state")));
            Require(report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Error);
            var foreign = report.Checks.Single(c => c.Id == "implicit-layers"); Require(foreign.State == CheckState.Warning && foreign.Detail.Contains("toolkit") && !foreign.Detail.Contains("eye_trackers"));
        });
        Test("Checks: an older Microsoft C++ runtime is named by its version, missing files by name", () =>
        {
            Require(Readiness.VcRuntimeProblem([], "14.29.30139.0") == "Version 14.29.30139.0 is installed. Install Microsoft C++ x64 runtime 14.50 or newer.");
            Require(Readiness.VcRuntimeProblem(["msvcp140.dll"], "14.29.30139.0").EndsWith("Missing libraries: msvcp140.dll"));
        });
        Test("Readiness reports elevation and write access", () =>
        {
            var report = Readiness.Check(new VrProfile(), new() { DcsExecutable = Make("elevation/bin/DCS.exe", "fixture"), OptionsPath = Make("elevation/Config/options.lua", Lua) }, new ControlService(root, Path.Combine(root, "elevation/state")));
            Require(report.Checks.Single(c => c.Id == "elevation").State == (LaunchSafety.CurrentProcessElevated ? CheckState.Error : CheckState.Pass));
            Require(report.Checks.Single(c => c.Id == "write-access").State == CheckState.Pass);
            Require(LaunchSafety.CanWrite(Path.Combine(root, "elevation/Config")) && !LaunchSafety.CanWrite(Path.Combine(root, "elevation/missing")));
            Require(Directory.GetFiles(Path.Combine(root, "elevation/Config")).Length == 1);
            // Fix write access: PowerShell and icacls by full System32 path, never by bare name with administrator rights.
            var grant = LaunchSafety.GrantWriteAccessStart([@"D:\Games\DCS World's\bin\"], "S-1-5-21-1-2-3-1001");
            var script = Encoding.Unicode.GetString(Convert.FromBase64String(grant.Arguments[(grant.Arguments.LastIndexOf(' ') + 1)..]));
            Require(grant is { Verb: "runas", UseShellExecute: true } && grant.FileName == Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe"), grant.FileName);
            Require(script.Contains("& '" + Path.Combine(Environment.SystemDirectory, "icacls.exe") + "' 'D:\\Games\\DCS World''s\\bin' /grant '*S-1-5-21-1-2-3-1001:(OI)(CI)M'", StringComparison.Ordinal), script);
        });
        Test("Eye-tracked Sboys profile without a gaze bridge is flagged, not blocked", () =>
        {
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
            var issues = ProfileValidation.Validate(p, new InventorySnapshot { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z" });
            Require(issues.Single(i => i.Code == "gaze-bridge-missing").Severity == IssueSeverity.Warning);
            Require(!ProfileValidation.Validate(p with { Gaze = GazeMode.Fixed }, new InventorySnapshot { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z" }).Any(i => i.Code == "gaze-bridge-missing"));
        });
        Test("Sboys 1.3 provides eye gaze through SteamVR without a bridge", () =>
        {
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
            InventorySnapshot With(string version) => new() { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z", Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
            Require(GazeBridge.RuntimeProvidesGaze(With("1.3.0")) && GazeBridge.RuntimeProvidesGaze(With("1.4.1")));
            Require(!GazeBridge.RuntimeProvidesGaze(With("1.3.0-beta.2")) && !GazeBridge.RuntimeProvidesGaze(With("1.2.9")));
            Require(!ProfileValidation.Validate(p, With("1.3.0")).Any(i => i.Code == "gaze-bridge-missing"));
            Require(ProfileValidation.Validate(p, With("1.2.9")).Any(i => i.Code == "gaze-bridge-missing"));
            var report = Readiness.Check(p, With("1.3.0"), new ControlService(root, Path.Combine(root, "sboys-gaze/state")));
            Require(report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Manual);
        });
        Test("Setup detection reads the Sboys route, tracking, gaze, refresh and Pimax Quad View values", () =>
        {
            var log = Make("detect/vrserver.txt", "Sat 19:47 [Info] - Active HMD set to null.Null Serial Number\nSat 19:48 [Info] - Active HMD set to CustomHeadsetOpenVR.PimaxSlamCustomHMD\n");
            var vr = Make("detect/steamvr.vrsettings", "{\"steamvr\":{\"preferredRefreshRate\":72}}");
            var pimax = Make("detect/global.json", PimaxJson(1, .66, .20, .66, .66));
            var sources = new DetectionSources { SteamVrServerLog = log, SteamVrSettings = vr, PimaxPlaySettings = pimax, NeuralRuntimeFolders = [], ProcessRunning = name => name is "vrserver" or "pi_server" };
            var inventory = new InventorySnapshot { Drivers = [new("CustomHeadsetOpenVR", root, true, false, "1.3.0")] };
            var result = SetupDetection.Detect(ProfilePresets.All.Single(x => x.Id == "pimax-combined"), inventory, sources);
            var p = result.Profile;
            Require(result.Active.Route == RuntimeKind.SboysSteamVr && p.Runtime == RuntimeKind.SboysSteamVr && result.Detected.Any(d => d.Field == "tracking" && d.Value.StartsWith("SLAM", StringComparison.Ordinal)) && p.Gaze == GazeMode.EyeTracked);
            // Fine mode 33/10 → Center left and right, 33/33 top and bottom: the focus is what the sliders leave, 0.57 × 0.34 at 1.125.
            Require(p.HeadsetRefreshHz == 72 && Math.Abs(p.QuadFocusScale - 1.125) < 1e-9 && Math.Abs(p.PeripheralScale - .198062) < 1e-9 && Math.Abs(p.FoveaWidth - .57) < 1e-9 && Math.Abs(p.FoveaHeight - .34) < 1e-9 && p.QuadEdgeBlend == .2);
            Require(p.FoveaSource == FoveaSource.PimaxPlay && p.Id == "pimax-combined" && result.Detected.Count >= 8); // identity is left to the interface's naming
            Require(result.Notes.Any(n => n.StartsWith("Pimax Play · Fine: Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%")) && result.Notes.Any(n => n.StartsWith("The focus sits where Pimax Play puts it: 8.6% toward the nose from the point you look at", StringComparison.Ordinal)));
            // Detection shows Pimax Play's own labels and values, not converted fractions.
            Require(result.Detected.Single(d => d.Label == "L-Eye Right → Center").Value == "10%" && result.Detected.Single(d => d.Label == "Center Resolution").Value == "113%" && result.Detected.All(d => d.Label != "Focus width"));
            Require(!ProfileValidation.Validate(p).Any(i => i.Code == "peripheral-scale"));
            // Sboys runs headsets without eye tracking too: Fixed on this route is the pilot's choice and stays.
            var kept = SetupDetection.Detect(p with { Gaze = GazeMode.Fixed }, inventory, sources);
            Require(kept.Profile.Gaze == GazeMode.Fixed && kept.Detected.All(d => d.Field != "gaze") && kept.Notes.Any(n => n.StartsWith("Focus movement stays Fixed.", StringComparison.Ordinal)), "Fixed stays: " + kept.Profile.Gaze);
            Require(SetupDetection.Detect(p, inventory, sources).Profile.Gaze == GazeMode.EyeTracked, "Eye tracked stays too");
        });
        Test("The DLSS 5 file is looked for in the Downloads folder Windows names, also when it was moved", () =>
        {
            // The registry's own entry, as Explorer's Location page writes it (%USERPROFILE%\Downloads unless moved).
            using var folders = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders");
            var named = folders?.GetValue("{374DE290-123F-4565-9164-39C4925E467B}") as string ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads");
            Require(new DetectionSources().NeuralRuntimeFolders[0].Equals(named, StringComparison.OrdinalIgnoreCase), "Downloads");
            Require(SystemPaths.SavedGames().Length > 3 && Path.IsPathRooted(SystemPaths.SavedGames()), "Saved Games is still found");
        });
        Test("Setup detection never infers the Pimax route from Pimax Play alone", () =>
        {
            // Pimax Play also runs underneath Sboys, so it is not evidence of the route.
            var none = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [], ProcessRunning = name => name == "pi_server" };
            Require(SetupDetection.DetectActiveRoute(none).Route is null);
            var steamVrWithoutLine = none with { ProcessRunning = name => name is "vrserver" or "pi_server" };
            Require(SetupDetection.DetectActiveRoute(steamVrWithoutLine).Route is null);
            // Another headset on SteamVR (Index) has the SteamVR headset route; one whose own runtime is active with nothing of the
            // routes running (Varjo) is told to pick Optimizations only. VDXR active without its Streamer is not "another".
            var index = none with { SteamVrServerLog = Make("route-other/vrserver.txt", "Wed Nov 19 2026 20:00:00.000 [Info] - Active HMD set to lighthouse.LHR-12345678\n"), ProcessRunning = name => name == "vrserver" };
            Require(SetupDetection.DetectActiveRoute(index) is { Route: RuntimeKind.SboysSteamVr, SteamVrHeadset: true, Id: "SteamVr" } i1 && i1.Summary.Contains("lighthouse") && !i1.Summary.Contains("Optimizations only"), "SteamVR with an Index");
            Require(SetupDetection.DetectActiveRoute(index with { SteamVrServerLog = Make("route-null/vrserver.txt", "[Info] - Active HMD set to null.Null Serial Number\n") }).Route is null, "SteamVR without a headset");
            var varjo = none with { ProcessRunning = _ => false, ActiveOpenXrRuntime = () => @"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json" };
            Require(SetupDetection.DetectActiveRoute(varjo) is { Route: null } v1 && v1.Summary.StartsWith("No running headset software was detected.", StringComparison.Ordinal) && v1.Summary.Contains("Your OpenXR runtime is Varjo.") && v1.Summary.Contains("Optimizations only"), "Varjo active");
            Require(!SetupDetection.DetectActiveRoute(varjo with { ActiveOpenXrRuntime = () => @"C:\VD\virtualdesktop-openxr.json" }).Summary.Contains("Optimizations only"), "VDXR without its Streamer");
            Require(!SetupDetection.DetectActiveRoute(varjo with { ActiveOpenXrRuntime = () => @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json" }).Summary.Contains("Optimizations only"), "Pimax's runtime is not another");
            var idle = none with { ProcessRunning = _ => false, ActiveOpenXrRuntime = () => null };
            var result = SetupDetection.Detect(new VrProfile(), new(), idle);
            Require(result.Active.Route is null && result.Detected.Count == 0 && result.Notes.Count > 0 && result.Profile == new VrProfile());
        });
        Test("Readiness blocks a profile whose route does not match the running headset", () =>
        {
            var previous = Readiness.ActiveRouteProvider;
            try
            {
                Readiness.ActiveRouteProvider = () => new(RuntimeKind.SboysSteamVr, "SteamVR is running the headset through Sboys.", TrackingKind.Slam);
                var pimax = Readiness.Check(new VrProfile(), new(), new ControlService(root, Path.Combine(root, "route-mismatch/state")));
                Require(pimax.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Error);
                var sboys = Readiness.Check(new VrProfile { Runtime = RuntimeKind.SboysSteamVr }, new(), new ControlService(root, Path.Combine(root, "route-mismatch/state2")));
                Require(sboys.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Pass);
            }
            finally { Readiness.ActiveRouteProvider = previous; }
        });
        Test("Virtual Desktop route: found only while the Streamer runs with VDXR as the active OpenXR runtime", () =>
        {
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [],
                ProcessRunning = name => name == "VirtualDesktop.Streamer", ActiveOpenXrRuntime = () => Vdxr };
            var active = SetupDetection.DetectActiveRoute(sources);
            Require(active.Route == RuntimeKind.VirtualDesktop && SetupDetection.RouteName(RuntimeKind.VirtualDesktop) == "Meta Quest 3", "Streamer + VDXR");
            Require(SetupDetection.DetectActiveRoute(sources with { ActiveOpenXrRuntime = () => @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json" }).Route is null, "Streamer with another runtime active");
            Require(SetupDetection.DetectActiveRoute(sources with { ActiveOpenXrRuntime = () => null }).Route is null, "no active runtime");
            Require(SetupDetection.DetectActiveRoute(sources with { ProcessRunning = _ => false }).Route is null, "VDXR active but the Streamer not running");
            Require(WindowsInventory.IsVirtualDesktopRuntime(Vdxr) && WindowsInventory.IsVirtualDesktopRuntime(Vdxr.ToUpperInvariant()) && !WindowsInventory.IsVirtualDesktopRuntime(null)
                && !WindowsInventory.IsVirtualDesktopRuntime(@"C:\Program Files (x86)\Steam\steamapps\common\SteamVR\steamxr_win64.json"), "VDXR is known by its manifest's file name");
            var inventory = new InventorySnapshot { VirtualDesktopRuntime = Vdxr, PimaxRuntime = @"C:\pimax.json", SteamVrRuntime = @"C:\steam.json" };
            Require(HeadsetRoute.Manifest(new VrProfile { Runtime = RuntimeKind.VirtualDesktop }, inventory) == Vdxr && HeadsetRoute.Manifest(new VrProfile(), inventory) == @"C:\pimax.json", "DCS is pointed at VDXR");
        });
        Test("Virtual Desktop route: fixed focus, own focus values, no Pimax-only parts", () =>
        {
            var vd = new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, FoveaSource = FoveaSource.PimaxPlay, PauseTobiiDesktop = true };
            Require(ProfileValidation.Validate(vd).Any(i => i.Code == "vd-gaze" && i.Severity == IssueSeverity.Error) && ProfileValidation.Validate(vd).Any(i => i.Code == "quad-runtime"), "raw profile errors");
            var resolved = ProfileValidation.ResolveFeatures(vd);
            Require(resolved is { QuadViews: QuadProvider.QuadViewsFoveated, Gaze: GazeMode.Fixed, FoveaSource: FoveaSource.Profile }, "ResolveFeatures settles it");
            Require(!ProfileValidation.Validate(resolved).Any(i => i.Code is "vd-gaze" or "quad-runtime"), "the settled profile has no route errors");
            Require(!PimaxFovea.UsesPimaxPlay(vd with { QuadViews = QuadProvider.QuadViewsFoveated }) && !PimaxFovea.Resolve(vd with { QuadViews = QuadProvider.QuadViewsFoveated }).Applies, "Pimax Play is never read");
            Require(!vd.UsesTobiiPause && (vd with { Runtime = RuntimeKind.Pimax }).UsesTobiiPause, "the desktop Tobii pause is Pimax-only");
            Require(HeadsetRefresh.Detect(RuntimeKind.VirtualDesktop) is null, "the refresh rate is the profile's");
            var quest = HeadsetRoute.WithQuest3Focus(new VrProfile());
            Require(quest is { Gaze: GazeMode.Fixed, FoveaSource: FoveaSource.Profile, FoveaWidth: .55, FoveaHeight: .75, PeripheralScale: .40, QuadFocusScale: 1.0, QuadEdgeBlend: .2 }, "Quest 3 starting values");
            var preset = ProfilePresets.All.Single(p => p.Id == "vd-quadviews");
            Require(preset.Runtime == RuntimeKind.VirtualDesktop && preset == HeadsetRoute.WithQuest3Focus(preset) && ProfileValidation.ResolveFeatures(preset) == preset, "the preset uses them and is already settled");
            Require(!ProfileValidation.Validate(preset).Any(i => i.Severity == IssueSeverity.Error), "the preset validates");
            // The runtime must be on this PC (or the profile names its own file).
            Require(ProfileValidation.Validate(preset, new InventorySnapshot()).Any(i => i.Code == "vd-not-found" && i.Severity == IssueSeverity.Error), "VDXR missing");
            Require(!ProfileValidation.Validate(preset, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }).Any(i => i.Code == "vd-not-found"), "VDXR found");
            Require(!ProfileValidation.Validate(preset with { Desktop = true }, new InventorySnapshot()).Any(i => i.Code == "vd-not-found"), "Optimizations only needs no headset");
            // DLSS 5 is the same OpenXR path as on the other routes: available on VD too, with the focus adapter under Quad Views.
            Require(ProfileValidation.ResolveFeatures(preset with { NeuralRendering = true }) is { NeuralRendering: true, QuadFocusAdapter: true }, "VD keeps DLSS 5");
            Require(!ProfileValidation.Validate(ProfileValidation.ResolveFeatures(preset with { NeuralRendering = true })).Any(i => i.Code.StartsWith("vd-", StringComparison.Ordinal)), "no VD error for DLSS 5");
            // Pupil shift needs eye tracking, which VD never has (fixed focus).
            Require(!ProfileValidation.ResolveFeatures(preset with { PupilShift = true }).UsesPupilShift, "no pupil shift on VD");
            // Quest 3 refresh: 72-120 Hz on VD (144 from another headset is refused); other routes and Optimizations only keep 50-240.
            Require(ProfileValidation.Validate(preset with { HeadsetRefreshHz = 144 }).Any(i => i.Code == "vd-refresh" && i.Severity == IssueSeverity.Error), "144 Hz refused on VD");
            Require(new[] { 72.0, 80, 90, 120 }.All(hz => !ProfileValidation.Validate(preset with { HeadsetRefreshHz = hz }).Any(i => i.Code == "vd-refresh")), "Quest 3 rates accepted");
            Require(new[] { 100.0, 85, 72.5 }.All(hz => ProfileValidation.Validate(preset with { HeadsetRefreshHz = hz }).Any(i => i.Code == "vd-refresh")), "rates between them refused");
            Require(!ProfileValidation.Validate(preset with { HeadsetRefreshHz = 144, Desktop = true }).Any(i => i.Code == "vd-refresh"), "Optimizations only ignores the refresh rate");
            Require(!ProfileValidation.Validate(new VrProfile { HeadsetRefreshHz = 144 }).Any(i => i.Code == "vd-refresh"), "Pimax keeps 144 Hz");
            // Frame generation checks name the VD app and its own reprojection (SSW), not Pimax Play / SteamVR.
            var vdFg = FramePacing.Checks(preset with { FrameGen = FrameGeneration.Nvidia }, new InventorySnapshot());
            Require(vdFg.Single(c => c.Id == "refresh-rate").Detail.Contains("in the Virtual Desktop app") && !vdFg.Single(c => c.Id == "refresh-rate").Detail.Contains("Pimax"), "VD refresh check names the VD app");
            Require(vdFg.Single(c => c.Id == "runtime-reprojection").Detail.Contains("Synchronous Spacewarp (SSW)") && !vdFg.Single(c => c.Id == "runtime-reprojection").Detail.Contains("Pimax"), "VD reprojection check names SSW");
            Require(FramePacing.Checks(new VrProfile { FrameGen = FrameGeneration.Nvidia }, new InventorySnapshot()).Single(c => c.Id == "runtime-reprojection").Detail.Contains("Smart Smoothing"), "Pimax wording unchanged");
        });
        Test("Virtual Desktop route: readiness checks and Detect my setup", () =>
        {
            var previous = Readiness.ActiveRouteProvider;
            try
            {
                var preset = ProfilePresets.All.Single(p => p.Id == "vd-quadviews");
                Readiness.ActiveRouteProvider = () => new(null, "No headset route is running.", TrackingKind.Unknown);
                var idle = Readiness.Check(preset, new() { VirtualDesktopRuntime = Vdxr }, new ControlService(root, Path.Combine(root, "vd-route/state")));
                Require(idle.Checks.Single(c => c.Id == "virtual-desktop") is { State: CheckState.Warning, Guide: "virtualdesktop" }, "not streaming yet: a warning with VD's guide");
                Readiness.ActiveRouteProvider = () => new(RuntimeKind.VirtualDesktop, "Virtual Desktop is running and VDXR is the active OpenXR runtime.", TrackingKind.Unknown);
                var streaming = Readiness.Check(preset, new() { VirtualDesktopRuntime = Vdxr }, new ControlService(root, Path.Combine(root, "vd-route/state2")));
                Require(streaming.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Pass && streaming.Checks.All(c => c.Id != "virtual-desktop"), "streaming: the route matches");
                var pimax = Readiness.Check(new VrProfile(), new(), new ControlService(root, Path.Combine(root, "vd-route/state3")));
                Require(pimax.Checks.Single(c => c.Id == "route-mismatch") is { State: CheckState.Error } m && m.Detail.Contains("the Pimax runtime"), "a Pimax profile while VD streams is blocked");
            }
            finally { Readiness.ActiveRouteProvider = previous; }
            // Detect my setup with VD streaming: the route is VD and Pimax Play's values (present on this fixture) are not used.
            var pimaxPlay = Make("vd-detect/global.json", PimaxJson(1, .66, .20, .66, .66));
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = pimaxPlay, NeuralRuntimeFolders = [],
                ProcessRunning = name => name is "VirtualDesktop.Streamer", ActiveOpenXrRuntime = () => Vdxr };
            var detected = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources).Profile;
            Require(detected.Runtime == RuntimeKind.VirtualDesktop && detected == HeadsetRoute.WithQuest3Focus(detected), "Quest 3 values, not Pimax Play's: " + detected.FoveaWidth + " x " + detected.FoveaHeight);
            // Pimax Play running beside VD: either headset may be in use, nothing is picked (the profile keeps its route).
            var both = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr },
                sources with { ProcessRunning = name => name is "VirtualDesktop.Streamer" or "pi_server" });
            Require(both.Active.Route is null && both.Profile.Runtime == RuntimeKind.Pimax && both.Notes.Any(n => n.Contains("both running")), "VD and Pimax Play both running: ambiguous");
            try
            {
                Readiness.ActiveRouteProvider = () => both.Active;
                var beside = Readiness.Check(detected, new() { VirtualDesktopRuntime = Vdxr }, new ControlService(root, Path.Combine(root, "vd-route/state4"))).Checks.Single(c => c.Id == "virtual-desktop");
                Require(beside.State == CheckState.Warning && beside.Detail.Contains("both running") && !beside.Detail.Contains("not streaming"), "Checks names Pimax Play, not VDXR: " + beside.Detail);
            }
            finally { Readiness.ActiveRouteProvider = previous; }
            // The refresh rate of another headset (144 Hz) moves to the nearest Quest 3 rate, so the detected profile validates.
            var fromPimax = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 144 }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources);
            Require(fromPimax.Profile.HeadsetRefreshHz == 120 && fromPimax.Detected.Any(d => d.Field == "headsetRefreshHz") && !ProfileValidation.Validate(fromPimax.Profile).Any(i => i.Code == "vd-refresh"), "144 Hz snapped to 120 Hz");
            Require(HeadsetRoute.NearestQuest3RefreshHz(85) == 80 && HeadsetRoute.NearestQuest3RefreshHz(60) == 72 && HeadsetRoute.NearestQuest3RefreshHz(100) == 90 && HeadsetRoute.NearestQuest3RefreshHz(90) == 90, "nearest Quest 3 rate (lower on a tie)");
            // Another streaming program's runtime file, set by hand, stays and is named.
            string[] Notes(string? file) => [.. SetupDetection.Detect(detected with { RuntimeManifestPath = file }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources).Notes.Where(n => n.Contains("OpenXR runtime file"))];
            Require(Notes(@"C:\Program Files\PICO Connect\pico_openxr.json") is [var pico] && pico.Contains("(PICO)") && Notes(null).Length == 0 && Notes(Vdxr).Length == 0, "PICO's runtime file is named");
            // Detecting again on a VD profile keeps the focus tuned in the headset; only the route change sets the starting values.
            var tuned = detected with { FoveaWidth = .62, FoveaHeight = .8, PeripheralScale = .35, HeadsetRefreshHz = 90 };
            var again = SetupDetection.Detect(tuned, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources).Profile;
            Require(again is { FoveaWidth: .62, FoveaHeight: .8, PeripheralScale: .35, HeadsetRefreshHz: 90, Gaze: GazeMode.Fixed }, "a tuned VD focus survives Detect: " + again.FoveaWidth + " x " + again.FoveaHeight);
        });
        Test("SteamVR headset and Meta Link: a fixed focus to start with, nothing of Pimax, and marks that stay on their route", () =>
        {
            var steam = HeadsetRoute.WithSteamVrHeadsetFocus(new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated });
            var link = HeadsetRoute.WithMetaLinkFocus(new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 90 });
            foreach (var (route, name) in new[] { (steam, "SteamVR headset"), (link, "Meta Link") })
            {
                Require(route is { Gaze: GazeMode.Fixed, FoveaSource: FoveaSource.Profile, FoveaWidth: .55, FoveaHeight: .75, PeripheralScale: .40 }, name + ": starting focus");
                Require(ProfileValidation.ResolveFeatures(route) == route && !ProfileValidation.Validate(route).Any(i => i.Severity == IssueSeverity.Error), name + ": settled and valid");
                Require(ProfileValidation.ResolveFeatures(route with { FoveaSource = FoveaSource.PimaxPlay }).FoveaSource == FoveaSource.Profile && !PimaxFovea.UsesPimaxPlay(route with { FoveaSource = FoveaSource.PimaxPlay }), name + ": Pimax Play is not read");
                Require(!(route with { PauseTobiiDesktop = true }).UsesTobiiPause, name + ": the desktop Tobii pause is Pimax's");
                Require(ProfileValidation.ResolveFeatures(route with { Gaze = GazeMode.EyeTracked }).Gaze == GazeMode.EyeTracked, name + ": Eye tracked can be chosen");
                Require((route with { QuadHeadFocus = true }).UsesHeadFocus && !(route with { QuadHeadFocus = true, Gaze = GazeMode.EyeTracked }).UsesHeadFocus, name + ": the fixed focus can follow the head");
                Require(!route.UsesPupilShift && !(route with { PupilShift = true }).UsesPupilShift && (route with { PupilShift = true, Gaze = GazeMode.EyeTracked }).UsesPupilShift, name + ": pupil shift with eye tracking only");
                Require(ProfileValidation.ResolveFeatures(route with { QuadViews = QuadProvider.PimaxNative }).QuadViews == QuadProvider.QuadViewsFoveated, name + ": no Pimax native Quad Views");
                Require(ProfileValidation.ResolveFeatures(route with { NeuralRendering = true }) is { NeuralRendering: true, QuadFocusAdapter: true }, name + ": DLSS 5 stays");
                // Its own streaming or compositor processes are not to be ended by CPU Boost.
                Require(ProfileValidation.RouteProtectedProcesses(route).Count == 3 && ProfileValidation.RouteProtectedProcesses(route with { Desktop = true }).Count == 0, name + ": protected processes");
            }
            // SteamVR shows the image on both of its routes: a SteamVR headset, and Pimax through SteamVR.
            var sboys = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, CpuBoost = true, BoostMoveBackgroundApps = true, FreeVram = true };
            Require(!sboys.OnSteamVrHeadset && ProfileValidation.RouteProtectedProcesses(sboys).SequenceEqual(ProfileValidation.RouteProtectedProcesses(steam)) && ProfileValidation.RouteProtectedProcesses(sboys).Contains("vrserver")
                && !ProfileValidation.RouteProtectedProcesses(sboys with { Runtime = RuntimeKind.Pimax }).Contains("vrserver"), "Pimax through SteamVR: SteamVR's processes are protected too");
            foreach (var listed in new[] { sboys with { BoostBackgroundApps = ["vrcompositor.exe"] }, sboys with { FreeVramApps = ["vrserver"] } })
                Require(ProfileValidation.Validate(listed).Single(i => i.Code == "boost-vd-stream") is { Severity: IssueSeverity.Error } refused && refused.Message.Contains("shows the image in the headset"), "listed by hand: refused with the reason");
            Require(!ProfileValidation.Validate(sboys).Any(i => i.Code == "boost-vd-stream"), "the default lists name none of them");
            // The marks go with their route.
            Require(ProfileValidation.ResolveFeatures(steam with { Runtime = RuntimeKind.Pimax }) is { SteamVrHeadset: false } && ProfileValidation.ResolveFeatures(link with { Runtime = RuntimeKind.Pimax }) is { MetaLink: false }
                && ProfileValidation.ResolveFeatures(link with { QuestPro = true }) is { QuestPro: false, MetaLink: true }, "a mark off its route is cleared");
            // Saved only when on: the file of every other route is the one it was, which 0.8.1 reads.
            foreach (var other in new[] { new VrProfile(), new VrProfile { Runtime = RuntimeKind.SboysSteamVr }, HeadsetRoute.WithQuest3Focus(new VrProfile { Runtime = RuntimeKind.VirtualDesktop }), HeadsetRoute.WithQuestProFocus(new VrProfile { Runtime = RuntimeKind.VirtualDesktop }) })
                Require(!JsonData.Serialize(other).Contains("steamVrHeadset", StringComparison.OrdinalIgnoreCase) && !JsonData.Serialize(other).Contains("metaLink", StringComparison.OrdinalIgnoreCase), "no mark in another route's file");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(steam)) == steam && JsonData.Deserialize<VrProfile>(JsonData.Serialize(link)) == link, "both routes are read back");
            // Each has its own runtime, and says which one is missing.
            var all = new InventorySnapshot { PimaxRuntime = @"C:\pimax.json", SteamVrRuntime = SteamVrRuntime, VirtualDesktopRuntime = Vdxr, MetaRuntime = MetaRuntime };
            Require(HeadsetRoute.Manifest(steam, all) == SteamVrRuntime && HeadsetRoute.Manifest(link, all) == MetaRuntime && HeadsetRoute.Manifest(link with { MetaLink = false }, all) == Vdxr, "DCS is pointed at the route's runtime");
            Require(ProfileValidation.Validate(link, all with { MetaRuntime = null }).Any(i => i.Code == "meta-link-not-found" && i.Severity == IssueSeverity.Error) && !ProfileValidation.Validate(link, all with { VirtualDesktopRuntime = null }).Any(i => i.Code is "meta-link-not-found" or "vd-not-found"), "Meta's runtime missing");
            Require(ProfileValidation.Validate(steam, all with { SteamVrRuntime = null }).Single(i => i.Code == "steamvr-not-found") is { Severity: IssueSeverity.Error } missing && !missing.Message.Contains("Pimax"), "SteamVR missing");
            Require(WindowsInventory.IsMetaRuntime(MetaRuntime) && !WindowsInventory.IsMetaRuntime(@"C:\x\oculus_openxr_32.json") && !WindowsInventory.IsMetaRuntime(null) && !WindowsInventory.IsMetaRuntime(Vdxr), "Meta's runtime by its file name");
            // Link offers the Quest rates; a SteamVR headset any.
            Require(ProfileValidation.Validate(link with { HeadsetRefreshHz = 144 }).Single(i => i.Code == "vd-refresh").Message.Contains("Meta Horizon Link") && !ProfileValidation.Validate(steam with { HeadsetRefreshHz = 75 }).Any(i => i.Code == "vd-refresh"), "refresh rates");
            // Frame generation: each names its own software and reprojection.
            ReadinessCheck Smoothing(VrProfile p) => FramePacing.Checks(p with { FrameGen = FrameGeneration.Nvidia }, new InventorySnapshot()).Single(c => c.Id == "runtime-reprojection");
            Require(Smoothing(steam).Detail.Contains("Motion Smoothing") && !Smoothing(steam).Detail.Contains("Pimax") && Smoothing(link).Detail.Contains("Asynchronous Spacewarp") && !Smoothing(link).Detail.Contains("Virtual Desktop"), "reprojection by name");
            // The hand-over that follows the compositor is asked of OFXR on a SteamVR headset with frame generation only.
            bool Follows(VrProfile p) => ConfigurationWriters.Ofxr(p with { FrameGen = FrameGeneration.Nvidia }).Contains("\ncompositor_pacing=1");
            Require(Follows(steam) && !ConfigurationWriters.Ofxr(steam).Contains("compositor_pacing") && !Follows(link) && !Follows(steam with { SteamVrHeadset = false }) && !Follows(new VrProfile()), "compositor pacing");
            Require(Notices.RouteKey(steam) == "steamvr" && Notices.RouteKey(link) == "metalink", "notices");
        });
        Test("PICO Connect: PICO's own runtime, and nothing asked of SteamVR (GitHub #80)", () =>
        {
            const string manifest = @"C:\Program Files\PICO Connect\openvr_driver\resources\ps_xrt\picostreaming-openxr.json";
            var pico = HeadsetRoute.WithPicoConnectFocus(new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated });
            Require(pico.OnPicoConnect && pico.OnSteamVrHeadset && !pico.OnPimaxHeadset && ProfileValidation.ResolveFeatures(pico) == pico, "settled");
            Require(!ProfileValidation.ResolveFeatures(pico with { Runtime = RuntimeKind.VirtualDesktop }).PicoConnect && !ProfileValidation.ResolveFeatures(pico with { SteamVrHeadset = false }).PicoConnect, "the mark goes with its route");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(pico)) == pico && !JsonData.Serialize(pico with { PicoConnect = false }).Contains("picoConnect", StringComparison.OrdinalIgnoreCase), "saved only when on");
            Require(WindowsInventory.IsPicoRuntime(manifest) && !WindowsInventory.IsPicoRuntime(Vdxr) && !WindowsInventory.IsPicoRuntime(null), "PICO's runtime by its file name");
            var pc = new InventorySnapshot { PicoRuntime = manifest };
            Require(HeadsetRoute.Manifest(pico, pc) == manifest && HeadsetRoute.Manifest(pico with { PicoConnect = false }, pc) is null, "DCS is pointed at PICO's runtime");
            Require(!ProfileValidation.Validate(pico, pc).Any(i => i.Code is "steamvr-not-found" or "pico-not-found"), "SteamVR is not needed");
            Require(ProfileValidation.Validate(pico, new InventorySnapshot { SteamVrRuntime = SteamVrRuntime }).Single(i => i.Code is "steamvr-not-found" or "pico-not-found") is { Code: "pico-not-found", Severity: IssueSeverity.Error }, "PICO Connect missing");
            Require(!ConfigurationWriters.Ofxr(pico with { FrameGen = FrameGeneration.Nvidia }).Contains("compositor_pacing"), "SteamVR's pacing is not asked for");
            // PICO Connect has a SteamVR driver: SteamVR beside it is no other headset, and no sign of this route either.
            var steamVr = new ActiveRouteState(RuntimeKind.SboysSteamVr, "SteamVR runs.", TrackingKind.Unknown, SteamVrHeadset: true);
            Require(!steamVr.Contradicts(pico) && !steamVr.Runs(pico) && steamVr.Runs(pico with { PicoConnect = false }), "SteamVR beside it");
            Require(new ActiveRouteState(RuntimeKind.Pimax, "Pimax Play runs.", TrackingKind.Unknown).Contradicts(pico), "a Pimax is another headset");
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [], ProcessRunning = _ => false, ActiveOpenXrRuntime = () => manifest };
            Require(SetupDetection.DetectActiveRoute(sources) is { Route: null } found && found.Summary.Contains("choose PICO Connect under Headset"), "Read settings names it");
            // PICO Connect running: found by its program, whatever the active runtime is.
            var running = sources with { ProcessRunning = name => name == "PICO Connect", ActiveOpenXrRuntime = () => null };
            var state = SetupDetection.DetectActiveRoute(running);
            Require(state is { Id: "Pico", Route: RuntimeKind.SboysSteamVr } && state.Runs(pico) && !state.Runs(pico with { PicoConnect = false }) && !state.Contradicts(pico with { PicoConnect = false }) && state.Contradicts(new VrProfile()), "PICO Connect runs");
            Require(SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, pc, running).Profile is { OnPicoConnect: true, Gaze: GazeMode.Fixed, FoveaWidth: .55 }, "Read settings chooses it");
            Require(SetupDetection.Detect(pico with { FoveaWidth = .6 }, pc, running).Profile is { OnPicoConnect: true, FoveaWidth: .6 }, "a tuned focus survives");
            Require(SetupDetection.Detect(new VrProfile { Desktop = true }, pc, running) is { Profile.Desktop: true } kept && kept.Notes.Any(n => n.Contains("choose PICO Connect")), "Optimizations only stays");
            Require(SetupDetection.DetectActiveRoute(running with { ProcessRunning = name => name is "PICO Connect" or "VirtualDesktop.Streamer" }) is { Route: null } both && both.Summary.Contains("both running"), "with Virtual Desktop the pilot chooses");
            var steamLog = Make("pico-steamvr/vrserver.txt", "[Info] - Active HMD set to pico.123\n");
            Require(SetupDetection.DetectActiveRoute(running with { SteamVrServerLog = steamLog, ProcessRunning = name => name is "PICO Connect" or "vrserver" }).Id == "SteamVr", "a Pico through SteamVR");
            var ownFile = pico with { RuntimeManifestPath = manifest };
            Require(SetupDetection.Detect(ownFile, pc, running with { SteamVrServerLog = steamLog, ProcessRunning = name => name == "vrserver" }).Profile is { OnPicoConnect: true } beside && beside.RuntimeManifestPath == manifest, "SteamVR beside it leaves the profile's runtime file");
            Require(SetupDetection.Detect(ownFile with { PicoConnect = false }, pc, running).Profile is { OnPicoConnect: true, RuntimeManifestPath: null }, "SteamVR's file does not come along to PICO Connect");
        });
        Test("SteamVR headset and Meta Link: Checks and Read settings from this PC", () =>
        {
            var previous = Readiness.ActiveRouteProvider;
            var steam = HeadsetRoute.WithSteamVrHeadsetFocus(new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated });
            var link = HeadsetRoute.WithMetaLinkFocus(new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 90 });
            var quest = HeadsetRoute.WithQuest3Focus(new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 90 });
            var pc = new InventorySnapshot { SteamVrRuntime = SteamVrRuntime, VirtualDesktopRuntime = Vdxr, MetaRuntime = MetaRuntime };
            var none = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [], ProcessRunning = _ => false, ActiveOpenXrRuntime = () => null };
            var index = none with { SteamVrServerLog = Make("route-index/vrserver.txt", "[Info] - Active HMD set to lighthouse.LHR-12345678\n"), ProcessRunning = name => name == "vrserver", ActiveOpenXrRuntime = () => SteamVrRuntime };
            var meta = none with { ProcessRunning = name => name == "OVRServer_x64", ActiveOpenXrRuntime = () => MetaRuntime };
            var step = 0;
            IReadOnlyList<ReadinessCheck> Checks(VrProfile profile, ActiveRouteState running)
            {
                Readiness.ActiveRouteProvider = () => running;
                return Readiness.Check(profile, pc, new ControlService(root, Path.Combine(root, "new-routes/state" + step++))).Checks;
            }
            try
            {
                var onSteam = SetupDetection.DetectActiveRoute(index); var onLink = SetupDetection.DetectActiveRoute(meta);
                Require(onLink is { Route: RuntimeKind.VirtualDesktop, MetaLink: true, Id: "MetaLink" }, "Link: Meta's runtime active and its service running");
                Require(SetupDetection.DetectActiveRoute(meta with { ActiveOpenXrRuntime = () => Vdxr }).Route is null && SetupDetection.DetectActiveRoute(meta with { ProcessRunning = _ => false }) is { Route: null } idle && idle.Summary.Contains("Meta Quest (Link)"), "Link needs both");
                Require(SetupDetection.DetectActiveRoute(meta with { ProcessRunning = name => name is "OVRServer_x64" or "VirtualDesktop.Streamer" }) is { Route: null } both && both.Summary.Contains("both running"), "Virtual Desktop and Link running: the pilot chooses");
                // A SteamVR headset: no Sboys driver, no Pimax advice.
                var own = Checks(steam, onSteam);
                Require(own.Single(c => c.Id == "route-mismatch").State == CheckState.Pass && own.All(c => !c.Id.StartsWith("sboys", StringComparison.Ordinal)), "the route matches, and nothing of Sboys is asked for");
                Require(own.Single(c => c.Id == "headset") is { Guide: "steamvr" } h && !h.Detail.Contains("Pimax"), "headset check");
                Require(Checks(steam with { Gaze = GazeMode.EyeTracked }, onSteam) is var eyes && eyes.Single(c => c.Id == "gaze-live") is { State: CheckState.Manual, Guide: "eyetracking" } && eyes.All(c => c.State != CheckState.Error || !c.Detail.Contains("bridge")), "eye tracked: no bridge is required");
                Require(Checks(steam, new(RuntimeKind.SboysSteamVr, "SteamVR is running the headset through Sboys.", TrackingKind.Slam)).Single(c => c.Id == "route-mismatch").State == CheckState.Warning, "another driver: a warning");
                Require(Checks(new VrProfile { Runtime = RuntimeKind.SboysSteamVr }, onSteam).Single(c => c.Id == "route-mismatch").State == CheckState.Warning, "and the other way round");
                // Link: Meta's service alone never contradicts another headset.
                var linked = Checks(link, onLink);
                Require(linked.Single(c => c.Id == "route-mismatch").State == CheckState.Pass && linked.All(c => c.Id != "virtual-desktop") && linked.Single(c => c.Id == "headset") is { Guide: "metalink" }, "Link's own checks");
                Require(Checks(link with { Gaze = GazeMode.EyeTracked, QuadViews = QuadProvider.None, NeuralRendering = true }, onLink).Single(c => c.Id == "gaze-live").Detail.Contains("only with Quad Views")
                    && Checks(steam with { Gaze = GazeMode.EyeTracked, QuadViews = QuadProvider.None, NeuralRendering = true }, onSteam).Single(c => c.Id == "gaze-live").Detail.Contains("stays in the center"), "DLSS 5 alone: the gaze is a check too");
                Require(Checks(link, new(null, "Nothing runs.", default)).All(c => c.Id is not ("virtual-desktop" or "route-mismatch")), "Link not started yet");
                Require(Checks(new VrProfile(), onLink).All(c => c.Id != "route-mismatch"), "a Pimax profile beside Meta's service");
                Require(Checks(quest, onLink).Single(c => c.Id == "virtual-desktop").State == CheckState.Warning, "Virtual Desktop is still asked for");
            }
            finally { Readiness.ActiveRouteProvider = previous; }
            // Read settings from this PC: the route's own starting values once, then what the pilot chose stays.
            var pimax = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 144 };
            var toSteam = SetupDetection.Detect(pimax, pc, index).Profile; var toLink = SetupDetection.Detect(pimax, pc, meta).Profile;
            Require(toSteam.OnSteamVrHeadset && toSteam == HeadsetRoute.WithSteamVrHeadsetFocus(toSteam) && toSteam.HeadsetRefreshHz == 144, "Pimax to a SteamVR headset");
            Require(toLink.OnMetaLink && toLink == HeadsetRoute.WithMetaLinkFocus(toLink) && toLink.HeadsetRefreshHz == 120, "Pimax to Link");
            var tuned = toSteam with { FoveaWidth = .6, Gaze = GazeMode.EyeTracked };
            var pico = HeadsetRoute.WithPicoConnectFocus(pimax with { Runtime = RuntimeKind.SboysSteamVr, HeadsetRefreshHz = 72 });
            Require(SetupDetection.Detect(pico, pc, index).Profile is { PicoConnect: true, HeadsetRefreshHz: 72 } && !toSteam.PicoConnect, "SteamVR beside PICO Connect changes nothing");
            Require(SetupDetection.Detect(tuned, pc, index).Profile is { FoveaWidth: .6, Gaze: GazeMode.EyeTracked, SteamVrHeadset: true }, "a tuned focus survives");
            Require(SetupDetection.Detect(toLink with { FoveaHeight = .8 }, pc, meta).Profile is { FoveaHeight: .8, MetaLink: true }, "also over Link");
            // With Quad Views off as well, as in the headset menu, and said only when something uses the focus.
            var streamed = none with { ProcessRunning = name => name == "VirtualDesktop.Streamer", ActiveOpenXrRuntime = () => Vdxr };
            foreach (var (sources, name) in new[] { (index, "SteamVR headset"), (meta, "Link"), (streamed, "Quest 3") })
            {
                var off = SetupDetection.Detect(pimax with { QuadViews = QuadProvider.None }, pc, sources);
                Require(off.Profile == HeadsetRoute.WithQuest3Focus(off.Profile) && off.Profile.Runtime != RuntimeKind.Pimax && !off.Detected.Any(d => d.Field is "foveaSource" or "gaze"), name + ", Quad Views off: " + off.Profile.FoveaWidth + " x " + off.Profile.FoveaHeight);
                Require(SetupDetection.Detect(pimax with { QuadViews = QuadProvider.None, NeuralRendering = true }, pc, sources).Detected.Any(d => d.Field == "foveaSource"), name + ", DLSS 5 without Quad Views: named");
                Require(SetupDetection.Detect(off.Profile with { FoveaWidth = .6 }, pc, sources).Profile.FoveaWidth == .6, name + ", Quad Views off: a tuned focus survives");
            }
            var pro = HeadsetRoute.WithQuestProFocus(quest);
            Require(SetupDetection.Detect(pro, pc, meta).Profile is { MetaLink: true, QuestPro: false, Gaze: GazeMode.Fixed }, "Virtual Desktop to Link");
            // Optimizations only is what these headsets were told to choose until now: it stays, and the note names the route.
            foreach (var (sources, name) in new[] { (index, HeadsetRoute.SteamVrHeadsetName), (meta, HeadsetRoute.MetaLinkName) })
            {
                var kept = SetupDetection.Detect(pimax with { Desktop = true }, pc, sources);
                Require(kept.Profile is { Desktop: true, Runtime: RuntimeKind.Pimax, SteamVrHeadset: false, MetaLink: false } && kept.Notes.Any(n => n.Contains("Optimizations only stays selected") && n.Contains(name)), "Optimizations only stays: " + name);
            }
        });
        Test("SteamVR installed while the app is open: its refresh rate is read without a restart", () =>
        {
            var settings = HeadsetRefresh.SteamVrSettings; var openVr = DetectionSources.OpenVrFolder;
            try
            {
                DetectionSources.OpenVrFolder = Path.Combine(root, "openvr-later"); HeadsetRefresh.SteamVrSettings = null;
                Require(HeadsetRefresh.Detect(RuntimeKind.SboysSteamVr) is null, "no SteamVR yet");
                var file = Make("openvr-steam/config/steamvr.vrsettings", "{\"steamvr\":{\"preferredRefreshRate\":120}}");
                Make("openvr-later/openvrpaths.vrpath", JsonData.Serialize(new { config = new[] { Path.GetDirectoryName(file) } }));
                Require(HeadsetRefresh.Detect(RuntimeKind.SboysSteamVr)?.Hz == 120, "read where SteamVR now says: " + HeadsetRefresh.SteamVrSettings);
                // PICO Connect without SteamVR: its headset's rate is the profile's, not the one a SteamVR on this PC has set.
                var steam = HeadsetRoute.WithSteamVrHeadsetFocus(new VrProfile { Runtime = RuntimeKind.SboysSteamVr, RefreshFromHeadset = true, HeadsetRefreshHz = 90 });
                var pico = HeadsetRoute.WithPicoConnectFocus(steam);
                Require(HeadsetRefresh.Resolve(steam).HeadsetRefreshHz == 120 && HeadsetRefresh.Detect(pico) is null && HeadsetRefresh.Resolve(pico) is { HeadsetRefreshHz: 90, RefreshUnknown: false }, "PICO Connect keeps its own");
            }
            finally { DetectionSources.OpenVrFolder = openVr; HeadsetRefresh.SteamVrSettings = settings; }
        });
        Test("SteamVR route is found even when its HMD line is older than the log tail", () =>
        {
            var log = Path.Combine(root, "long-vrserver.txt");
            File.WriteAllText(log, "start [Info] - Active HMD set to CustomHeadsetOpenVR.PimaxSlamCustomHMD\n" + string.Concat(Enumerable.Repeat("[Info] - frame timing filler line for a long session\n", 20000)));
            var sources = new DetectionSources { SteamVrServerLog = log, ProcessRunning = name => name == "vrserver" };
            Require(SetupDetection.DetectActiveRoute(sources).Route == RuntimeKind.SboysSteamVr && new FileInfo(log).Length > 600 * 1024);
        });
        Test("An OpenXR runtime in a folder with accents is a warning in Checks, not a pass", () =>
        {
            ReadinessCheck Runtime(string folder)
            {
                var manifest = Make("runtime-path/" + folder + "/steamxr_win64.json", "{\"runtime\":{\"library_path\":\"bin/runtime.dll\"}}");
                var dll = Path.Combine(Path.GetDirectoryName(manifest)!, "bin", "runtime.dll"); Directory.CreateDirectory(Path.GetDirectoryName(dll)!);
                File.Copy(Path.Combine(Environment.SystemDirectory, "version.dll"), dll, true);
                return Readiness.Check(new VrProfile { Runtime = RuntimeKind.SboysSteamVr, SteamVrHeadset = true }, new() { SteamVrRuntime = manifest }, new ControlService(root, Path.Combine(root, "runtime-path/state"))).Checks.Single(c => c.Id == "runtime");
            }
            Require(Runtime("Steam").State == CheckState.Pass, "plain: " + Runtime("Steam").Detail);
            Require(Runtime("Jeux Vid\u00e9o") is { State: CheckState.Warning } accents && accents.Detail.Contains("Jeux Vid\u00e9o") && accents.Detail.Contains("another Steam library"), "accents: " + Runtime("Jeux Vid\u00e9o").Detail);
        });
        Test("Sboys versions newer than 1.3.0 pass, betas do not", () =>
        {
            InventorySnapshot With(string version) => new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
            var service = new ControlService(root, Path.Combine(root, "sboys-versions/state"));
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr };
            Require(Readiness.Check(p, With(PackageCatalog.Get("sboys").Version), service).Checks.Single(c => c.Id == "sboys-version").State == CheckState.Pass);
            Require(Readiness.Check(p, With("1.4.0"), service).Checks.Single(c => c.Id == "sboys-version").State == CheckState.Pass);
            Require(Readiness.Check(p, With("1.3.0-beta.2"), service).Checks.Single(c => c.Id == "sboys-version").State == CheckState.Error);
        });
        Test("Quest Pro on Virtual Desktop: eye tracking is kept and written, 90 Hz at most, and the flag leaves with the route", () =>
        {
            var pro = HeadsetRoute.WithQuestProFocus(new VrProfile { Id = "x", Name = "x", Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 90 });
            Require(ProfileValidation.ResolveFeatures(pro) is { QuestPro: true, Gaze: GazeMode.EyeTracked, FoveaSource: FoveaSource.Profile } && pro.UsesEyeTrackedVr && !pro.HeadsetWithoutGaze, "settled with eye tracking");
            Require(ProfileValidation.ResolveFeatures(pro with { Gaze = GazeMode.Fixed }).Gaze == GazeMode.Fixed, "a fixed focus can be chosen");
            Require(ProfileValidation.ResolveFeatures(pro with { QuestPro = false }).Gaze == GazeMode.Fixed && !ProfileValidation.ResolveFeatures(pro with { Runtime = RuntimeKind.Pimax }).QuestPro, "a Quest 3 stays fixed; the flag is Virtual Desktop's only");
            string[] Codes(VrProfile p) => [.. ProfileValidation.Validate(p).Select(i => i.Code)];
            Require(!Codes(pro).Contains("vd-gaze") && !Codes(pro).Contains("vd-refresh") && Codes(pro with { HeadsetRefreshHz = 120 }).Contains("vd-refresh") && Codes(pro with { QuestPro = false }).Contains("vd-gaze"), "checks");
            Require(HeadsetRoute.NearestQuestProRefreshHz(144) == 90 && HeadsetRoute.NearestQuestProRefreshHz(75) == 72, "nearest rate");
            Require(ConfigurationWriters.QuadViews(pro).Contains("force_no_eye_tracking=0") && ConfigurationWriters.QuadViews(pro with { Gaze = GazeMode.Fixed }).Contains("force_no_eye_tracking=1"), "Quad Views reads the gaze");
            // Saved only when set, so a profile without it stays readable by earlier versions.
            Require(!JsonData.Serialize(new VrProfile()).Contains("questPro") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(pro))!.QuestPro, "saved when set");
        });
        Test("Readiness text uses one number format on any Windows language", () =>
        {
            var previous = System.Globalization.CultureInfo.CurrentCulture;
            System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("it-IT");
            try
            {
                var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, NeuralRendering = true, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 47.5,
                    HeadsetRefreshHz = 90.5, QuadFocusScale = 1.25 };
                var details = string.Join("\n", FramePacing.Checks(p, new InventorySnapshot()).Select(c => c.Detail));
                Require(details.Contains("47.5 FPS") && details.Contains("90.5 Hz") && !details.Contains("47,5") && !details.Contains("90,5"), details);
            }
            finally { System.Globalization.CultureInfo.CurrentCulture = previous; }
        });
        Test("NVIDIA MFAA On is named before the flight and in the engine status; Threaded optimization Off is not blamed", () =>
        {
            var previous = NvidiaSettings.ThreadedOptimizationForDcs;
            try
            {
                var profile = new VrProfile { EngineOptimizations = true };
                // Threaded optimization Off kept the driver's command lists in a live test (RTX 5090, driver 32.0.16.2114,
                // DriverCommandLists=1): no warning, and the advice does not name it. The diagnostic package still records it.
                foreach (var any in new ThreadedOptimizationSetting?[] { new(ThreadedOptimization.Off, true), new(ThreadedOptimization.Off, false), new(ThreadedOptimization.Auto, false), null })
                {
                    NvidiaSettings.ThreadedOptimizationForDcs = () => any;
                    Require(!ProfileValidation.Validate(profile).Any(i => i.Code == "nvidia-threaded-optimization" || i.Message.Contains("Threaded optimization", StringComparison.Ordinal)), "no Threaded optimization warning for " + any);
                    Require(!EngineOptimizations.NoCommandListsAdvice().Contains("Threaded optimization", StringComparison.Ordinal), "advice does not blame Threaded optimization for " + any);
                }
                // MFAA on: named with where to turn it off (GitHub issue #1).
                NvidiaSettings.ThreadedOptimizationForDcs = () => new(ThreadedOptimization.Off, true);
                var previousMfaa = NvidiaSettings.MfaaForDcs;
                try
                {
                    NvidiaSettings.MfaaForDcs = () => new(true, true);
                    Require(ProfileValidation.Validate(profile).Single(i => i.Code == "nvidia-mfaa").Message.Contains("MFAA is On in the DCS program profile", StringComparison.Ordinal), "MFAA warning");
                    Require(EngineOptimizations.NoCommandListsAdvice().Contains("Antialiasing - MFAA is On", StringComparison.Ordinal), "MFAA advice");
                    // Multi-threading without driver support turned on (on NVIDIA the pilot's choice): the recorders still run, on emulated lists.
                    var mfaaOn = ProfileValidation.Validate(profile with { EngineRecordersEmulatedLists = true }).Single(i => i.Code == "nvidia-mfaa").Message;
                    var mfaaOff = ProfileValidation.Validate(profile with { EngineRecordersEmulatedLists = false }).Single(i => i.Code == "nvidia-mfaa").Message;
                    Require(mfaaOn.Contains("the two largest gains, run without driver support, with a smaller gain.", StringComparison.Ordinal) && !mfaaOn.Contains("are off", StringComparison.Ordinal)
                        && mfaaOff.Contains("the two largest gains, are off.", StringComparison.Ordinal), "MFAA warning: smaller gain with emulated lists on, cannot run with them off");
                    Require(EngineOptimizations.EmulatedListsAdvice("gbuffer recorder: no driver command lists; RecordersEmulatedLists on")!.Contains("Antialiasing - MFAA is On", StringComparison.Ordinal), "emulated lists on NVIDIA: MFAA named");
                    NvidiaSettings.MfaaForDcs = () => new(false, true);
                    Require(!ProfileValidation.Validate(profile).Any(i => i.Code == "nvidia-mfaa"), "MFAA off: nothing");
                }
                finally { NvidiaSettings.MfaaForDcs = previousMfaa; }
                // NVIDIA card, setting fine or unreadable: the other causes; no NVIDIA card: the driver itself.
                Require(EngineOptimizations.NoCommandListsAdvice().Contains("integrated graphics", StringComparison.Ordinal));
                var adapters = GpuInfo.Adapters;
                try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")]; Require(EngineOptimizations.NoCommandListsAdvice().Contains("This is normal on AMD cards.", StringComparison.Ordinal) && EngineOptimizations.NoCommandListsAdvice().Contains("without driver support", StringComparison.Ordinal), "AMD: names the opt-in"); }
                finally { GpuInfo.Adapters = adapters; }
                // Recorders on emulated lists: nothing to fix on AMD; on a PC with an NVIDIA card, what gives the full gain.
                const string igpu = "env: GPU Intel(R) UHD Graphics 770 (DCS's device, vendor 0x8086), driver 31.0; DriverCommandLists=0 (recorders on emulated lists); feature level b100";
                Require(EngineOptimizations.EmulatedListsAdvice(igpu) is { } onIgpu && onIgpu.StartsWith("Multi-threaded G-buffer and Multi-threaded shadows run without driver support, with a smaller gain. ", StringComparison.Ordinal) && onIgpu.Contains("DCS runs on Intel(R) UHD Graphics 770, not on the NVIDIA card", StringComparison.Ordinal), "NVIDIA PC, DCS on the iGPU: named from the GPU line");
                Require(EngineOptimizations.EmulatedListsAdvice("shadow recorder: no driver command lists; RecordersEmulatedLists on")!.Contains("ReShade, Special K or an overlay is not attached to DCS", StringComparison.Ordinal), "NVIDIA PC, recorder line only: the general NVIDIA causes");
                try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")]; Require(EngineOptimizations.EmulatedListsAdvice(igpu) is null, "AMD only: emulated lists are as good as it gets, no advice"); }
                finally { GpuInfo.Adapters = adapters; }
                // The module's own line (0.5.7) says which capability, the creation flags and DCS's adapter.
                const string line = "shadow recorder: the D3D11 device lacks what the recorder needs: DriverCommandLists=0 ConstantBufferOffsetting=1 ID3D11DeviceContext1=1 creation flags 0x0 on {0} (vendor {1}, LUID 0:1) -- hint; unavailable";
                Require(EngineOptimizations.NoCommandListsAdvice(string.Format(System.Globalization.CultureInfo.InvariantCulture, line, "AMD Radeon(TM) Graphics", "0x1002")).Contains("DCS runs on AMD Radeon(TM) Graphics, not on the NVIDIA card", StringComparison.Ordinal), "integrated graphics");
                Require(EngineOptimizations.NoCommandListsAdvice(string.Format(System.Globalization.CultureInfo.InvariantCulture, line, "NVIDIA GeForce RTX 4090", "0x10de").Replace("flags 0x0", "flags 0x8 (PREVENT_INTERNAL_THREADING_OPTIMIZATIONS)", StringComparison.Ordinal)).Contains("A program attached to DCS turned driver support off", StringComparison.Ordinal), "injector flag");
                Require(EngineOptimizations.NoCommandListsAdvice("x: DriverCommandLists=1 ConstantBufferOffsetting=0 ID3D11DeviceContext1=1 on Y (vendor 0x10de)").Contains("ConstantBufferOffsetting missing", StringComparison.Ordinal), "another capability");
            }
            finally { NvidiaSettings.ThreadedOptimizationForDcs = previous; }
        });
        Test("Checks hint that DCS's mirrors every other frame look choppy with frame generation (GitHub #55)", () =>
        {
            // views.cockpit.* as the #55 / #53 options.lua has them (a nested table under views).
            InventorySnapshot Lua(string cockpit)
            {
                var lua = new LuaOptions("options = {\n\t[\"views\"] = {\n\t\t[\"cockpit\"] = {\n" + cockpit + "\t\t},\n\t},\n}\n"); var settings = new Dictionary<string, string>();
                foreach (var key in new[] { "views.cockpit.mirrors", "views.cockpit.mirrorsEveryFrame" })
                    if (lua.Get(key.Split('.')) is { } raw) settings[key] = raw;
                return new() { OptionsPath = @"C:\Games\Saved Games\DCS\Config\options.lua", DcsSettings = settings };
            }
            var fg = new VrProfile { FrameGen = FrameGeneration.FidelityFx };
            bool Hinted(VrProfile p, InventorySnapshot inv) => ProfileValidation.Validate(p, inv).Any(i => i.Code == "dcs-mirrors-fg" && i.Severity == IssueSeverity.Info && i.Message.Contains("Mirrors every frame"));
            var half = Lua("\t\t\t[\"mirrors\"] = true,\n\t\t\t[\"mirrorsEveryFrame\"] = false,\n\t\t\t[\"mirrorsResolution\"] = 3,\n");
            Require(half.DcsSettings.Count == 2 && Hinted(fg, half) && Hinted(fg with { FrameGen = FrameGeneration.Nvidia }, half), "mirrors on, every other frame, frame generation on: hinted");
            Require(!Hinted(fg with { FrameGen = FrameGeneration.Off }, half) && !Hinted(fg with { Desktop = true }, half), "no frame generation (or desktop): no hint");
            foreach (var (cockpit, why) in new[] { ("\t\t\t[\"mirrors\"] = true,\n\t\t\t[\"mirrorsEveryFrame\"] = true,\n", "every frame"), ("\t\t\t[\"mirrors\"] = false,\n\t\t\t[\"mirrorsEveryFrame\"] = false,\n", "mirrors off"),
                ("\t\t\t[\"mirrors\"] = true,\n", "every-frame key missing"), ("\t\t\t[\"mirrorsEveryFrame\"] = false,\n", "mirrors key missing"), ("", "no cockpit keys") })
                Require(!Hinted(fg, Lua(cockpit)), "no hint: " + why);
        });
        Test("The OpenXR runtime of another headset is named (Varjo, Meta, Virtual Desktop, WMR); Pimax's and SteamVR's are not 'other'", () =>
        {
            Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json") is null && OpenXrRuntimeNames.Other(@"D:\Steam\steamapps\common\SteamVR\steamxr_win64.json") is null && OpenXrRuntimeNames.Other(null) is null);
            Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json") == "Varjo" && OpenXrRuntimeNames.Other(@"C:\Program Files\Oculus\Support\oculus-runtime\oculus_openxr_64.json") == "Meta (Oculus)");
            Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json") == "Virtual Desktop (VDXR)" && OpenXrRuntimeNames.Other(@"C:\Windows\system32\MixedRealityRuntime.json") == "Windows Mixed Reality");
            Require(OpenXrRuntimeNames.Other(@"E:\Tools\SomeRuntime\some_runtime.json") == "some_runtime", "an unknown runtime by its file name");
            Require(new InventorySnapshot { ActiveRuntime = @"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json" }.OtherOpenXrRuntime == "Varjo" && JsonData.Serialize(new InventorySnapshot { ActiveRuntime = "x/VarjoOpenXR.json" }).Replace(" ", "").Contains("\"otherOpenXrRuntime\":\"Varjo\""), "the interface gets it with the inventory");
        });
        Test("autoexec.cfg: HUD_MFD_after_DLSS is found only on a live line", () =>
        {
            Require(FramePacing.HudAfterDlss("max_fps = 90\nHUD_MFD_after_DLSS = true\n") && FramePacing.HudAfterDlss("options.graphics.HUD_MFD_after_DLSS=true"));
            Require(!FramePacing.HudAfterDlss("-- HUD_MFD_after_DLSS = true") && !FramePacing.HudAfterDlss("HUD_MFD_after_DLSS = false") && !FramePacing.HudAfterDlss(""));
            Require(!FramePacing.HudAfterDlss("--[[\nHUD_MFD_after_DLSS = true\n--]]"), "inside a block comment");
            Require(!FramePacing.HudAfterDlss("HUD_MFD_after_DLSS = true\nHUD_MFD_after_DLSS = false"), "the last assignment wins");
        });
        Test("Small fixes: DST-safe DCS lifetime, Sboys \"1.3\", the SteamVR log read once per change", () =>
        {
            // Process.StartTime is local; the helper passes UTC now. An hour of offset (or a DST change) must not matter.
            var startLocal = DateTime.Now.AddSeconds(-25);
            Require(BoostAttach.Choose([new DcsCandidate(7, startLocal, null)], null, null, TimeSpan.FromSeconds(20), DateTime.UtcNow) == 7);
            Require(BoostAttach.Choose([new DcsCandidate(7, DateTime.Now.AddSeconds(-5), null)], null, null, TimeSpan.FromSeconds(20), DateTime.UtcNow) is null);
            InventorySnapshot With(string version) => new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
            Require(GazeBridge.RuntimeProvidesGaze(With("1.3")) && GazeBridge.RuntimeProvidesGaze(With("2.0")) && !GazeBridge.RuntimeProvidesGaze(With("1.2")));
            var log = Make("hmd-cache/vrserver.txt", "x [Info] - Active HMD set to CustomHeadsetOpenVR.AAAA\n");
            var stamp = DateTime.UtcNow.AddMinutes(-1); File.SetLastWriteTimeUtc(log, stamp);
            Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.AAAA");
            File.WriteAllText(log, "x [Info] - Active HMD set to CustomHeadsetOpenVR.BBBB\n"); File.SetLastWriteTimeUtc(log, stamp);
            Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.AAAA", "same length and time: not read again");
            File.AppendAllText(log, "y\n");
            Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.BBBB", "a changed log is read again");
        });
    }
}
