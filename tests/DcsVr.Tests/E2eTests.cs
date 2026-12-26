using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>End to end: a whole fake PC per test (DCS install, Saved Games, OpenXR runtimes, distribution, state).</summary>
static class E2eTests
{
    internal static VrProfile E2eA() => ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-a", Name = "A · stereo, Foveated SR", QuadViews = QuadProvider.None, FoveatedDlss = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
    internal static VrProfile E2eB(string? neural) => ProfileValidation.ResolveFeatures(new VrProfile
    {
        Id = "e2e-b", Name = "B · Quad Views, DLSS 5, frame generation", QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = neural is not null, NeuralRuntimePath = neural, FocusDlssPreset = neural is null ? 0 : 11,
        FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90, RefreshFromHeadset = false, DisableDcsVSync = true, EngineOptimizations = true, FoveaSource = FoveaSource.Profile
    });
    internal static VrProfile E2eC(string? neural) => ProfileValidation.ResolveFeatures(E2eB(neural) with { Id = "e2e-c", Name = "C · optimizations only", Desktop = true });
    internal static VrProfile E2eD() => ProfileValidation.ResolveFeatures(new VrProfile
    {
        Id = "e2e-d", Name = "D · Sboys", Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed,
        FrameGen = FrameGeneration.FidelityFx, SmallDcsWindow = true, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 40, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false
    });

