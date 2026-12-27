using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Applying a profile in a fixture DCS: what is planned, written, replaced and put back, and other programs' files.</summary>
static class DeploymentTests
{
    // A development distribution (ControlService.DevelopmentMarker) without the OFXR fork build: frame generation falls back to the
    // pinned upstream package in its packages folder, copied from .cache/packages.
    internal static string DevDistributionWithUpstreamOfxr(string name)
    {
        var dist = Path.Combine(root, name); var package = PackageCatalog.Get("ofxr");
        Directory.CreateDirectory(Path.Combine(dist, "packages"));
        File.Copy(Path.Combine(workspace, ".cache/packages", package.ArchiveName), Path.Combine(dist, "packages", package.ArchiveName), true);
        File.WriteAllText(Path.Combine(dist, ControlService.DevelopmentMarker), "development distribution (test)");
        return dist;
    }

    public static void Register()
    {
        Test("ReShade or another dxgi/d3d11 proxy in DCS's bin is found and named (GitHub #50)", () =>
        {
            var bin = Path.Combine(root, "graphics-addons/bin"); Directory.CreateDirectory(bin);
            (string?, string?) Product(string path) => Path.GetFileName(path) switch
            {
                "dxgi.dll" when File.ReadAllText(path) == "reshade" => ("ReShade", "6.8.0.2155"),
                "dxgi.dll" or "dxgi2.dll" => ("Some Overlay", "1.2"),
                _ => (null, null)
            };
            Require(GraphicsAddons.Detect(bin, product: Product) is null, "a stock bin has none");
            Require(GraphicsAddons.Detect(Path.Combine(root, "graphics-addons/missing"), product: Product) is null, "no folder, none");
            // ReShade installed by its setup as dxgi.dll, with its config and shaders.
            File.WriteAllText(Path.Combine(bin, "dxgi.dll"), "reshade"); File.WriteAllText(Path.Combine(bin, "ReShade.ini"), "");
            Directory.CreateDirectory(Path.Combine(bin, "reshade-shaders"));
            var found = GraphicsAddons.Detect(bin, product: Product);
            Require(found is { IsReShade: true, Version: "6.8.0.2155" } && found.Files.SequenceEqual(["dxgi.dll", "ReShade.ini", "reshade-shaders"]), "ReShade as dxgi.dll");
            var text = GraphicsAddons.Describe(found!);
            Require(text.StartsWith("ReShade 6.8.0.2155 is in DCS's bin folder (dxgi.dll, ReShade.ini, reshade-shaders).", StringComparison.Ordinal) && text.Contains("only part of the image", StringComparison.Ordinal), "named with what is supported");
            // This app's own DLSS 5 loader as dxgi.dll is not a third-party proxy; ReShade chained behind it as dxgi2.dll is.
            File.WriteAllText(Path.Combine(bin, "dxgi.dll"), "cheeky"); File.WriteAllText(Path.Combine(bin, "dxgi2.dll"), "reshade");
            found = GraphicsAddons.Detect(bin, isOurs: p => Path.GetFileName(p) is "dxgi.dll" or "dxgi2.dll", product: p => Path.GetFileName(p) == "dxgi2.dll" ? ("ReShade", "6.7.3") : (null, null));
            Require(found is { IsReShade: true, Version: "6.7.3" } && found.Files[0] == "dxgi2.dll" && !found.Files.Contains("dxgi.dll"), "our loader left out, the chained one kept");
            // ReShade as d3d11.dll, found by its add-ons too.
            foreach (var f in new[] { "dxgi.dll", "dxgi2.dll", "ReShade.ini" }) File.Delete(Path.Combine(bin, f));
            Directory.Delete(Path.Combine(bin, "reshade-shaders"));
            File.WriteAllText(Path.Combine(bin, "d3d11.dll"), ""); File.WriteAllText(Path.Combine(bin, "Generic Depth.addon64"), "");
            found = GraphicsAddons.Detect(bin, product: Product);
            Require(found is { IsReShade: true } && found.Files.SequenceEqual(["d3d11.dll", "Generic Depth.addon64"]), "ReShade as d3d11.dll with an add-on");
            // Another proxy: named by its version information, said the same way.
            File.Delete(Path.Combine(bin, "d3d11.dll")); File.Delete(Path.Combine(bin, "Generic Depth.addon64"));
            File.WriteAllText(Path.Combine(bin, "dxgi.dll"), "overlay");
            found = GraphicsAddons.Detect(bin, product: Product);
            Require(found is { IsReShade: false, Name: "Some Overlay", Version: "1.2" } && GraphicsAddons.Describe(found).StartsWith("Some Overlay 1.2 is in DCS's bin folder (dxgi.dll).", StringComparison.Ordinal), "another dxgi proxy");
            Require(GraphicsAddons.Detect(bin, isOurs: _ => true, product: Product) is null, "only our loader: nothing to say");
            // ReShade's files left without its DLL: said, with a note that it probably does not load.
            File.Delete(Path.Combine(bin, "dxgi.dll")); File.WriteAllText(Path.Combine(bin, "ReShade.log"), "");
            found = GraphicsAddons.Detect(bin, product: Product);
            Require(found is { IsReShade: true } && GraphicsAddons.Describe(found).Contains("probably does not load", StringComparison.Ordinal), "leftover ReShade files");
        });
        Test("ReShade as the dxgi.dll the loader sets aside is one warning, not two (GitHub #50)", () =>
        {
            var dxgi = new ForeignDxgi(@"D:\DCS World\bin\dxgi.dll", "ReShade", "00");
            var reshade = new GraphicsAddon(GraphicsAddons.ReShade, "6.8.0", ["dxgi.dll", "ReShade.ini"]);
            foreach (var keep in new[] { false, true })
            {
                var merged = Readiness.DxgiChecks(new VrProfile { KeepOtherDxgi = keep }, dxgi, reshade).ToArray();
                Require(merged is [{ Id: "foreign-dxgi", State: CheckState.Warning, Title: "ReShade's dxgi.dll" }], "one check for one file: " + string.Join(" | ", merged.Select(c => c.Id)));
                Require(merged[0].Detail.Contains("from ReShade (", StringComparison.Ordinal) && merged[0].Detail.Contains(GraphicsAddons.EffectsNote, StringComparison.Ordinal) == keep,
                    "what Launch DCS does with it, and the effects note only while it keeps working: " + merged[0].Detail);
            }
            // Different files (ReShade as d3d11.dll next to an overlay's dxgi.dll) stay two checks; each alone is one.
            var d3d11 = reshade with { Files = ["d3d11.dll"] };
            Require(Readiness.DxgiChecks(new VrProfile(), dxgi with { Product = "Some Overlay" }, d3d11).Select(c => c.Id).SequenceEqual(["foreign-dxgi", "graphics-addon"]), "two files, two checks");
            Require(Readiness.DxgiChecks(new VrProfile(), null, reshade).Single() is { Id: "graphics-addon", Title: "ReShade" } && Readiness.DxgiChecks(new VrProfile(), dxgi, null).Single().Title == "Another program's dxgi.dll"
                && !Readiness.DxgiChecks(new VrProfile(), null, null).Any(), "alone, each says its own");
        });
        Test("A file that could not be changed is named once in the refusal", () =>
        {
            var path = Path.Combine(root, "problem-text", "dxgi.dll"); Directory.CreateDirectory(Path.GetDirectoryName(path)!); File.WriteAllText(path, "held");
            // Windows names the path in its own message: no second copy in front.
            using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
            {
                try { File.Delete(path); throw new Exception("No failure"); }
                catch (IOException e) { var text = FileProblem.Describe(path, e); Require(text == e.Message && text.Split(Path.GetFullPath(path)).Length == 2, text); }
            }
            Require(FileProblem.Describe(path, new InvalidDataException("Backup integrity failed: restore stopped.")) == path + ": Backup integrity failed: restore stopped.", "a message without the path gets it in front");
        });
        Test("Per-process OpenXR environment reaches child, parent unchanged", () =>
        {
            var parent = Environment.GetEnvironmentVariable("XR_RUNTIME_JSON"); var launch = new LaunchConfiguration(Environment.ProcessPath!, new() { ["XR_RUNTIME_JSON"] = "fixture-runtime.json", ["XR_ENABLE_API_LAYERS"] = "layer-a;layer-b" });
            var start = ControlService.BuildStartInfo(launch);
            if (Path.GetFileNameWithoutExtension(Environment.ProcessPath!).Equals("dotnet", StringComparison.OrdinalIgnoreCase)) start.ArgumentList.Add(System.Reflection.Assembly.GetExecutingAssembly().Location);
            start.ArgumentList.Add("--environment-child"); start.RedirectStandardOutput = true; start.CreateNoWindow = true;
            using var child = Process.Start(start)!; var output = child.StandardOutput.ReadToEnd(); Require(child.WaitForExit(10000)); Require(child.ExitCode == 0); Require(output == "fixture-runtime.json|layer-a;layer-b", output); Require(Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") == parent);
        });
        Test("Baseline and framegen installation in isolated DCS fixture", () =>
        {
            var exe = Make("fixture/bin/DCS.exe", "fixture"); var options = Make("fixture/options.lua", Lua); var runtime = Make("fixture/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("fixture/runtime.dll", "fixture");
            var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }; var before = Hashing.FileSha256(options);
            var ofxr = new ComponentCache(Path.Combine(root, "cache-plan")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
            var planner = new DeploymentPlanner(new(ofxr, null, null)); var p = new VrProfile { FrameGen = FrameGeneration.Nvidia };
            var plan = planner.Build(p, inv, Path.Combine(root, "fixture/managed")); Require(Hashing.FileSha256(options) == before); Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_XRFrameBridge_diagnostic");
            Require(plan.LaunchEnvironment[VectorXr.DisableVariable] == "1", "VectorXR stays off while DCS runs with the profile's own layers");
            var store = new OriginalsStore(Path.Combine(root, "originals/full-plan")); store.Apply(plan); Require(new LuaOptions(File.ReadAllText(options)).Get("VR", "enable") == "true"); Require(store.RestoreOriginals().Complete); Require(Hashing.FileSha256(options) == before);
        });
        Test("Software Quad Views plus framegen deploys per-process configuration", () =>
        {
            var exe = Make("software-quad/bin/DCS.exe", "fixture"); var options = Make("software-quad/options.lua", Lua); var runtime = Make("software-quad/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("software-quad/runtime.dll", "fixture");
            var ofxr = new ComponentCache(Path.Combine(root, "software-quad/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
            var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, Gaze = GazeMode.Fixed };
            var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, SteamVrRuntime = runtime };
            var quadPlanner = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr));
            var plan = quadPlanner.Build(p, inv, Path.Combine(root, "software-quad/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic");
            Require(plan.LaunchEnvironment.ContainsKey("DCSVR_QUAD_SETTINGS")); Require(plan.Files.Any(f => f.Purpose == "Software Quad Views provider"));
            // Quad Views composites its four views; the fork build creates private swapchains only for the submitted pair.
            Require(Hashing.BytesSha256(plan.Files.Single(f => f.Path.EndsWith("XR_APILAYER_XRFrameBridge_diagnostic.dll")).Content) == Hashing.FileSha256(DeferredOfxr));
            Require(new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content), Encoding.UTF8, true).ReadToEnd().Contains("d3d11_bridge=1"));
            // 0010: the smooth cursor's images are read from DCS.exe's own folder when the game has not loaded them.
            var ofxrIni = new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content), Encoding.UTF8, true).ReadToEnd();
            Require(ofxrIni.Contains("smooth_cursor=0") && ofxrIni.Contains("cursor_templates=" + Path.GetDirectoryName(Path.GetFullPath(exe))), "cursor_templates is DCS.exe's folder");
            // Periphery stability reaches the bundled Quad Views' per-process settings: off by default, on with the profile.
            string QuadSettings(ApplyPlan built) => Encoding.UTF8.GetString(built.Files.Single(f => f.Purpose == "Profile Quad Views settings").Content).ReplaceLineEndings("\n");
            Require(QuadSettings(plan).Contains("\ndcsvr_temporal=0\n"));
            var stable = QuadSettings(quadPlanner.Build(p with { PeripheryStability = true, PeripheryStabilityStrength = .25 }, inv, Path.Combine(root, "software-quad/managed-stable")));
            Require(stable.Contains("\ndcsvr_temporal=1\n") && stable.Contains("\ndcsvr_temporal_tau_ms=20\n"), "strength 0.25 is a 20 ms time constant");
            var store = new OriginalsStore(Path.Combine(root, "originals/quad")); store.Apply(plan); var text = File.ReadAllText(plan.LaunchEnvironment["DCSVR_QUAD_SETTINGS"]); Require(text.Contains("[exe:DCS]")); Require(text.Contains("turbo_mode=0")); Require(text.Contains("stereo_output_multiplier=1")); Require(store.RestoreOriginals().Complete);
        });
        Test("Cheeky and OFXR stereo stack installs and restores in isolated fixture", () =>
        {
            var exe = Make("stereo/bin/DCS.exe", "fixture"); var options = Make("stereo/options.lua", Lua); var runtime = Make("stereo/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("stereo/runtime.dll", "fixture");
            var cache = new ComponentCache(Path.Combine(root, "stereo/cache"));
            var ofxr = cache.Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
            var cheeky = cache.Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
            var layer = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
            var p = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true, FrameGen = FrameGeneration.Nvidia };
            var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var plan = new DeploymentPlanner(new(ofxr, cheeky, layer)).Build(p, inv, Path.Combine(root, "stereo/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_XRFrameBridge_diagnostic");
            var store = new OriginalsStore(Path.Combine(root, "originals/stereo")); store.Apply(plan); Require(File.Exists(Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"))); Require(store.RestoreOriginals().Complete); Require(!File.Exists(Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll")));
        });
        Test("Applying a profile over the applied one overwrites its files, Cheeky's dxgi.dll included, with no new backup", () =>
        {
            var exe = Make("replace-cheeky/bin/DCS.exe", "fixture"); var options = Make("replace-cheeky/options.lua", Lua);
            var runtime = Make("replace-cheeky/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("replace-cheeky/runtime.dll", "fixture");
            var cheeky = new ComponentCache(Path.Combine(root, "replace-cheeky/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
            var layer = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
            var p = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
            var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var planner = new DeploymentPlanner(new(null, cheeky, layer)); var managed = Path.Combine(root, "replace-cheeky/managed");
            var store = new OriginalsStore(Path.Combine(root, "originals/replace-cheeky")); store.Apply(planner.Build(p, inv, managed));
            var count = store.Status().Count; var dxgi = Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll");
            var again = planner.Build(p with { PeripheralScale = p.PeripheralScale == .4 ? .5 : .4 }, inv, managed, ownedSettings: store.OwnedSettings(options));
            Require(again.Files.Single(f => f.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase)).ExpectedSha256 is not null, "Existing files are listed as replaced, never refused");
            Require(store.Apply(again).ReplacedForeign.Count == 0 && store.Status().Count == count && store.Status().Files.Single(f => f.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase)).Action == "remove", "Same originals: dxgi.dll was absent");
            Require(store.RestoreOriginals().Complete && !File.Exists(dxgi) && File.ReadAllText(options) == Lua);
        });
        Test("A Cheeky loader identical to the public release, with no record and no mark of ours, is the pilot's: backed up and put back", () =>
        {
            var exe = Make("leftover/bin/DCS.exe", "fixture"); var options = Make("leftover/options.lua", Lua);
            var runtime = Make("leftover/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("leftover/runtime.dll", "fixture");
            var cheeky = new ComponentCache(Path.Combine(root, "leftover/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
            File.Copy(Path.Combine(cheeky, "dxgi.dll"), Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"));
            var plan = new DeploymentPlanner(new(null, cheeky, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll")))
                .Build(new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "leftover/managed"));
            Require(plan.Files.Single(f => f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)).ExpectedSha256 is not null);
            var store = new OriginalsStore(Path.Combine(root, "originals/leftover"));
            // Cheeky's loader is byte-identical to the one DCS Control ships: it may be a Cheeky the pilot installed by hand.
            var loader = Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"); var bytes = File.ReadAllBytes(loader);
            Require(Leftovers.UpstreamHashes.Contains(Hashing.BytesSha256(bytes)), "The pinned loader is one of the upstream-identical components");
            Require(store.Apply(plan).ReplacedForeign.Contains(loader) && store.Status().Files.Single(f => f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)).Action == "restore", "Backed up as another program's file");
            Require(store.RestoreOriginals().Complete && File.ReadAllBytes(loader).AsSpan().SequenceEqual(bytes), "Back to stock DCS puts the pilot's Cheeky loader back");
        });
        Test("options.lua is changed only where the pipeline needs a different value", () =>
        {
            var exe = Make("minimal-lua/bin/DCS.exe", "fixture"); var runtime = Make("minimal-lua/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("minimal-lua/runtime.dll", "fixture");
            var ready = Make("minimal-lua/ready.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_eyeGaze\"] = false,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"Upscaling\"] = \"DLSS\",\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = false,\n\t},\n}\n");
            var planner = new DeploymentPlanner(new(null, null, null)); var stereo = new VrProfile { QuadViews = QuadProvider.None };
            Require(planner.Build(stereo, new() { DcsExecutable = exe, OptionsPath = ready, PimaxRuntime = runtime }, Path.Combine(root, "minimal-lua/managed")).Files.All(f => f.Path != ready));
            var off = Make("minimal-lua/off.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = false,\n\t\t[\"openxr_eyeGaze\"] = false,\n\t},\n}\n");
            var changes = planner.Build(stereo, new() { DcsExecutable = exe, OptionsPath = off, PimaxRuntime = runtime }, Path.Combine(root, "minimal-lua/managed2")).Files.Single(f => f.Path == off).LuaChanges!;
            Require(changes.Select(c => c.Path).SequenceEqual(["VR.enable"])); // eye gaze and other options are never touched
        });
        Test("Another program's dxgi.dll in DCS's bin is reported before Launch sets it aside; ours never is", () =>
        {
            var distribution = Path.Combine(root, "dxgi/distribution");
            // A release's components with their .sha256 files; "our earlier loader" stands for one of KnownComponents.txt.
            foreach (var (folder, content) in new[] { ("cheeky-focus", "our loader"), ("earlier", "our earlier loader") })
                Make($"dxgi/distribution/components/{folder}/dxgi.dll.sha256", Hashing.FileSha256(Make($"dxgi/distribution/components/{folder}/dxgi.dll", content)));
            var service = new ControlService(distribution, Path.Combine(root, "dxgi/state"));
            var exe = Make("dxgi/game/bin/DCS.exe", "fixture");
            var inventory = new InventorySnapshot { DcsExecutable = exe };
            var dlss = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated };
            Require(service.ForeignDxgi(dlss, inventory) is null, "no dxgi.dll");
            Make("dxgi/game/bin/dxgi.dll", "ReShade bytes");
            Require(service.ForeignDxgi(dlss, inventory) is { Name: "another program" } found && found.Path.EndsWith("dxgi.dll"), "a foreign one");
            Require(service.ForeignDxgi(new VrProfile { QuadViews = QuadProvider.PimaxNative }, inventory) is null, "no loader needed, nothing to say");
            // Kept working: the pilot's own file is chained after the DLSS 5 loader as dxgi2.dll; never when off, and never over
            // another program's dxgi2.dll.
            Require(service.ChainedDxgi(dlss, inventory) is { } chained && Encoding.UTF8.GetString(chained) == "ReShade bytes", "chained");
            Require(service.ChainedDxgi(dlss with { KeepOtherDxgi = false }, inventory) is null, "set aside instead");
            Make("dxgi/game/bin/dxgi2.dll", "someone else's chained mod");
            Require(service.ChainedDxgi(dlss, inventory) is null, "another program's dxgi2.dll stays");
            File.Delete(Path.Combine(root, "dxgi/game/bin/dxgi2.dll"));
            Make("dxgi/game/bin/dxgi.dll", "our loader");
            Require(service.ForeignDxgi(dlss, inventory) is null, "our own loader");
            // The record is lost (Windows reinstalled) and an earlier version's loader is still in bin.
            Make("dxgi/game/bin/dxgi.dll", "our earlier loader");
            Require(service.ForeignDxgi(dlss, inventory) is null && service.ChainedDxgi(dlss, inventory) is null, "an earlier version's loader is ours too, and never the pilot's file to chain");
            // Cheeky's own release loader, ours up to 0.7.8: without a record it may be a Cheeky installed by hand.
            var cheeky = new ComponentCache(Path.Combine(root, "dxgi/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
            File.Copy(Path.Combine(cheeky, "dxgi.dll"), Path.Combine(root, "dxgi/game/bin/dxgi.dll"), overwrite: true);
            Require(service.ForeignDxgi(dlss, inventory) is not null, "Cheeky's release loader is named");
        });
        Test("Writes survive a file held for a moment, keep read-only files read-only, and a protected folder is a warning Launch resolves", () =>
        {
            // options.lua made read-only by the pilot: replaced, and still read-only.
            var file = Make("resilience/Config/options.lua", "old");
            File.SetAttributes(file, File.GetAttributes(file) | FileAttributes.ReadOnly);
            AtomicFile.ForceToDisk = true;  // as in the app: written through to the disk
            try { AtomicFile.WriteText(file, "new"); } finally { AtomicFile.ForceToDisk = false; }
            Require(File.ReadAllText(file) == "new" && File.GetAttributes(file).HasFlag(FileAttributes.ReadOnly), "read-only kept");
            File.SetAttributes(file, FileAttributes.Normal);
            // Another program holding the file (an antivirus scan) for a moment: the write waits for it.
            var held = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read);
            Require(DcsVr.Tests.Meanwhile.AtFirst(DcsVr.Tests.Meanwhile.Held, held.Dispose, () => AtomicFile.WriteText(file, "after the scan")), "it was held at the first try");
            Require(File.ReadAllText(file) == "after the scan", "retried until released");
            var tries = 0;
            Throws<UnauthorizedAccessException>(() => AtomicFile.Retry(() => { tries++; throw new UnauthorizedAccessException(); }));
            Require(tries == 8, "a real permission problem fails after the last try");
            // Folders that do not exist are left to their own checks; writable ones are not reported.
            Require(LaunchSafety.UnwritableFolders([Path.Combine(root, "resilience/Config"), Path.Combine(root, "no-such-folder")]).Count == 0);
            var exe = Make("resilience/game/bin/DCS.exe", "fixture");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = file };
            Require(!ProfileValidation.Validate(new VrProfile(), inventory).Any(i => i.Code == "write-access"), "writable folders raise nothing");
            Require(LaunchSafety.WriteAccessAdvice.Contains("Grant access") && LaunchSafety.WriteAdvice().StartsWith(LaunchSafety.WriteAccessAdvice));
        });
        Test("Service validates profile errors before importing packages", () =>
        {
            var state = Path.Combine(root, "early-validation/state"); var service = new ControlService(Path.Combine(root, "missing-distribution"), state);
            try { service.Preview(ProfilePresets.All[5], new()); throw new Exception("Invalid profile accepted"); }
            catch (InvalidDataException e) { Require(e.Message.Contains("nvngx_dlssnr.dll") && !e.Message.Contains("experimental mode")); }
            Require(!Directory.Exists(Path.Combine(state, "cache")));
        });
        Test("Applied launch contract validates without executing DCS", () =>
        {
            var f = LaunchFixture("valid"); var start = f.Service.PrepareLaunchApplied(); Require(start.FileName == f.Exe);
            Require(start.WorkingDirectory == Path.GetDirectoryName(f.Exe)); Require(start.Environment["XR_RUNTIME_JSON"] == f.Runtime);
            Require(!start.UseShellExecute && start.Environment["DCSVR_QUAD_FOCUS"] == "0");
        });
        Test("Launch in 2D: the same contract and environment, the profile stays applied, DCS gets --force_disable_VR", () =>
        {
            var f = LaunchFixture("in-2d"); var before = f.Service.Originals.ReadCurrent()!.Entries.ToDictionary(e => e.Path, e => Hashing.FileSha256(e.Path));
            var vr = f.Service.PrepareLaunchApplied(); var flat = f.Service.PrepareLaunchApplied(in2D: true);
            Require(vr.FileName == flat.FileName && vr.WorkingDirectory == flat.WorkingDirectory && !flat.UseShellExecute, "same executable and folder");
            Require(!vr.Environment.ContainsKey(LaunchArguments.MonitorVariable) && flat.Environment[LaunchArguments.MonitorVariable] == "1", "the engine hook is told of the monitor start");
            Require(File.ReadAllText(Path.Combine(workspace, "native/dcsqvcull/lua/DcsQvCull.lua")).Contains("os.getenv('" + LaunchArguments.MonitorVariable + "')"), "by the name the hook reads");
            Require(vr.Environment.Count == flat.Environment.Count - 1 && vr.Environment.All(p => flat.Environment[p.Key] == p.Value), "otherwise the same environment");
            Require(!vr.ArgumentList.Contains(LaunchArguments.ForceDisableVr) && flat.ArgumentList.Last() == LaunchArguments.ForceDisableVr, "only the 2D start gets the switch");
            Require(!flat.ArgumentList.Contains(LaunchArguments.ForceEnableVr) && flat.ArgumentList.Count(a => a.StartsWith("--force_", StringComparison.Ordinal)) == 1, "never both force switches");
            var inventory = new InventorySnapshot { DcsExecutable = f.Exe, OptionsPath = f.Options, PimaxRuntime = f.Runtime };
            var (sync, start) = f.Service.SyncAndPrepareLaunch(null, inventory, in2D: true);
            Require(sync.Kind == LaunchSyncKind.Unchanged && start.ArgumentList.Contains(LaunchArguments.ForceDisableVr), sync.Message);
            Require(f.Service.Originals.Read().State == "applied" && before.All(p => Hashing.FileSha256(p.Key) == p.Value), "nothing rewritten, the profile stays applied");
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "enable") == "true", "VR.enable stays as the profile wrote it");
            // The same refusals as Launch DCS: a changed owned setting blocks the 2D start too.
            AtomicFile.WriteText(f.Options, File.ReadAllText(f.Options).Replace("enable=true", "enable=false")); Throws<IOException>(() => f.Service.PrepareLaunchApplied(in2D: true));
        });
        Test("Launch accepts unrelated Lua edits and rejects owned-setting edits", () =>
        {
            var f = LaunchFixture("lua-edits"); AtomicFile.WriteText(f.Options, File.ReadAllText(f.Options).Replace("maxFPS=89", "maxFPS=120"));
            Require(f.Service.PrepareLaunchApplied().FileName == f.Exe);
            AtomicFile.WriteText(f.Options, File.ReadAllText(f.Options).Replace("enable=true", "enable=false")); Throws<IOException>(() => f.Service.PrepareLaunchApplied());
        });
        foreach (var manifest in new[] { true, false })
            Test("Launch rejects changed external " + (manifest ? "runtime manifest" : "runtime library"), () =>
            {
                var f = LaunchFixture(manifest ? "manifest-changed" : "library-changed"); AtomicFile.WriteText(manifest ? f.Runtime : f.Library, "changed");
                Throws<IOException>(() => f.Service.PrepareLaunchApplied());
            });
        Test("Launch refuses missing executable", () => { var f = LaunchFixture("missing-exe"); File.Delete(f.Exe); Throws<IOException>(() => f.Service.PrepareLaunchApplied()); });
        Test("An interrupted apply leaves no applied profile to launch; Launch DCS applies again and launches", () =>
        {
            var f = LaunchFixture("interrupted"); var inventory = new InventorySnapshot { DcsExecutable = f.Exe, OptionsPath = f.Options, PimaxRuntime = f.Runtime };
            try { f.Service.Originals.Apply(f.Service.Preview(new() { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 61 }, inventory), i => { if (i == 1) throw new IOException("Injected failure"); }); } catch (IOException) { }
            Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
            var (sync, start) = f.Service.SyncAndPrepareLaunch(new(), inventory);
            Require(sync.Kind == LaunchSyncKind.Applied && start.FileName == f.Exe && f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua);
        });
        Test("A profile replacing the applied one previews and applies directly over it", () =>
        {
            var (fixture, runtime, _, options, exe) = LaunchFixture("replace");
            var service = new ControlService(DevDistributionWithUpstreamOfxr("replace-dist"), fixture.StateRoot);
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None };
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var plan = service.Preview(p, inventory);
            Require(Readiness.Check(p, inventory, service).Checks.Single(c => c.Id == "active-backup").State == CheckState.Pass, "An applied profile is never a blocker");
            var before = service.Originals.Status();
            Require(service.Apply(plan).Current.Status == "applied" && service.Originals.Status() is { State: "applied" } after && after.Files.Count(f => f.Action == "settings") == 1, "Applied over the first profile");
            Require(service.Originals.Status().Files.Single(f => f.Action == "settings").Path == before.Files.Single(f => f.Action == "settings").Path, "options.lua keeps its first original");
            Require(service.Preview(p, inventory).Files.Count == plan.Files.Count && service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua);
        });
        Test("Preview removes its verified extractions", () =>
        {
            var (fixture, runtime, _, options, exe) = LaunchFixture("staging");
            Require(fixture.RestoreOriginals().Complete);
            var service = new ControlService(DevDistributionWithUpstreamOfxr("staging-dist"), fixture.StateRoot); // packages/ holds the pinned OFXR archive.
            service.Preview(new() { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
            var staging = Path.Combine(service.StateRoot, "cache/staging");
            Require(!Directory.Exists(staging) || Directory.GetDirectories(staging).Length == 0);
        });
        Test("Component-normalized INI keeps launch working and Back to stock DCS removes it either way", () =>
        {
            var ini = ConfigurationWriters.Cheeky(new VrProfile { NeuralRendering = true, NeuralIntensity = .35 });
            var target = Path.Combine(root, "ini-normalized/CheekyFoveatedDLSS.ini");
            var store = new OriginalsStore(Path.Combine(root, "ini-normalized/state"));
            var plan = new ApplyPlan("ini", "ini", [new(target, null, Encoding.UTF8.GetBytes(ini), "DLSS and gaze settings", IniValues: IniFile.Parse(ini))], new Dictionary<string, string>(), "DCS.exe");
            var applied = store.Apply(plan).Current;
            // What Cheeky 0.5.x wrote back in a real DCS start: extra defaults and float32 formatting.
            File.WriteAllText(target, ini.Replace("NrIntensity=0.35", "NrIntensity=0.349999994").Replace("TransitionWidth=0.04", "TransitionWidth=0.0399999991") + "CenterPreset=0\nRrCenterPreset=0\n");
            Require(IniFile.Matches(File.ReadAllText(target), applied.Entries[0].IniValues!));
            Require(store.RestoreOriginals().Complete && !File.Exists(target));
            var second = store.Apply(plan).Current;
            File.WriteAllText(target, ini.Replace("NrEnabled=1", "NrEnabled=0"));
            Require(!IniFile.Matches(File.ReadAllText(target), second.Entries[0].IniValues!));
            Require(store.RestoreOriginals().Complete && !File.Exists(target));
        });
        Test("Start with DLSS 5 off: only NrEnabled changes, a missing key is reported, and a flight that never turned it on is no fault", () =>
{
    var on = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true }; var off = on with { NeuralStartsOff = true };
    Dictionary<string, string> onIni = IniFile.Parse(ConfigurationWriters.Cheeky(on)), offIni = IniFile.Parse(ConfigurationWriters.Cheeky(off));
    Require(onIni.Keys.Where(k => onIni[k] != offIni.GetValueOrDefault(k)).SequenceEqual(["CheekyFoveatedDLSS.NrEnabled"]) && offIni.Count == onIni.Count && offIni["CheekyFoveatedDLSS.NrEnabled"] == "0" && offIni["CheekyFoveatedDLSS.D3D11D3D12Transport"] == "1", "the transport stays ready");
    Require(!JsonData.Serialize(on).Contains("neuralStartsOff") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(off))!.NeuralStartsOff, "saved only when set");
    bool Reported(VrProfile p) => ProfileValidation.Validate(p).Any(i => i is { Code: "neural-starts-off-key", Severity: IssueSeverity.Warning });
    Require(!Reported(off) && !Reported(on with { NeuralToggleKey = "Off" }) && Reported(off with { NeuralToggleKey = "Off" }) && !Reported(off with { NeuralRendering = false, NeuralToggleKey = "Off" }), "no key to turn it on");
});
Test("Steam edition launch keeps the profile environment", () =>
        {
            var steamExe = Make("steam-env/steamapps/common/DCSWorld/bin/DCS.exe", "fixture"); var options = Make("steam-env/options.lua", Lua);
            var runtime = Make("steam-env/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("steam-env/runtime.dll", "fixture");
            var steam = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile(), new() { DcsExecutable = steamExe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "steam-env/managed"));
            Require(steam.LaunchEnvironment["SteamAppId"] == "223750" && steam.LaunchEnvironment["SteamGameId"] == "223750");
            // Chosen through a junction to the Steam library: the same DCS, which would restart itself without the profile.
            var link = Path.Combine(root, "steam-env/My DCS");
            using (var mklink = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("cmd.exe") { ArgumentList = { "/c", "mklink", "/J", link, Path.GetFullPath(Path.Combine(Path.GetDirectoryName(steamExe)!, "..")) }, UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true })!)
            { mklink.StandardOutput.ReadToEnd(); mklink.WaitForExit(); }
            try
            {
                var linked = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile(), new() { DcsExecutable = Path.Combine(link, "bin", "DCS.exe"), OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "steam-env/managed"));
                Require(linked.LaunchEnvironment.GetValueOrDefault("SteamAppId") == "223750" && linked.LaunchEnvironment.GetValueOrDefault("SteamGameId") == "223750", "through a link");
            }
            finally { if (Directory.Exists(link)) Directory.Delete(link); }
            var standaloneExe = Make("standalone-env/DCS World/bin/DCS.exe", "fixture"); var standaloneOptions = Make("standalone-env/options.lua", Lua);
            var standalone = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile(), new() { DcsExecutable = standaloneExe, OptionsPath = standaloneOptions, PimaxRuntime = runtime }, Path.Combine(root, "standalone-env/managed"));
            Require(!standalone.LaunchEnvironment.ContainsKey("SteamAppId"));
        });
        Test("Restore removes declared component logs only, never other files", () =>
        {
            var bin = Path.Combine(root, "runtime-logs/bin"); Directory.CreateDirectory(bin);
            var keep = Make("runtime-logs/bin/user.log", "not ours");
            var loader = Path.Combine(bin, "dxgi.dll"); var host = Path.Combine(bin, "Comp/Host.dll");
            var logs = new[] { Path.Combine(bin, "Comp-Loader.log"), Path.Combine(bin, "Comp/Comp-Host.log"), Path.Combine(bin, "Comp/not-a-log.txt") };
            var store = new OriginalsStore(Path.Combine(root, "runtime-logs/state"));
            store.Apply(new ApplyPlan("logs", "logs", [new(loader, null, new byte[] { 1 }, "loader", RuntimeLogs: logs), new(host, null, new byte[] { 2 }, "host")], new Dictionary<string, string>(), "DCS.exe"));
            File.WriteAllText(logs[0], "runtime"); File.WriteAllText(logs[1], "runtime"); File.WriteAllText(logs[2], "not a log");
            Require(store.RestoreOriginals().Complete);
            Require(!File.Exists(loader) && !File.Exists(logs[0]) && !File.Exists(logs[1]) && File.Exists(logs[2]) && File.Exists(keep));
        });
        Test("Small DCS window owns graphics width, height, fullScreen and aspect, and Back to stock DCS puts the user's values back", () =>
        {
            var exe = Make("small-window/bin/DCS.exe", "fixture"); var runtime = Make("small-window/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("small-window/runtime.dll", "fixture");
            const string original = "options = {\n\t[\"graphics\"] = {\n\t\t[\"aspect\"] = 2.3888888888889,\n\t\t[\"fullScreen\"] = true,\n\t\t[\"height\"] = 1440,\n\t\t[\"sync\"] = false,\n\t\t[\"width\"] = 3440,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n";
            var options = Make("small-window/options.lua", original);
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var planner = new DeploymentPlanner(new(null, null, null)); var managed = Path.Combine(root, "small-window/managed");
            var p = new VrProfile { QuadViews = QuadProvider.None, KeepDcsLauncher = true, SmallDcsWindow = true };
            var plan = planner.Build(p, inventory, managed);
            var changes = plan.Files.Single(f => f.Path == options).LuaChanges!.ToDictionary(c => c.Path);
            Require(changes.Keys.Order().SequenceEqual(["graphics.aspect", "graphics.fullScreen", "graphics.height", "graphics.width"]), string.Join(",", changes.Keys));
            Require(changes["graphics.width"] is { PreviousRaw: "3440", InstalledRaw: "1280" } && changes["graphics.height"] is { PreviousRaw: "1440", InstalledRaw: "720" } && changes["graphics.fullScreen"] is { PreviousRaw: "true", InstalledRaw: "false" });
            var store = new OriginalsStore(Path.Combine(root, "originals/small-window")); store.Apply(plan);
            var lua = new LuaOptions(File.ReadAllText(options));
            Require(lua.Get("graphics", "width") == "1280" && lua.Get("graphics", "height") == "720" && lua.Get("graphics", "fullScreen") == "false" && lua.Get("graphics", "sync") == "false");
            Require(store.OwnedSettings(options)!.Keys.Order().SequenceEqual(["graphics.aspect", "graphics.fullScreen", "graphics.height", "graphics.width"]), "the four keys are owned");
            // Turned off in the next profile: the user's own values come back with it, without a restore in between.
            var off = planner.Build(p with { SmallDcsWindow = false }, inventory, managed, ownedSettings: store.OwnedSettings(options));
            store.Apply(off);
            Require(File.ReadAllText(options) == original, "turning it off puts the user's values back");
            store.Apply(planner.Build(p, inventory, managed, ownedSettings: store.OwnedSettings(options)));
            Require(store.RestoreOriginals().Complete && File.ReadAllText(options) == original, "Back to stock DCS is byte-exact");
            var already = Make("small-window/already.lua", "options = {\n\t[\"graphics\"] = {\n\t\t[\"fullScreen\"] = false,\n\t\t[\"height\"] = 720,\n\t\t[\"width\"] = 1280,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            Require(planner.Build(p, inventory with { OptionsPath = already }, Path.Combine(root, "small-window/managed2")).Files.All(f => f.Path != already), "already small: options.lua is not touched");
        });
        Test("A panel-only profile with bundled Quad Views plans through the service with the fork's OFXR in pass-through", () =>
        {
            var dist = Path.Combine(root, "panel-only/dist");
            var quadSource = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
            var quadDir = Path.Combine(dist, "components/quadviews"); Directory.CreateDirectory(quadDir);
            foreach (var name in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
            { File.Copy(Path.Combine(quadSource, name), Path.Combine(quadDir, name), true); File.WriteAllText(Path.Combine(quadDir, name + ".sha256"), Hashing.FileSha256(Path.Combine(quadDir, name))); }
            var ofxrDir = Path.Combine(dist, "components/ofxr"); Directory.CreateDirectory(ofxrDir);
            var ofxrDll = Path.Combine(ofxrDir, "XR_APILAYER_XRFrameBridge_diagnostic.dll");
            File.Copy(DeferredOfxr, ofxrDll, true); File.WriteAllText(ofxrDll + ".sha256", Hashing.FileSha256(ofxrDll));
            var exe = Make("panel-only/bin/DCS.exe", "fixture"); var options = Make("panel-only/options.lua", Lua);
            var runtime = Make("panel-only/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("panel-only/runtime.dll", "fixture");
            var service = new ControlService(dist, Path.Combine(root, "panel-only/state"));
            var draft = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Off, HeadsetPanel = true };
            var plan = service.Preview(draft, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
            var ini = Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content).ReplaceLineEndings("\n");
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';').Contains("XR_APILAYER_XRFrameBridge_diagnostic") && ini.Contains("enabled=0\n") && ini.Contains("d3d11_bridge=0\n"), "OFXR deployed in pass-through");
            Require(plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] != "0:0", "the panel key works without frame generation");
            // Without the panel, nothing of OFXR.
            plan = service.Preview(draft with { HeadsetPanel = false }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
            Require(!plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("XRFrameBridge") && plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] == "0:0", "no OFXR without frame generation or the panel");
        });
        Test("Inventory: the app scans without hashing DCS.exe and its DLLs; the hashes are filled in when shown, as a hashing scan has them", () =>
        {
            var game = Path.Combine(root, "inventory-lazy/bin"); Directory.CreateDirectory(game);
            var exe = Make("inventory-lazy/bin/DCS.exe", "MZ not DCS"); Make("inventory-lazy/bin/dxgi.dll", "MZ a dxgi"); var options = Make("inventory-lazy/sg/Config/options.lua", "options={}");
            var lazy = new WindowsInventory().Capture(exe, options, hashFiles: false);
            var full = new WindowsInventory().Capture(exe, options);
            Require(lazy.Files.Where(f => f.Exists).All(f => f.Sha256 is null) && full.Files.Where(f => f.Exists).All(f => f.Sha256 is not null), "hashed only on request");
            var filled = WindowsInventory.WithFileHashes(lazy);
            Require(filled.Files.Select(f => (f.Path, f.Exists, f.Version, f.Sha256)).SequenceEqual(full.Files.Select(f => (f.Path, f.Exists, f.Version, f.Sha256))), "the same as a hashing scan");
            Require(ReferenceEquals(WindowsInventory.WithFileHashes(filled), filled), "nothing to fill: the same snapshot");
        });
    }
}