    public static void Register()
    {
        Test("E2E: switching A, B, C, D, B and Back to stock DCS installs each plan exactly and leaves no trace", () =>
        {
            var neural = RealNeuralRuntime(); if (neural is null) Console.WriteLine("NOTE e2e switching: no nvngx_dlssnr.dll, B runs without DLSS 5");
            var f = E2e("switching"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options); var owned = new HashSet<string>();
            foreach (var (step, profile) in new[] { ("A", E2eA()), ("B", E2eB(neural)), ("C", E2eC(neural)), ("D", E2eD()), ("B again", E2eB(neural)) })
            {
                var sync = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(sync.Kind == LaunchSyncKind.Applied && sync.Notes is not { Count: > 0 }, step + ": " + sync.Message);
                E2eCheckApplied(f, profile, step, baseTree, owned);
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, step + ": a second launch rewrites the profile");
                // Optimizations only leaves options.lua as it was but for the DCS launcher, which a launch from the app always skips.
                if (step == "C") Require(File.ReadAllText(f.Options) == E2eLua.Replace("[\"launcher\"] = true", "[\"launcher\"] = false"), "Optimizations only changes nothing but the launcher: " + File.ReadAllText(f.Options));
                if (step == "D") Require(new LuaOptions(File.ReadAllText(f.Options)) is var d && d.Get("graphics", "width") == "1280" && d.Get("graphics", "fullScreen") == "false" && d.Get("graphics", "maxFPS") == "40", "D's window and cap");
            }
            Require(f.Service.RestoreOriginals().Complete);
            Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
            var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
            E2eCheckClean(f, "Back to stock DCS");
        });
        Test("E2E: an apply or a Back to stock DCS cut short is finished by the next launch or restore", () =>
        {
            var neural = RealNeuralRuntime();
            var f = E2e("interrupted"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options); var owned = new HashSet<string>();
            f.Service.SyncApplied(E2eA(), E2eInventory(f));
            E2eCheckApplied(f, E2eA(), "A", baseTree, owned);
            // Cut short half-way through writing B over A.
            var plan = f.Service.Preview(E2eB(neural), E2eInventory(f));
            try { f.Service.Originals.Apply(plan, i => { if (i == plan.Files.Count / 2) throw new IOException("Injected failure"); }); throw new Exception("No failure"); }
            catch (IOException e) when (e.Message.Contains("Injected failure")) { }
            Require(f.Service.Originals.Status() is { State: "applying", Current: null } && f.Service.ReadAppliedProfile() is null, "Nothing counts as applied");
            Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
            var (sync, start) = f.Service.SyncAndPrepareLaunch(E2eB(neural), E2eInventory(f));
            Require(sync.Kind == LaunchSyncKind.Applied && start.FileName == f.Exe, sync.Message);
            E2eCheckApplied(f, E2eB(neural), "B after the interrupted apply", baseTree, owned);
            // Back to stock DCS cut short: a file held open by another program cannot be removed.
            RestoreResult HeldRestore(string held) { using (new FileStream(held, FileMode.Open, FileAccess.Read, FileShare.Read)) return f.Service.RestoreOriginals(); }
            var launch = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path;
            var partial = HeldRestore(launch);
            Require(!partial.Complete && partial.Conflicts.Single().Split(Path.GetFullPath(launch)).Length == 2 && f.Service.Originals.Status() is { State: "restoring", Count: 1 }, "Only the held file is left: " + string.Join("; ", partial.Conflicts));
            Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
            // Launch after the half restore: A is written over what is left.
            var again = f.Service.SyncAndPrepareLaunch(E2eA(), E2eInventory(f)).Sync;
            Require(again.Kind == LaunchSyncKind.Applied && !File.Exists(launch), again.Message);
            owned.Clear(); E2eCheckApplied(f, E2eA(), "A after the interrupted restore", baseTree, owned);
            // Cut short again, then Back to stock DCS once more finishes it.
            var aLaunch = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path;
            Require(!HeldRestore(aLaunch).Complete);
            Require(f.Service.RestoreOriginals().Complete);
            Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
            var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
            E2eCheckClean(f, "Back to stock DCS after an interrupted restore");
        });
        Test("E2E: the pilot's edits between launches (options.lua, another dxgi.dll, a deleted file, Pimax Play, DCS's custom IPD) are handled", () =>
        {
            var neural = RealNeuralRuntime();
            var f = E2e("edits"); var baseTree = E2eTree(f, "game", "sg");
            var pimax = Make("e2e/edits/pimax-play/global.json", PimaxJson(1, .66, .20, .66, .66));
            var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
            try
            {
                var profile = E2eB(neural) with { FoveaSource = FoveaSource.PimaxPlay, PupilShift = true, Gaze = GazeMode.EyeTracked, EyeDistance = EyeDistanceSource.DcsCustom };
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
                var journal = f.Service.Originals.ReadCurrent()!;
                string Installed(string name) => f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == name).Path;
                Require(File.ReadAllText(Installed("PupilShift.ini")).Contains("Ipd=63.5") && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "false", "The layer takes over DCS's custom IPD");
                // DCS rewrote Max FPS (owned) and the pilot changed the resolution (not owned).
                AtomicFile.WriteText(f.Options, new LuaOptions(new LuaOptions(File.ReadAllText(f.Options)).SetLiteral(["graphics", "maxFPS"], "144")).SetLiteral(["graphics", "width"], "1920"));
                var realigned = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(realigned.Kind == LaunchSyncKind.SettingsRealigned && new LuaOptions(File.ReadAllText(f.Options)) is var l1 && l1.Get("graphics", "maxFPS") == "45" && l1.Get("graphics", "width") == "1920", realigned.Message);
                // The pilot set another IPD in DCS (DCS turns its custom IPD on again).
                AtomicFile.WriteText(f.Options, new LuaOptions(new LuaOptions(File.ReadAllText(f.Options)).SetLiteral(["VR", "custom_IPD_enable"], "true")).SetLiteral(["VR", "custom_IPD"], "66"));
                var ipd = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(ipd.Kind == LaunchSyncKind.Applied && ipd.Message.Contains("custom IPD") && File.ReadAllText(Installed("PupilShift.ini")).Contains("Ipd=66")
                    && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "false", ipd.Message);
                E2eCheckApplied(f, profile, "after the IPD change", baseTree, [], new LuaOptions(E2eLua.Replace("63.5", "66")));
                // Another program's dxgi.dll (ReShade) installed over the DLSS 5 loader.
                var dxgi = Path.Combine(Path.GetDirectoryName(f.Exe)!, "dxgi.dll"); var dxgi2 = Path.Combine(Path.GetDirectoryName(f.Exe)!, "dxgi2.dll");
                if (neural is not null)
                {
                    File.WriteAllText(dxgi, "MZ ReShade 6.0 (fixture)");
                    var reshade = f.Service.SyncApplied(profile, E2eInventory(f));
                    Require(reshade.Kind == LaunchSyncKind.Applied && reshade.Notes!.Any(n => n.Contains("dxgi.dll")) && File.ReadAllText(dxgi2) == "MZ ReShade 6.0 (fixture)" && File.ReadAllText(dxgi).Contains("focus loader"), reshade.Message);
                }
                // A managed file deleted (an antivirus): the next launch writes it again.
                var manifest = Installed("ofxr.json"); File.Delete(manifest);
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied && File.Exists(manifest));
                // Pimax Play's focus changed.
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
                var pimaxSync = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(pimaxSync.Kind is LaunchSyncKind.FoveaUpdated or LaunchSyncKind.Applied && File.ReadAllText(Installed("settings.cfg")).Contains("horizontal_focus_section=0.33"), pimaxSync.Message);
                f.Service.PrepareLaunchApplied();
                // Another profile, then Back to stock DCS: the pilot's edits and ReShade stay, owned settings go back.
                Require(f.Service.SyncApplied(E2eA(), E2eInventory(f)).Kind == LaunchSyncKind.Applied);
                Require(f.Service.RestoreOriginals().Complete);
                var lua = new LuaOptions(File.ReadAllText(f.Options));
                Require(lua.Get("graphics", "maxFPS") == "120" && lua.Get("graphics", "width") == "1920" && lua.Get("VR", "custom_IPD_enable") == "true" && lua.Get("VR", "custom_IPD") == "66"
                    && lua.Get("graphics", "Upscaling") == "\"TAA\"" && lua.Get("VR", "enable") == "false" && lua.Get("miscellaneous", "launcher") == "true", File.ReadAllText(f.Options));
                Require(neural is null ? !File.Exists(dxgi) : File.ReadAllText(dxgi) == "MZ ReShade 6.0 (fixture)", "ReShade is the pilot's dxgi.dll now");
                var expected = new SortedDictionary<string, string>(baseTree, StringComparer.OrdinalIgnoreCase);
                if (neural is not null) expected[Path.GetRelativePath(f.Base, dxgi)] = Hashing.FileSha256(dxgi);
                var after = E2eTree(f, "game", "sg"); after.Remove(Path.GetRelativePath(f.Base, f.Options)); expected.Remove(Path.GetRelativePath(f.Base, f.Options));
                Require(after.SequenceEqual(expected), "DCS's folders differ: " + E2eDiff(expected, after));
                E2eCheckClean(f, "Back to stock DCS after edits");
            }
            finally { PimaxFovea.SettingsPath = previous; }
        });
        Test("E2E: state written by 0.5.10 (no lastInstalled, an older profile.json) keeps launching, takes a new profile and restores", () =>
        {
            var neural = RealNeuralRuntime();
            var f = E2e("upgrade"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options);
            var old = E2eA() with { Id = "pimax-old", Name = "0.5.10 profile" };
            f.Service.SyncApplied(old, E2eInventory(f));
            // Shape the state as 0.5.10 left it: profile.json without the fields added since, baseline.json without lastInstalled.
            void MakeOld()
            {
                var baselinePath = Path.Combine(f.Service.Originals.Directory, "baseline.json");
                var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject(); baseline.Remove("lastInstalled");
                if (baseline["current"] is System.Text.Json.Nodes.JsonObject current)
                    foreach (var entry in current["entries"]!.AsArray().Select(e => e!.AsObject()).Where(e => Path.GetFileName((string)e["path"]!) == "profile.json"))
                    {
                        var path = (string)entry["path"]!; var saved = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!.AsObject();
                        foreach (var key in new[] { "focusDlssPreset", "engineShadowCache" }) Require(saved.Remove(key), "profile.json has " + key);
                        AtomicFile.WriteText(path, saved.ToJsonString(JsonData.Options)); entry["installedSha256"] = Hashing.FileSha256(path);
                    }
                AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
            }
            MakeOld();
            Require(f.Service.ReadAppliedProfile() is { Profile.FocusDlssPreset: 0 } applied && applied.Profile.Id == "pimax-old", "The older profile.json reads");
            f.Service.PrepareLaunchApplied();
            Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "The CLI launch of the applied profile writes nothing");
            Require(f.Service.SyncApplied(f.Service.ReadAppliedProfile()!.Profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "The app's draft loaded from it writes nothing");
            var owned = new HashSet<string>();
            var b = f.Service.SyncApplied(E2eB(neural), E2eInventory(f));
            Require(b.Kind == LaunchSyncKind.Applied && b.ReplacedProfileId == "pimax-old", b.Message);
            E2eCheckApplied(f, E2eB(neural), "B over the 0.5.10 profile", baseTree, owned);
            // 0.5.10 interrupted an apply: "applying", no applied profile, no lastInstalled.
            var plan = f.Service.Preview(E2eA(), E2eInventory(f));
            try { f.Service.Originals.Apply(plan, i => { if (i == 2) throw new IOException("Injected failure"); }); } catch (IOException) { }
            MakeOld();
            Require(f.Service.Originals.Status() is { State: "applying" });
            Require(f.Service.RestoreOriginals().Complete);
            Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
            var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
            E2eCheckClean(f, "Back to stock DCS from 0.5.10 state");
        });
        Test("E2E: component settings this version writes differently are applied once at launch; a refresh change keeps its own reason", () =>
        {
            var f = E2e("writers");
            // 0 Hz: the headset is in standby.
            void Refresh(int hz) => PimaxLog(HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(f.Base, "pimax-" + hz), hz == 0 ? 90 : hz, SteadyHz(hz == 0 ? 12.86 : hz));
            string? Cap() => new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS");
            var (previous, clock) = (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.Clock); var own = Cap(); Refresh(90);
            try
            {
                var profile = E2eB(null) with { RefreshFromHeadset = true };
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Unchanged right after the apply");
                // As 0.5.10 left it: its OFXR ini had no adaptive_cadence, and its journal recorded the hash of that file.
                var baselinePath = Path.Combine(f.Service.Originals.Directory, "baseline.json");
                var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject();
                var entry = baseline["current"]!["entries"]!.AsArray().Select(e => e!.AsObject()).Single(e => Path.GetFileName((string)e["path"]!) == "ofxr_bridge.ini");
                var ini = (string)entry["path"]!;
                var older = string.Join("\n", File.ReadAllText(ini).Split('\n').Where(l => !l.Contains("adaptive_cadence") && !l.Contains("only when needed")));
                File.WriteAllBytes(ini, [.. Encoding.Unicode.GetPreamble(), .. Encoding.Unicode.GetBytes(older)]); entry["installedSha256"] = Hashing.FileSha256(ini);
                AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
                f.Service.PrepareLaunchApplied(); // intact as recorded: only the writers differ
                var updated = f.Service.SyncApplied(null, E2eInventory(f));
                Require(updated.Kind == LaunchSyncKind.Applied && updated.Message.Contains("(this version of DCS Control writes updated settings)") && File.ReadAllText(ini).Contains("adaptive_cadence="), updated.Message);
                Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "A second launch writes nothing");
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Nor does the app's draft");
                // The headset now runs at 120 Hz: the frame limit follows, with the refresh rate as the reason.
                Refresh(120);
                var refresh = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(refresh.Kind == LaunchSyncKind.Applied && refresh.Message.Contains("(the headset's refresh rate changed)") && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "60", refresh.Message);
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Up to date at 120 Hz");
                // The rate is not known (standby): the pilot's own limit is back, neither the last reading's nor one for the 90 Hz in
                // the profile; the headset may run at another rate by now.
                Refresh(0);
                Require(FramePacing.Describe(HeadsetRefresh.Resolve(profile), f.Service.WithOwnFrameCap(E2eInventory(f))).DcsCap == FramePacing.PositiveNumber(own), "the limit shown is the pilot's, not the 60 installed");
                var unknown = f.Service.SyncApplied(profile, E2eInventory(f));
                Require(unknown.Kind == LaunchSyncKind.Applied && unknown.Message.Contains("not known now, so DCS keeps your own frame limit") && Cap() == own, unknown.Message + " " + Cap());
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "once");
                var changed = profile with { HeadsetRefreshHz = 72, DisableDcsVSync = !profile.DisableDcsVSync };
                Require(f.Service.SyncApplied(changed, E2eInventory(f)).Kind == LaunchSyncKind.Applied && Cap() == own, "DCS keeps the pilot's own limit, not " + Cap());
                Require(f.Service.SyncApplied(changed, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Up to date without a rate");
                Refresh(120);
                var known = f.Service.SyncApplied(changed, E2eInventory(f));
                Require(known.Kind == LaunchSyncKind.Applied && known.Message.Contains("(the headset's refresh rate is known now)") && Cap() == "60", known.Message);
                // Live, a rate not known now holds nothing back: DCS keeps the limit it started with, as any limit is read at start.
                Refresh(0);
                var live = WhileDcsRuns(f, () => f.Service.ApplyLive(changed with { EngineBeeps = !changed.EngineBeeps }, E2eInventory(f)));
                Require(live.Applied.SequenceEqual(["engineBeeps"]) && live.Waiting.Count == 0 && Cap() == "60", live.Message);
                Require(f.Service.RestoreOriginals().Complete && Cap() == own);
            }
            finally { (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.Clock) = (previous, clock); }
        });
        Test("E2E: after an app update that changed only component files, Launch DCS installs this version's components once", () =>
        {
            var f = E2e("components");
            // The update: the same settings, new builds of the engine module and of Quad Views in the distribution.
            void Update(string relative, byte[] bytes) { var path = Path.Combine(f.Service.DistributionRoot, "components", relative); File.WriteAllBytes(path, bytes); AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path)); }
            foreach (var (profile, component) in new[] { (E2eB(null), "dcsqvcull/DcsQvCullPayload.dll"),
                (ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-qv", Name = "Quad Views only", QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false }), "quadviews/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll") })
            {
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
                Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": unchanged right after the apply");
                // GitHub #72: the record as an earlier version leaves it. With the same files nothing waits for a launch.
                var baselineJson = Path.Combine(f.Service.Originals.Directory, "baseline.json");
                void RecordedBy(string version) => File.WriteAllText(baselineJson, System.Text.RegularExpressions.Regex.Replace(File.ReadAllText(baselineJson), "(\"[Aa]ppVersion\"\\s*:\\s*)\"[^\"]*\"", "$1\"" + version + "\""));
                RecordedBy("0.7.5-preview");
                Require(!f.Service.UpdateNotInstalled(f.Service.ReadAppliedProfile(), E2eInventory(f)), component + ": an earlier version's record with this version's files waits for nothing");
                var source = Path.Combine(f.Service.DistributionRoot, "components", component);
                var newer = File.ReadAllBytes(source).Concat(Encoding.ASCII.GetBytes(" (next build)")).ToArray();
                Update(component, newer);
                RecordedBy("0.7.4-preview"); // another record (the check is kept per record and version)
                Require(f.Service.UpdateNotInstalled(f.Service.ReadAppliedProfile(), E2eInventory(f)), component + ": the earlier version's component is named as not installed yet");
                Require(!f.Service.UpdateNotInstalled(f.Service.ReadAppliedProfile(), E2eInventory(f) with { DcsRunning = true }), component + ": not while DCS runs");
                var installed = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path).Equals(Path.GetFileName(component), StringComparison.OrdinalIgnoreCase)).Path;
                f.Service.PrepareLaunchApplied(); // intact as recorded: only the distribution has a newer build
                var updated = f.Service.SyncApplied(null, E2eInventory(f));
                Require(updated.Kind == LaunchSyncKind.Applied && updated.Message.Contains("(this version of DCS Control installs updated components)"), component + ": " + updated.Message);
                Require(File.ReadAllBytes(installed).AsSpan().SequenceEqual(newer), component + ": the installed file is still the earlier build");
                Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": a second launch writes nothing");
                Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": nor does the app's draft");
            }
            Require(f.Service.RestoreOriginals().Complete);
        });
        Test("E2E: a release whose OFXR fork DLL is missing refuses frame generation instead of deploying upstream OFXR 0.2.1; only a development distribution falls back", () =>
        {
            var f = E2e("ofxr-missing");
            var dll = Path.Combine(f.Service.DistributionRoot, "components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll");
            File.Delete(dll); File.Delete(dll + ".sha256");
            var package = PackageCatalog.Get("ofxr");
            Directory.CreateDirectory(f.Service.PackageRoot);
            File.Copy(Path.Combine(workspace, ".cache/packages", package.ArchiveName), Path.Combine(f.Service.PackageRoot, package.ArchiveName));
            // Frame generation on Pimax's own quad views: the route the upstream fallback used to take.
            var fg = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-fg", Name = "Frame generation, native quad views", QuadViews = QuadProvider.PimaxNative, FrameGen = FrameGeneration.Nvidia, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            var refused = false;
            try { f.Service.Preview(fg, E2eInventory(f)); }
            catch (InvalidDataException e) { refused = e.Message.Contains("OFXR layer is modified or incomplete"); }
            Require(refused, "a release without the fork DLL deploys nothing");
            File.WriteAllText(Path.Combine(f.Service.DistributionRoot, ControlService.DevelopmentMarker), "development distribution (test)");
            var plan = f.Service.Preview(fg, E2eInventory(f));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';').Contains("XR_APILAYER_XRFrameBridge_diagnostic"), "the development fallback still deploys the upstream package");
        });
        Test("E2E: Ultraleap turned on or off in Windows after a launch is a change Launch DCS applies; the Checks and Live mode say it waits for the next launch (GitHub #35)", () =>
        {
            var f = E2e("hands-state");
            var dll = Make("e2e/hands-state/ultraleap/UltraleapHandTracking.dll", "fixture");
            var manifest = Make("e2e/hands-state/ultraleap/UltraleapHandTracking.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"}}");
            InventorySnapshot With(bool on, bool running = false) => E2eInventory(f) with { Layers = [new("LocalMachine", manifest, on, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)], DcsRunning = running };
            string Layers() => JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path)).Environment["XR_ENABLE_API_LAYERS"];
            // r2dseu's order: launched with Ultraleap off in Windows, Quad Views and frame generation on, then Ultraleap turned on.
            var profile = E2eB(null);
            Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Applied && !Layers().Contains("ULTRALEAP"));
            Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Unchanged, "nothing changed yet");
            Require(f.Service.RegisteredLayerChange(With(false)) is null, "the Checks see nothing yet");
            var running = f.Service.RegisteredLayerChange(With(true, running: true));
            Require(running is not null && running.StartsWith("Ultraleap hand tracking was turned on in Windows") && running.Contains("next Launch DCS"), "while DCS runs: at the next launch: " + running);
            Require(f.Service.RegisteredLayerChange(With(true))!.Contains("Launch DCS applies the profile again"), "DCS closed");
            // The Checks list it (and no longer call Ultraleap an add-on that loads first).
            var report = Readiness.Check(profile, With(true, running: true), f.Service);
            Require(report.Checks.Single(c => c.Id == "layers-changed").State == CheckState.Warning, "the Checks: " + string.Join(" | ", report.Checks.Select(c => c.Id)));
            Require(report.Checks.Any(c => c.Id == "hand-tracking" && c.State == CheckState.Pass) && !report.Checks.Any(c => c.Id == "implicit-layers" && c.Detail.Contains("ULTRALEAP")), "Ultraleap is moved, not foreign");
            var on = f.Service.SyncApplied(null, With(true));
            Require(on.Kind == LaunchSyncKind.Applied && on.Message.Contains("(Ultraleap hand tracking was turned on in Windows)"), on.Message);
            Require(Layers().Contains("XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic"), "below Quad Views, above OFXR: " + Layers());
            f.Service.PrepareLaunchApplied();
            Require(f.Service.SyncApplied(profile, With(true)).Kind == LaunchSyncKind.Unchanged && f.Service.RegisteredLayerChange(With(true)) is null, "applied once");
            // Turned off again: the copy below Quad Views goes too (it would load although the pilot turned it off).
            var off = f.Service.SyncApplied(profile, With(false));
            Require(off.Kind == LaunchSyncKind.Applied && off.Message.Contains("(Ultraleap hand tracking was turned off in Windows)") && !Layers().Contains("ULTRALEAP"), off.Message);
            Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Unchanged);
            Require(f.Service.RestoreOriginals().Complete);
        });
        Test("E2E: VectorXR's Quadviews turned on or off after a launch changes DCS's quad views option at the next one, with the same layers (GitHub #82)", () =>
        {
            var f = E2e("vxr-quad");
            AtomicFile.WriteText(f.Options, E2eLua.Contains("openxr_quadView") ? new LuaOptions(E2eLua).SetLiteral(["VR", "openxr_quadView"], "false") : throw new InvalidOperationException("the fixture's options.lua names no quad views option"));
            var dll = Make("e2e/vxr-quad/vxr/layer.dll", "fixture");
            var manifest = Make("e2e/vxr-quad/vxr/vectorxr.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"" + VectorXr.LayerName + "\",\"library_path\":\".\\\\layer.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"x\",\"disable_environment\":\"" + VectorXr.DisableVariable + "\"}}");
            var config = Path.Combine(root, "e2e/vxr-quad/settings.json"); var reads = 0;
            void Quad(bool on) => AtomicFile.WriteText(config, "{\"version\":3,\"applications\":[{\"id\":\"dcs\",\"match\":{\"exe\":\"DCS.exe\"}}],\"modules\":{\"pivotxr\":{\"enabled\":true},\"quadviews\":{\"enabled\":" + (on ? "true" : "false") + "}}}");
            InventorySnapshot Now() => E2eInventory(f) with { Layers = [new("HKLM", manifest, true, VectorXr.LayerName, dll, true)] };
            string? Option() => new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "openxr_quadView");
            var noConfig = VectorXr.ConfigPathProvider; VectorXr.ConfigPathProvider = () => { reads++; return config; };
            try
            {
                var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-vxr", Name = "VectorXR", QuadViews = QuadProvider.None, KeepVectorXrHeadRotation = true, RefreshFromHeadset = false });
                Quad(false);
                Require(f.Service.SyncApplied(profile, Now()).Kind == LaunchSyncKind.Applied && f.Service.SyncApplied(profile, Now()).Kind == LaunchSyncKind.Unchanged, "applied once");
                Require(Option() == "false", "Quadviews off: the option as it was: " + Option());
                reads = 0; f.Service.Preview(profile, Now());
                Require(reads == 1, "one plan reads VectorXR's settings once: " + reads);
                Quad(true);
                var on = f.Service.SyncApplied(profile, Now());
                Require(on.Kind == LaunchSyncKind.Applied && on.Message.Contains("quad views option") && Option() == "true", on.Message + " " + Option());
                Require(f.Service.SyncApplied(profile, Now()).Kind == LaunchSyncKind.Unchanged, "once");
                Quad(false);
                Require(f.Service.SyncApplied(profile, Now()).Kind == LaunchSyncKind.Applied && Option() == "false", "off again: " + Option());
                Require(f.Service.RestoreOriginals().Complete);
            }
            finally { VectorXr.ConfigPathProvider = noConfig; }
        });
        Test("Launch DCS's layer comparison: same layers unchanged, a moved order or another disabled registration is a change", () =>
        {
            Dictionary<string, string> Env(string layers, params string[] disabled) { var e = new Dictionary<string, string> { ["XR_ENABLE_API_LAYERS"] = layers, ["XR_API_LAYER_PATH"] = "x", ["DCSVR_QUAD_FOCUS"] = "0" }; foreach (var d in disabled) e[d] = "1"; return e; }
            Require(InstalledComparison.LayerChange(Env("a;b", "DISABLE_A"), Env("a;b", "DISABLE_A")) is null);
            var focus = Env("a;b"); focus["DCSVR_QUAD_FOCUS"] = "1";
            Require(InstalledComparison.LayerChange(Env("a;b"), focus) is null, "other variables are not layers");
            // A manifest may name its disable variable as it likes (VR add-ons, Off for DCS): counted when the caller names it.
            var toolkitOff = Env("a;b"); toolkitOff["TOOLKIT_OFF"] = "1";
            Require(InstalledComparison.LayerChange(Env("a;b"), toolkitOff) is null && InstalledComparison.LayerChange(Env("a;b"), toolkitOff, ["TOOLKIT_OFF"]) is not null
                && InstalledComparison.LayerChange(toolkitOff, Env("a;b"), ["toolkit_off"]) is not null, "a named disable variable counts both ways");
            Require(InstalledComparison.LayerChange(Env("q;o;XR_APILAYER_ULTRALEAP_hand_tracking"), Env("q;XR_APILAYER_ULTRALEAP_hand_tracking;o")) == "the OpenXR layers registered in Windows changed", "0.7.0's order");
            Require(InstalledComparison.LayerChange(Env("q"), Env("q", "DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking")) is not null, "a registration now turned off for DCS");
            Require(InstalledComparison.LayerChange(Env("q"), Env("q", "QV_OFF")) is null && InstalledComparison.LayerChange(Env("q"), Env("q", "QV_OFF"), ["QV_OFF"]) is not null, "a disable variable the manifest named its own way");
            Require(InstalledComparison.LayerChange(null, Env("q")) is not null, "no record");
        });
        Test("E2E: the CLI's apply, launch-check and restore write exactly what the app writes", () =>
        {
            // The CLI built with this test run (DcsVr.Tests.csproj references it), never an older build lying around.
            var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
                .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
            if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
            var neural = RealNeuralRuntime();
            var f = E2e("cli"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options);
            (int Code, string Output) Cli(params string[] arguments)
            {
                var start = new ProcessStartInfo(cli) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
                foreach (var argument in arguments.Concat(["--state", f.Service.StateRoot, "--distribution", f.Service.DistributionRoot])) start.ArgumentList.Add(argument);
                // The child sees what this runner sees (no DCS running, the fixture RTX 4090), even with DCS open on this PC.
                start.Environment["DCSVR_TEST_NO_DCS"] = "1";
                using var process = Process.Start(start)!;
                var output = process.StandardOutput.ReadToEndAsync(); var error = process.StandardError.ReadToEndAsync();
                if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("CLI timed out"); }
                return (process.ExitCode, output.Result + error.Result);
            }
            foreach (var (step, draft) in new[] { ("A", E2eA() with { RuntimeManifestPath = f.Pimax }), ("B", E2eB(neural) with { RuntimeManifestPath = f.Pimax }), ("D", E2eD() with { RuntimeManifestPath = f.SteamVr }) })
            {
                // The app: Apply without launching.
                Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
                var app = E2eTree(f, "game", "sg", "state/managed"); var appStatus = f.Service.Originals.Status();
                Require(f.Service.RestoreOriginals().Complete);
                // The CLI, with the same profile file.
                var file = Path.Combine(f.Base, step + ".json"); f.Service.SaveProfile(draft, file);
                var applied = Cli("apply", "--profile", file, "--dcs", f.Exe, "--options", f.Options);
                Require(applied.Code == 0, step + ": " + applied.Output);
                var cliTree = E2eTree(f, "game", "sg", "state/managed");
                Require(cliTree.SequenceEqual(app), step + ": the CLI wrote other files than the app: " + E2eDiff(app, cliTree));
                var cliStatus = f.Service.Originals.Status();
                Require(cliStatus.Count == appStatus.Count && cliStatus.Files.Select(i => i.Path + i.Action + i.Foreign).SequenceEqual(appStatus.Files.Select(i => i.Path + i.Action + i.Foreign)), step + ": other originals");
                var check = Cli("launch-check"); Require(check.Code == 0 && check.Output.Contains(f.Exe), step + ": " + check.Output);
                f.Service.PrepareLaunchApplied();
                Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, step + ": the app sees the CLI's apply as its own");
                var restored = Cli("restore"); Require(restored.Code == 0, step + ": " + restored.Output);
                Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua) && E2eTree(f, "game", "sg").SequenceEqual(baseTree), step + ": the CLI's restore");
                E2eCheckClean(f, step + " CLI restore");
            }
        });
        Test("E2E: CPU Boost and Free VRAM records left by an ended helper survive a moment when the file cannot be read", () =>
        {
            // Another program (an antivirus) holds the record open for reading but allows deletion: the record must not be lost.
            var state = PathPolicy.UnderRoot(root, "e2e/boost-left/state"); Directory.CreateDirectory(Path.Combine(state, "boost"));
            using var self = Process.GetCurrentProcess();
            var affinity = (ulong)(long)self.ProcessorAffinity; var priority = self.PriorityClass.ToString();
            // This process, recorded with the values it has now: restoring it changes nothing.
            AtomicFile.WriteText(BoostRuntime.LedgerPath(state), JsonData.Serialize(new[] { new BoostChange(self.Id, self.ProcessName, self.StartTime.Ticks, affinity, priority, affinity, priority) }));
            using (new FileStream(BoostRuntime.LedgerPath(state), FileMode.Open, FileAccess.Read, FileShare.Delete)) BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state));
            Require(File.Exists(BoostRuntime.LedgerPath(state)), "The ledger is kept for the next start");
            Require(BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state)) == 1 && !File.Exists(BoostRuntime.LedgerPath(state)), "and restored then");
            var app = Make("e2e/boost-left/Fixture Reopen App.exe", "");
            AtomicFile.WriteText(BoostRuntime.ClosedPath(state), JsonData.Serialize(new[] { new ClosedProcess(500, 1, "Fixture Reopen App", app, "\"" + app + "\"", true) }));
            var started = new List<ReopenTarget>();
            using (new FileStream(BoostRuntime.ClosedPath(state), FileMode.Open, FileAccess.Read, FileShare.Delete)) BoostRuntime.ReopenClosedFile(BoostRuntime.ClosedPath(state), t => { started.Add(t); return null; });
            Require(started.Count == 0 && File.Exists(BoostRuntime.ClosedPath(state)), "The closed programs are kept for the next start");
            Require(BoostRuntime.ReopenClosedFile(BoostRuntime.ClosedPath(state), t => { started.Add(t); return null; }) is { Count: 1 } && started.Count == 1 && !File.Exists(BoostRuntime.ClosedPath(state)));
            // A damaged record cannot be used: it goes, nothing is touched.
            File.WriteAllText(BoostRuntime.LedgerPath(state), "{ damaged");
            Require(BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state)) == 0 && !File.Exists(BoostRuntime.LedgerPath(state)));
        });

        Test("E2E: a DCS install removed from its folder drops its entries at Back to stock DCS; a root missing down to the drive is kept and reported", () =>
        {
            // (a) The install's bin folder deleted while its parent still exists (DCS uninstalled or moved).
            var game = Path.GetFullPath(Path.Combine(root, "e2e/root-gone/game")); var bin = Path.Combine(game, "bin"); Directory.CreateDirectory(bin);
            var config = Path.GetFullPath(Path.Combine(root, "e2e/root-gone/sg/Config")); var kept = Make("e2e/root-gone/sg/Config/settings.cfg", "original");
            var store = new OriginalsStore(Path.Combine(root, "e2e/root-gone/state"));
            store.Apply(Plan("p", Write(Path.Combine(bin, "dxgi.dll"), "loader", bin), Write(Path.Combine(bin, "Sub/host.dll"), "host", bin), Write(kept, "changed", config)));
            Directory.Delete(bin, true);
            Require(store.RestoreOriginals().Complete && store.Status() is { Count: 0, State: "clean" } && !Directory.Exists(bin) && File.ReadAllText(kept) == "original", "Dropped, nothing rebuilt; the rest restored");
            // (b) A root whose whole path is missing down to the drive (a volume mounted elsewhere, a removed top folder): kept and
            // reported, never dropped. Recorded by hand in the baseline: nothing is ever written outside the fixture.
            var drive = Path.GetPathRoot(Path.GetFullPath(root))!; var top = Path.Combine(drive, "NoSuchTop-" + Guid.NewGuid().ToString("N")); var missingBin = Path.Combine(top, "bin");
            Require(!Directory.Exists(top));
            var other = new OriginalsStore(Path.Combine(root, "e2e/root-missing/state")); var local = Make("e2e/root-missing/bin/a.cfg", "A");
            other.Apply(Plan("p", Write(local, "a1", Path.GetDirectoryName(local))));
            var baselinePath = Path.Combine(other.Directory, "baseline.json");
            var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject();
            var files = baseline["files"]!.AsArray();
            files.Add(System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new OriginalFile { Path = Path.Combine(missingBin, "dxgi.dll"), Root = missingBin })));
            AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
            var result = other.RestoreOriginals();
            Require(!Directory.Exists(top), "Nothing created at the drive's root");
            Require(!result.Complete && result.Conflicts.Single().StartsWith(Path.Combine(missingBin, "dxgi.dll")) && other.Status() is { Count: 1, State: "restoring" } && File.ReadAllText(local) == "A", "Kept and reported: " + string.Join("; ", result.Conflicts));
        });
    }
}
