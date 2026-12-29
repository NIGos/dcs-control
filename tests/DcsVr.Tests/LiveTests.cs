using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Live mode: which settings are written while DCS runs, and what waits for the next launch.</summary>
static class LiveTests
{
    public static void Register()
    {
        Test("Live: the live table names real profile settings, each a field of the interface", () =>
        {
            var json = JsonData.ProfileNode(new VrProfile());
            var app = PageScript(); var catalog = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/catalog.js"));
            foreach (var field in LiveSettings.Fields)
            {
                Require(json.ContainsKey(field.Name), "not a profile setting: " + field.Name);
                // DLSS improvements' parts: one field each, built from the catalog (DlssParts.All).
                Require(System.Text.RegularExpressions.Regex.IsMatch(app + catalog, @"field\('" + field.Name + "'|\\b" + field.Name + @": \{name:'[^\n]*needs:")
                    || DlssParts.All.Any(x => x.Json == field.Name) && app.Contains("DLSS_PART_LIST.forEach(x => field(x.json, ", StringComparison.Ordinal), "no interface field: " + field.Name);
                Require(field.In.Length > 0 && field.In.All(LiveSettings.Files.Contains), field.Name);
            }
            Require(LiveSettings.Fields.Select(f => f.Name).Distinct().Count() == LiveSettings.Fields.Count, "listed twice");
            // Read only at start, or carried by Quad Views, OFXR, Cheeky or options.lua: never live.
            foreach (var name in new[] { "engineOptimizations", "engineDevMode", "foveaWidth", "frameGenAdaptiveCadence", "frameGenPassThrough", "frameGen", "farDepth", "frameGenHudSymbology", "frameGenHelmetSymbols", "fpsLimit", "eyeDistance",
                "quadRoundFocus", "quadTurbo", "quadFocusScale", "peripheralScale", "neuralFocusArea", "neuralWorkingScale", "neuralBeforeUpscaling", "quadNeuralEdgeFade", "flowPreset",
                "smoothCursor", "diagnosticOverlayKey", "gaze", "headsetPanel" })
                Require(LiveSettings.Find(name) is null, "must wait for the next launch: " + name);
            // R142: CostWeights and StreamDedupe turn on live. R144 (a current install): AllocSlabs too; before, off only.
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Scene.CostWeights", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Texture.StreamDedupe", "1", "0")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "0", "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "1")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", null)
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "0", "1", current: false) && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "0", current: false));
            // R144: Diagnostics one way: on live, off waits for the next start; never on an older install.
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "1", "0") && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "0", "1")
                && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "1", "0", current: false));
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "ColorFix.Saturation", "1.2", null) && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "VrFx.GazeDof", "1", null)
                && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.PerceptionOnly", "0", "1")
                && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.FarDepthExport", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.PeripheryPreset", "K", "E") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.FocusPreset", "K", "M")
                && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.IgnoreDriverPreset", null, "1"));
            Require(LiveSettings.IsLiveKey(LiveSettings.PupilFile, "DepthBoost.NearM", "1.2", null) && !LiveSettings.IsLiveKey(LiveSettings.PupilFile, "PupilShift.OpenXrEyeGaze", "0", null)
                && !LiveSettings.IsLiveKey(LiveSettings.PupilFile, "DlssPreset.IgnoreDriverPreset", "1", null) && !LiveSettings.IsLiveKey("ofxr_bridge.ini", "overlay.position", "off", null, current07: false)
                && LiveSettings.IsLiveKey("ofxr_bridge.ini", "overlay.position", "off", null));
            // The applied profile's live settings: engine parts only with Engine Optimizations, and only the installed components.
            var journal = new TransactionJournal { Id = "j", ProfileId = "p", Entries = [new() { Path = Path.Combine(root, "x", "DcsQvCull.ini"), InstalledSha256 = "0" }] };
            var visualOnly = LiveSettings.AvailableFields(new VrProfile { ColorMode = ColorMode.Fix }, journal);
            Require(visualOnly.Contains("colorFixSaturation") && !visualOnly.Contains("engineBeeps") && !visualOnly.Contains("depthBoostNearM") && !visualOnly.Contains("gazeDof"));
            Require(LiveSettings.AvailableFields(new VrProfile { EngineOptimizations = true }, journal).Contains("engineBeeps") && LiveSettings.AvailableFields(null, null).Count == 0);
        });
        Test("Live: a live change is written at once while DCS runs, only to its files, and Launch DCS applies the rest later", () =>
        {
            var f = E2e("live-write"); var draft = LiveDraft();
            Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            var before = E2eTree(f, "game", "sg", "state/managed");
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var pupil = LiveEntry(f, LiveSettings.PupilFile).Path;
            var edited = draft with { ColorFixSaturation = 1.2, DepthBoostNearM = 1.2, EngineShadowCache = !draft.EngineShadowCache };
            // Launch, Apply and Back to stock DCS are refused while DCS runs; Live mode is not.
            WhileDcsRuns(f, () => { Throws<InvalidOperationException>(() => f.Service.SyncApplied(edited, E2eInventory(f))); return 0; });
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, E2eInventory(f)));
            Require(result.Written.Order().SequenceEqual(new[] { engine, pupil }.Order(), StringComparer.OrdinalIgnoreCase), "written: " + string.Join(", ", result.Written));
            Require(result.Applied.Order().SequenceEqual(new[] { "colorFixSaturation", "depthBoostNearM", "engineShadowCache" }.Order()) && result.Waiting.Count == 0, result.Message);
            var after = E2eTree(f, "game", "sg", "state/managed");
            var changed = before.Keys.Union(after.Keys).Where(k => before.GetValueOrDefault(k) != after.GetValueOrDefault(k)).Select(k => Path.GetFileName(k)).Order().ToArray();
            Require(changed.SequenceEqual(new[] { LiveSettings.EngineFile, LiveSettings.PupilFile }.Order()), "Only the two live files change: " + E2eDiff(before, after));
            var engineBytes = File.ReadAllBytes(engine);
            Require(engineBytes is [0xFF, 0xFE, ..] && IniFile.Parse(IniFile.Decode(engineBytes))["ColorFix.Saturation"] == "1.2" && IniFile.Parse(File.ReadAllText(pupil))["DepthBoost.NearM"] == "1.2", "New values, the UTF-16 BOM kept");
            Require(LiveEntry(f, LiveSettings.EngineFile).InstalledSha256 == Hashing.FileSha256(engine) && LiveEntry(f, LiveSettings.PupilFile).InstalledSha256 == Hashing.FileSha256(pupil)
                && LiveEntry(f, LiveSettings.PupilFile).IniValues!["DepthBoost.NearM"] == "1.2", "The record holds the new bytes and values");
            Require(ControlService.SameDraft(f.Service.ReadAppliedProfile()!.Profile, draft), "profile.json stays the launched profile");
            f.Service.PrepareLaunchApplied(); // the launch contract still holds
            // The same draft again: already in effect, nothing written.
            var again = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, E2eInventory(f)));
            Require(again.Written.Count == 0 && again.Applied.Count == 3 && again.Waiting.Count == 0, again.Message);
            // DCS closed: Launch DCS applies the draft (profile.json, and anything that waited); a second launch writes nothing.
            var sync = f.Service.SyncApplied(edited, E2eInventory(f));
            Require(sync.Kind == LaunchSyncKind.Applied && ControlService.SameDraft(f.Service.ReadAppliedProfile()!.Profile, edited), sync.Message);
            Require(f.Service.SyncApplied(edited, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Up to date afterwards");
        });
        Test("Live: Pupil shift off in flight keeps the custom IPD the layer applies until DCS's own option is back (next launch)", () =>
        {
            // The fixture's DCS has its custom IPD on (63.5 mm): the layer takes it over while Pupil shift runs. Gaze DoF keeps the
            // layer (and its eye gaze) when Pupil shift goes off, so the file can be written live.
            var f = E2e("live-ipd"); var draft = LiveDraft() with { PupilShift = true, DepthBoost = false, GazeDof = true, EyeDistance = EyeDistanceSource.DcsCustom };
            Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            var pupil = LiveEntry(f, LiveSettings.PupilFile).Path;
            Require(IniFile.Parse(File.ReadAllText(pupil))["PupilShift.Ipd"] == "63.5" && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "false", "launched with DCS's custom IPD in the layer: " + File.ReadAllText(pupil) + " / " + new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable"));
            var off = draft with { PupilShift = false };
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(off, E2eInventory(f)));
            var ini = IniFile.Parse(File.ReadAllText(pupil));
            Require(result.Written.Contains(pupil, StringComparer.OrdinalIgnoreCase) && ini["PupilShift.Enabled"] == "0" && ini["PupilShift.Ipd"] == "63.5", $"{result.Message} Enabled={ini["PupilShift.Enabled"]} Ipd={ini["PupilShift.Ipd"]}");
            Require(LiveEntry(f, LiveSettings.PupilFile).InstalledSha256 == Hashing.FileSha256(pupil), "the record holds the bytes written");
            // The next launch turns DCS's own option on again and the layer's Ipd to 0.
            Require(f.Service.SyncApplied(off, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            Require(IniFile.Parse(File.ReadAllText(pupil))["PupilShift.Ipd"] == "0" && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "true", "DCS's custom IPD back at launch");
            // A manual eye distance through the layer (DCS's option unchanged) still changes live.
            var g = E2e("live-ipd-manual"); var manual = draft with { EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 66 };
            Require(g.Service.SyncApplied(manual, E2eInventory(g)).Kind == LaunchSyncKind.Applied);
            var manualPupil = LiveEntry(g, LiveSettings.PupilFile).Path;
            var moved = WhileDcsRuns(g, () => g.Service.ApplyLive(manual with { EyeDistanceMm = 68 }, E2eInventory(g)));
            Require(IniFile.Parse(File.ReadAllText(manualPupil))["PupilShift.Ipd"] == "68" && moved.Applied.Contains("eyeDistanceMm"), moved.Message);
        });
        Test("Plans: a copied component is planned by its hash and read only when written; one swapped after planning is refused", () =>
        {
            var source = Make("filecontent/component.dll", "MZ component v1"); var old = DateTime.UtcNow.AddMinutes(-10);
            File.SetLastWriteTimeUtc(source, old); File.SetCreationTimeUtc(source, old);
            var reads = FileContent.Reads;
            var planned = FileContent.FromFile(source);
            Require(FileContent.Reads == reads && planned.SourcePath == Path.GetFullPath(source) && planned.Length == new FileInfo(source).Length && planned.Sha256 == Hashing.FileSha256(source), "planned without its bytes");
            Require(Encoding.UTF8.GetString(planned.Read()) == "MZ component v1" && FileContent.Reads == reads + 1, "read when written");
            FileContent inline = Encoding.UTF8.GetBytes("[A]\nX=1\n");
            Require(inline.SourcePath is null && inline.Length == 8 && inline.Sha256 == Hashing.BytesSha256(Encoding.UTF8.GetBytes("[A]\nX=1\n")), "generated bytes");
            // Other bytes of the same length, the times put back: whatever a cached hash says, the bytes read are checked.
            File.WriteAllText(source, "MZ component v2"); File.SetLastWriteTimeUtc(source, old); File.SetCreationTimeUtc(source, old);
            Throws<IOException>(() => planned.Read());
            var bin = Path.Combine(root, "filecontent/bin"); Directory.CreateDirectory(bin); var target = Path.Combine(bin, "component.dll");
            var store = new OriginalsStore(Path.Combine(root, "filecontent/state"));
            Throws<IOException>(() => store.Apply(Plan("swap", new FileMutation(target, null, planned, "fixture", Root: bin))));
            Require(!File.Exists(target), "nothing written from the swapped file");
            // The transaction store (the application installer) checks it the same way.
            Throws<IOException>(() => new TransactionStore(Path.Combine(root, "filecontent/journals")).Apply(Plan("swap", new FileMutation(target, null, planned, "fixture", Root: bin))));
            Require(!File.Exists(target), "nor through the transaction store");
            // Planned again (the file written now, as an update writes it): written byte for byte.
            File.SetLastWriteTimeUtc(source, old.AddMinutes(1));
            store.Apply(Plan("again", new FileMutation(target, null, FileContent.FromFile(source), "fixture", Root: bin)));
            Require(File.ReadAllText(target) == "MZ component v2", "the bytes planned");
            // A large component is streamed: Apply does not hold its bytes (the DLSS 5 runtime is 254 MB).
            var large = Path.Combine(root, "filecontent/large.dll");
            using (var stream = File.Create(large)) { var block = new byte[1 << 20]; new Random(9).NextBytes(block); for (var i = 0; i < 48; i++) stream.Write(block); }
            var largePlan = Plan("large", new FileMutation(Path.Combine(bin, "large.dll"), null, FileContent.FromFile(large), "fixture", Root: bin));
            var allocated = GC.GetAllocatedBytesForCurrentThread();
            store.Apply(largePlan);
            allocated = GC.GetAllocatedBytesForCurrentThread() - allocated;
            Require(allocated < 8L * 1024 * 1024 && Hashing.FileSha256(Path.Combine(bin, "large.dll")) == Hashing.FileSha256(large), $"{allocated / 1048576} MB allocated to write a 48 MB component");
            // A refused DLSS 5 runtime is refused again at the next plan (only passes are kept).
            var junk = Make("filecontent/nvngx_dlssnr.dll", "MZ not a real runtime");
            Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntimeFile(junk, allowModified: true));
            Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntimeFile(junk, allowModified: true));
        });
        Test("Live: an edit reads none of the copied components; a launch deploys them byte for byte; one swapped after its plan is refused", () =>
        {
            var f = E2e("live-noread"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            var reads = FileContent.Reads;
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            Require(FileContent.Reads > reads, "the first launch reads the components it writes");
            var plan = f.Service.Preview(draft, inventory);
            var copied = plan.Files.Where(p => p.Source.SourcePath is not null).ToArray();
            Require(copied.Length >= 4 && copied.All(p => p.Path.EndsWith(".dll", StringComparison.OrdinalIgnoreCase) || p.Path.EndsWith(".lua", StringComparison.OrdinalIgnoreCase)), "the components are copied files: " + string.Join(", ", copied.Select(c => Path.GetFileName(c.Path))));
            foreach (var component in copied)
                Require(File.ReadAllBytes(component.Path).AsSpan().SequenceEqual(File.ReadAllBytes(component.Source.SourcePath!)) && Hashing.FileSha256(component.Path) == component.Source.Sha256, "deployed byte for byte: " + component.Path);
            // In flight: every plan Live mode builds for the edit reads none of them.
            reads = FileContent.Reads;
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 1.2 }, inventory));
            Require(result.Written.Count == 1 && FileContent.Reads == reads, $"{FileContent.Reads - reads} component files read for a live edit: {result.Message}");
            // A launch that writes nothing new reads none of them either.
            Require(f.Service.SyncApplied(draft with { ColorFixSaturation = 1.2 }, inventory).Kind == LaunchSyncKind.Applied && FileContent.Reads == reads, "unchanged components are not read again");
            // The engine loader swapped in the distribution after the plan was made (its .sha256 too): refused when written.
            var g = E2e("swap-after-plan"); var swapInventory = E2eInventory(g);
            var swapPlan = g.Service.Preview(draft, swapInventory);
            var loader = Path.Combine(g.Service.DistributionRoot, "components/dcsqvcull/DcsQvCull.dll");
            File.WriteAllText(loader, "MZ another loader, same size?"); File.WriteAllText(loader + ".sha256", Hashing.FileSha256(loader));
            var deployed = swapPlan.Files.Single(p => p.Source.SourcePath == Path.GetFullPath(loader)).Path;
            Throws<IOException>(() => g.Service.Apply(swapPlan));
            Require(!File.Exists(deployed) || Hashing.FileSha256(deployed) != Hashing.FileSha256(loader), "the swapped loader is not deployed");
        });
        Test("Live: the first edit after a restart with DLSS 5 hashes under 1 MB, makes no private runtime copy and writes what Launch would (review 04)", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            var f = E2e("live-cold"); var inventory = E2eInventory(f);
            f.Service.RememberNeuralRuntime(real);
            var draft = ProfileValidation.ResolveFeatures(LiveDraft() with { NeuralRendering = true, QuadFocusAdapter = true, NeuralRuntimePath = null, RefreshFromHeadset = true });
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied with DLSS 5");
            Require(f.Service.Originals.ReadCurrent()!.Entries.Any(e => e.Path.EndsWith("nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase)), "the runtime is installed");
            // The app restarted while DCS flies: no hash and no verified runtime is remembered.
            Hashing.ForgetCached(); NativeBinary.ForgetVerified();
            var edited = draft with { ColorFixSaturation = 1.2 };
            var (hashed, copies, reads) = (Hashing.BytesHashed, NativeBinary.PrivateCopies, FileContent.Reads);
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
            hashed = Hashing.BytesHashed - hashed;
            Require(hashed < 1 << 20, $"{hashed} bytes hashed for one live edit");
            Require(NativeBinary.PrivateCopies == copies && FileContent.Reads == reads, "no private copy of the runtime (no dcsvr-* folder), no copied file read");
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path;
            Require(result.Written.SequenceEqual([engine], StringComparer.OrdinalIgnoreCase) && result.Applied.SequenceEqual(["colorFixSaturation"]) && result.Waiting.Count == 0, result.Message);
            // The bytes written are those Launch DCS plans for the edit, with every file read and verified.
            var full = f.Service.Preview(edited, inventory);
            Require(File.ReadAllBytes(engine).AsSpan().SequenceEqual(full.Files.Single(p => p.Path.Equals(engine, StringComparison.OrdinalIgnoreCase)).Source.Read()), "the DcsQvCull.ini of the full plan");
            // A second edit is as light; a launch afterwards still verifies the runtime it deploys (none written: unchanged).
            (hashed, copies) = (Hashing.BytesHashed, NativeBinary.PrivateCopies);
            var second = WhileDcsRuns(f, () => f.Service.ApplyLive(edited with { DepthBoostNearM = 1.2 }, inventory));
            Require(Hashing.BytesHashed - hashed < 1 << 20 && NativeBinary.PrivateCopies == copies && second.Applied.Contains("depthBoostNearM"), second.Message);
            Hashing.ForgetCached(); NativeBinary.ForgetVerified(); copies = NativeBinary.PrivateCopies;
            Require(f.Service.SyncApplied(edited with { DepthBoostNearM = 1.2 }, inventory).Kind == LaunchSyncKind.Applied && NativeBinary.PrivateCopies == copies + 1, "Launch verifies the runtime as before");
        });
        Test("Live: the light plans apply and defer exactly what the full plans do, also with a live file changed outside DCS Control (review 04)", () =>
        {
            // Two identical installs; one plans its Live edits as Launch does (every file read), the other the light way.
            var light = E2e("live-parity-light"); var full = E2e("live-parity-full"); full.Service.FullLivePlans = true;
            var draft = LiveDraft();
            foreach (var f in new[] { light, full }) Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            string Outcome(E2eFixture f, LiveApplyResult r) => string.Join(" | ", string.Join(",", r.Applied.Order()), string.Join(",", r.Waiting.Order()), string.Join(",", (r.Held ?? []).Order()),
                string.Join(",", r.Written.Select(w => Path.GetRelativePath(f.Base, w)).Order()), r.Message);
            // The live files as installed, with the install's own folders taken out (the two installs differ only there).
            string Live(E2eFixture f) => string.Join(",", LiveSettings.Files.Select(n => f.Service.Originals.ReadCurrent()!.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(n, StringComparison.OrdinalIgnoreCase)))
                .OfType<JournalEntry>().Select(e => Path.GetFileName(e.Path) + "=" + Hashing.BytesSha256(Encoding.UTF8.GetBytes(IniFile.Decode(File.ReadAllBytes(e.Path)).Replace(f.Base, "<install>", StringComparison.OrdinalIgnoreCase)))));
            void Step(string what, Func<VrProfile, VrProfile> change, Action<E2eFixture>? before = null)
            {
                var outcomes = new List<string>();
                foreach (var f in new[] { light, full })
                {
                    before?.Invoke(f);
                    Hashing.ForgetCached();
                    var r = WhileDcsRuns(f, () => f.Service.ApplyLive(change(draft), E2eInventory(f)));
                    outcomes.Add(Outcome(f, r) + " || " + Live(f));
                }
                Require(outcomes[0] == outcomes[1], what + ": light " + outcomes[0] + " / full " + outcomes[1]);
            }
            Step("live edits", d => d with { ColorFixSaturation = 1.2, DepthBoostNearM = 1.2, EngineShadowCache = !d.EngineShadowCache });
            Step("a setting read at launch next to live ones", d => d with { QuadTurbo = !d.QuadTurbo, QuadSharpening = 0.6, ColorFixSaturation = 1.3 });
            Step("a live setting that also changes options.lua", d => d with { EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 66, ColorFixSaturation = 1.3 });
            Step("PupilShift.ini changed outside DCS Control", d => d with { DepthBoostNearM = 1.4, ColorFixSaturation = 1.4 },
                f => File.AppendAllText(LiveEntry(f, LiveSettings.PupilFile).Path, "\n; edited by hand\n"));
            Step("the draft set back", d => d);
        });
        Test("Live: Off near the ground is written live to the layer's MinAglM and the engine's height export together", () =>
        {
            var f = E2e("live-agl"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            Require(draft.UsesDepthBoost && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            Require(LiveSettings.Find("depthBoostMinAglM") is { Kind: LiveSettings.Kind.Pupil } field && field.In.Order().SequenceEqual(new[] { LiveSettings.EngineFile, LiveSettings.PupilFile }.Order())
                && LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, f.Service.Originals.ReadCurrent()!).Contains("depthBoostMinAglM"), "a live field in both files");
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.AltitudeExport", "1", null) && LiveSettings.IsLiveKey(LiveSettings.PupilFile, "DepthBoost.MinAglM", "150", "0"), "both keys are live");
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var pupil = LiveEntry(f, LiveSettings.PupilFile).Path;
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { DepthBoostMinAglM = 150 }, inventory));
            Require(on.Applied.SequenceEqual(["depthBoostMinAglM"]) && on.Waiting.Count == 0 && on.Written.Order().SequenceEqual(new[] { engine, pupil }.Order(), StringComparer.OrdinalIgnoreCase), on.Message);
            Require(IniFile.Parse(File.ReadAllText(pupil))["DepthBoost.MinAglM"] == "150" && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)))["Perception.AltitudeExport"] == "1", "MinAglM 150 and the height export on");
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(off.Applied.SequenceEqual(["depthBoostMinAglM"]) && off.Waiting.Count == 0 && IniFile.Parse(File.ReadAllText(pupil))["DepthBoost.MinAglM"] == "0"
                && !IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine))).ContainsKey("Perception.AltitudeExport"), "back off: MinAglM 0, no export key: " + off.Message);
        });
        Test("Live: another Periphery or Focus DLSS preset is written live; turning the preset on or off waits", () =>
        {
            var f = E2e("live-dlss"); var draft = LiveDraft() with { PeripheryDlssPreset = PeripheryDlssPreset.E }; var inventory = E2eInventory(f);
            Require(draft.UsesPeripheryDlssPreset && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            var journal = f.Service.Originals.ReadCurrent()!;
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var pupil = LiveEntry(f, LiveSettings.PupilFile);
            Require(LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal).Contains("peripheryDlssPreset"), "offered live");
            // Another letter, and a focus preset: only DcsQvCull.ini changes (the module takes them at its next tick).
            var letter = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { PeripheryDlssPreset = PeripheryDlssPreset.F, FocusDlssPreset = 11 }, inventory));
            Require(letter.Applied.Order().SequenceEqual(new[] { "focusDlssPreset", "peripheryDlssPreset" }) && letter.Waiting.Count == 0 && letter.Written.Single() == engine, letter.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)));
            Require(ini["DLSS.PeripheryPreset"] == "F" && ini["DLSS.FocusPreset"] == "K" && Hashing.FileSha256(pupil.Path) == pupil.InstalledSha256, "new letters; PupilShift.ini untouched");
            // Off: the pupil shift layer's [DlssPreset] (instance creation) and the engine's IgnoreDriverPreset change too: waits.
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { PeripheryDlssPreset = PeripheryDlssPreset.Off }, inventory));
            Require(off.Written.Count == 0 && off.Waiting.Contains("peripheryDlssPreset") && !off.Applied.Contains("peripheryDlssPreset"), off.Message);
        });
        Test("DCS's pixel density changed in DCS: the next launch writes it and says why; in flight the one DCS started with stays, and it holds nothing back", () =>
        {
            var f = E2e("live-density"); const string key = "DLSS.DcsPixelDensity"; const string why = "(DCS's pixel density was changed in DCS)";
            void Set(string? density)
            {
                var text = System.Text.RegularExpressions.Regex.Replace(File.ReadAllText(f.Options), @"\t\t\[""pixel_density""\] = [^\n]*\n", "");
                File.WriteAllText(f.Options, density is null ? text : text.Replace("\t\t[\"custom_IPD\"]", "\t\t[\"pixel_density\"] = " + density + ",\n\t\t[\"custom_IPD\"]"));
                Require(new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "pixel_density") == density, "options.lua: " + density);
            }
            Dictionary<string, string> Installed() => IniFile.Parse(IniFile.Decode(File.ReadAllBytes(LiveEntry(f, LiveSettings.EngineFile).Path)));
            LiveApplyResult Live(VrProfile p) => WhileDcsRuns(f, () => f.Service.ApplyLive(p, E2eInventory(f)));
            var draft = LiveDraft() with { PeripheryDlssPreset = PeripheryDlssPreset.E };
            Set("0.9");
            Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied && Installed().GetValueOrDefault(key) == "0.9", "installed at launch: " + Installed().GetValueOrDefault(key));
            Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "once");
            // Between two launches: another density, then 1 (no key), then back; each is written once, with its own reason.
            foreach (var (raw, value) in new[] { ("1.2", "1.2"), ("1", null), ("0.9", "0.9") })
            {
                Set(raw);
                var again = f.Service.SyncApplied(null, E2eInventory(f));
                Require(again.Kind == LaunchSyncKind.Applied && again.Message.Contains(why) && Installed().GetValueOrDefault(key) == value, raw + ": " + again.Message);
                Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, raw + ": once");
            }
            // In flight DCS goes on with the density it started with: a change in its options writes nothing and holds nothing back,
            // and what a live setting writes keeps the launch's.
            foreach (var raw in new[] { "1.5", "1", null })
            {
                Set(raw);
                Require(Live(draft) is { Written.Count: 0, Applied.Count: 0, Waiting.Count: 0 }, $"{raw}: nothing to do");
                var letter = Live(draft with { PeripheryDlssPreset = PeripheryDlssPreset.F });
                Require(letter.Applied.SequenceEqual(["peripheryDlssPreset"]) && letter.Waiting.Count == 0 && Installed()["DLSS.PeripheryPreset"] == "F" && Installed().GetValueOrDefault(key) == "0.9", $"{raw}: {letter.Message} {Installed().GetValueOrDefault(key)}");
                Require(Live(draft).Applied.SequenceEqual(["peripheryDlssPreset"]) && Installed()["DLSS.PeripheryPreset"] == "E" && Installed().GetValueOrDefault(key) == "0.9", $"{raw}: and back");
            }
            // The next launch takes the new one.
            Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Applied && !Installed().ContainsKey(key), "none in options.lua: left out");
            // Started without one (1), changed in flight: still none.
            Set("0.8");
            Require(Live(draft with { PeripheryDlssPreset = PeripheryDlssPreset.K }).Applied.SequenceEqual(["peripheryDlssPreset"]) && Installed()["DLSS.PeripheryPreset"] == "K" && !Installed().ContainsKey(key), "started at 1: " + Installed().GetValueOrDefault(key));
            // DLSS improvements turned on in flight bring the section, with the density options.lua has, and do not wait for it.
            Set("0.9");
            var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
            File.WriteAllBytes(payload, [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("EdgeRepairLightMotion")]); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
            var off = LiveDraft() with { DlssImprovements = false, DlssEdgeRepair = true };
            Require(f.Service.SyncApplied(off, E2eInventory(f)).Kind == LaunchSyncKind.Applied && !Installed().Keys.Any(k => k.StartsWith("DLSS.", StringComparison.Ordinal)), "no DLSS setting, no section");
            var on = Live(off with { DlssImprovements = true });
            Require(on.Applied.SequenceEqual(["dlssImprovements"]) && on.Waiting.Count == 0 && Installed()["DLSS.EdgeRepair"] == "1" && Installed().GetValueOrDefault(key) == "0.9", on.Message + " " + Installed().GetValueOrDefault(key));
            // A record of an earlier version, which wrote no density: an app update, not a change in DCS.
            Set("0.9"); Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied); Set("1.1");
            var baseline = Path.Combine(f.Service.Originals.Directory, "baseline.json"); var record = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baseline))!;
            record["current"]!["appVersion"] = "0.8.0"; AtomicFile.WriteText(baseline, record.ToJsonString(JsonData.Options));
            var updated = f.Service.SyncApplied(null, E2eInventory(f));
            Require(updated.Kind == LaunchSyncKind.Applied && updated.Message.Contains("(this version of DCS Control writes updated settings)") && Installed().GetValueOrDefault(key) == "1.1", updated.Message);
        });
        Test("Live: a setting read at launch writes nothing and waits; a live one in the same edit still applies", () =>
        {
            var f = E2e("live-wait"); var draft = LiveDraft() with { EngineDiagnosticHooks = true }; var inventory = E2eInventory(f);
            f.Service.SyncApplied(draft, inventory);
            var before = E2eTree(f, "game", "sg", "state/managed"); var journal = f.Service.Originals.ReadCurrent()!;
            // Diagnostic hooks stay installed until DCS restarts: turning them off waits, and the engine file waits whole, with
            // the live edit in it.
            var start = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = false, ColorFixSaturation = 1.3 }, inventory));
            Require(start.Written.Count == 0 && start.Applied.Count == 0 && start.Waiting.Order().SequenceEqual(new[] { "colorFixSaturation", "engineDiagnosticHooks" }), start.Message);
            Require(E2eDiff(before, E2eTree(f, "game", "sg", "state/managed")) == "" && f.Service.Originals.ReadCurrent()!.Entries.Select(e => e.InstalledSha256).SequenceEqual(journal.Entries.Select(e => e.InstalledSha256)), "Nothing written");
            // Quad Views' turbo is read at start: settings.cfg waits whole (its live sharpening with it); the engine's change applies.
            var quad = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadTurbo = !draft.QuadTurbo, QuadSharpening = 0.6, ColorFixSaturation = 1.3 }, inventory));
            Require(quad.Applied.SequenceEqual(["colorFixSaturation"]) && quad.Waiting.Order().SequenceEqual(new[] { "quadSharpening", "quadTurbo" }) && quad.Written.Single().EndsWith(LiveSettings.EngineFile), quad.Message);
            var settings = journal.Entries.Single(e => Path.GetFileName(e.Path) == "settings.cfg");
            Require(Hashing.FileSha256(settings.Path) == settings.InstalledSha256, "settings.cfg untouched");
            // A live setting whose change also reaches a file read at launch waits: the eye distance set here also turns DCS's
            // custom IPD off in options.lua. The eye distance source itself is never live.
            var source = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 66 }, inventory));
            Require(source.Waiting.Contains("eyeDistance") && !source.Applied.Contains("eyeDistance"), source.Message);
            // A live file changed outside DCS Control is not written over: Launch DCS writes it again.
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; File.AppendAllText(engine, "\n; edited\n", Encoding.Unicode);
            var edited = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 1.4 }, inventory));
            Require(!edited.Written.Any(w => w.EndsWith(LiveSettings.EngineFile)) && edited.Waiting.Contains("colorFixSaturation") && File.ReadAllText(engine).EndsWith("; edited\n"), edited.Message);
            // The record refuses a stale caller: another apply in between, or a file that changed since it was read.
            Throws<InvalidOperationException>(() => f.Service.Originals.UpdateInstalledLive("another-apply", [(engine, [1], LiveEntry(f, LiveSettings.EngineFile).InstalledSha256)]));
            Throws<IOException>(() => f.Service.Originals.UpdateInstalledLive(f.Service.Originals.ReadCurrent()!.Id, [(engine, [1], LiveEntry(f, LiveSettings.EngineFile).InstalledSha256)]));
        });
        Test("Live: refused without the applied profile; a draft set back is applied again at launch; Back to stock DCS restores everything", () =>
        {
            var f = E2e("live-restore"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            var pristine = E2eTree(f, "game", "sg");
            Throws<InvalidOperationException>(() => f.Service.ApplyLive(draft, inventory)); // nothing applied yet
            f.Service.SyncApplied(draft, inventory);
            // Another profile (its features, so its id), or other DCS files: Launch DCS applies it first.
            Throws<InvalidOperationException>(() => WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { Id = "e2e-other" }, inventory)));
            Throws<InvalidOperationException>(() => WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory with { OptionsPath = Make("e2e/live-restore/other/options.lua", E2eLua) })));
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var launched = File.ReadAllBytes(engine);
            WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 0.8 }, inventory));
            Require(!File.ReadAllBytes(engine).AsSpan().SequenceEqual(launched), "written live");
            // Set back to the applied values: the draft is the applied profile again, but its file is not; Launch DCS sees it.
            var back = f.Service.SyncApplied(draft, inventory);
            Require(back.Kind == LaunchSyncKind.Applied && File.ReadAllBytes(engine).AsSpan().SequenceEqual(launched), back.Message);
            Require(back.Message.Contains("(settings changed live are set back)"), "the reason names the live change, not an app update: " + back.Message);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged);
            // Back to stock DCS after a live apply: complete, nothing left.
            WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 0.9, DepthBoostNearM = 1.3 }, inventory));
            var restored = f.Service.RestoreOriginals();
            Require(restored.Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" }, string.Join("; ", restored.Conflicts));
            Require(E2eDiff(pristine, E2eTree(f, "game", "sg")) == "" && !Directory.Exists(Path.Combine(f.Base, "state/managed/profiles", draft.Id)), "Stock DCS again: " + E2eDiff(pristine, E2eTree(f, "game", "sg")));
        });
        Test("Live: a setting changed live and set back is applied again at launch, for every live file", () =>
        {
            var quadViews = LiveDraft() with { FrameGen = FrameGeneration.Nvidia };
            foreach (var (file, draft, live) in new (string, VrProfile, Func<VrProfile, VrProfile>)[]
            {
                (LiveSettings.EngineFile, quadViews, p => p with { ColorFixSaturation = 0.8 }), (LiveSettings.PupilFile, quadViews, p => p with { DepthBoostNearM = 1.3 }),
                (LiveSettings.QuadFile, quadViews, p => p with { QuadSharpening = 0.55 }), (LiveSettings.FlowFile, quadViews, p => p with { ShowOverlay = !p.ShowOverlay }),
                (LiveSettings.NeuralFile, LiveCheekyDraft(), p => p with { NeuralIntensity = 0.45 }),
            })
            {
                var f = E2e("live-back-" + file.ToLowerInvariant().Replace('.', '-')); var inventory = E2eInventory(f);
                CheekyRuntime(f, CheekyReloads()); f.Service.SyncApplied(draft, inventory);
                var path = LiveEntry(f, file).Path; var launched = File.ReadAllBytes(path);
                var written = WhileDcsRuns(f, () => f.Service.ApplyLive(live(draft), inventory));
                Require(written.Written.Any(w => w.EndsWith(file)) && !File.ReadAllBytes(path).AsSpan().SequenceEqual(launched), file + " written live: " + written.Message);
                var back = f.Service.SyncApplied(draft, inventory);
                Require(back.Kind == LaunchSyncKind.Applied && back.Message.Contains("(settings changed live are set back)") && File.ReadAllBytes(path).AsSpan().SequenceEqual(launched), file + ": " + back.Message);
                Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, file + ": once");
            }
        });
        Test("Pimax Play as the focus source: its new values are written in place, and its unreadable file never brings back the profile's own focus", () =>
        {
            var f = E2e("live-back-pimax"); var inventory = E2eInventory(f); var pimax = Make("e2e/live-back-pimax/global.json", PimaxJson(1, .66, .20, .66, .66));
            var draft = LiveDraft() with { FoveaSource = FoveaSource.PimaxPlay, FoveaWidth = .5, FoveaHeight = .5 };
            var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
            try
            {
                f.Service.SyncApplied(draft, inventory); var quad = LiveEntry(f, LiveSettings.QuadFile).Path;
                Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, "nothing to do");
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
                Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.FoveaUpdated && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, "new values: in place, once");
                var pimaxs = File.ReadAllBytes(quad);
                File.Delete(pimax);
                var sync = f.Service.SyncApplied(draft, inventory);
                Require(sync.Kind == LaunchSyncKind.Unchanged && File.ReadAllBytes(quad).AsSpan().SequenceEqual(pimaxs), "Pimax Play's file is gone, its values stay: " + sync.Message);
                // Readable again: a setting changed live and set back is seen here too.
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
                Require(WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadSharpening = 0.55 }, inventory)).Written.Count == 1);
                Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && File.ReadAllBytes(quad).AsSpan().SequenceEqual(pimaxs), "set back");
                // Foveated frame generation composes the picture itself: a new Center Resolution reaches its file as well (GitHub #94).
                var foveated = draft with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true }; f.Service.SyncApplied(foveated, inventory);
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33, gaze: .28));
                Require(f.Service.SyncApplied(foveated, inventory) is { Kind: LaunchSyncKind.Applied } both && both.Message.Contains("Pimax Play changed"), "written in full");
                Require(File.ReadAllText(LiveEntry(f, LiveSettings.QuadFile).Path).Contains("stereo_output_multiplier=1.2\n") && File.ReadAllText(LiveEntry(f, LiveSettings.FlowFile).Path).Contains("\nfoveated_single_layer_scale=120"), "both files at 120%");
                Require(f.Service.SyncApplied(foveated, inventory).Kind == LaunchSyncKind.Unchanged, "once");
                // Its file gone: focus and picture size stay as installed, and frame generation turned off in flight keeps the size too.
                var installedFiles = new[] { LiveSettings.QuadFile, LiveSettings.FlowFile }.Select(n => LiveEntry(f, n).Path).ToArray(); var before = installedFiles.Select(File.ReadAllText).ToArray();
                // Another Center Resolution in flight waits for the next launch, and nothing else with it.
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33, gaze: .35));
                Require(WhileDcsRuns(f, () => f.Service.ApplyLive(foveated with { ShowOverlay = !foveated.ShowOverlay }, inventory)).Written.SequenceEqual([installedFiles[1]]) && File.ReadAllText(installedFiles[1]).Contains("\nfoveated_single_layer_scale=120"), "the panel changes in flight, the picture's size stays");
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33, gaze: .28)); f.Service.SyncApplied(foveated, inventory);
                File.Delete(pimax);
                Require(f.Service.SyncApplied(foveated, inventory) is { Kind: LaunchSyncKind.Unchanged } && installedFiles.Select(File.ReadAllText).SequenceEqual(before), "Pimax Play's file is gone, the picture's size stays");
                // Frame generation over the whole picture, turned off in flight: it still runs, so the picture keeps its size, with Pimax Play's focus too.
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33, gaze: .28));
                var whole = foveated with { FrameGenFoveated = false, FrameGenLowMemory = false }; f.Service.SyncApplied(whole, inventory);
                var size = File.ReadLines(installedFiles[0]).Single(l => l.StartsWith("stereo_output_multiplier="));
                WhileDcsRuns(f, () => f.Service.ApplyLive(whole with { FrameGen = FrameGeneration.Off, QuadSharpening = 0.55 }, inventory));
                var flown = File.ReadAllLines(installedFiles[0]);
                Require(size == "stereo_output_multiplier=1" && flown.Contains(size) && flown.Any(l => l.StartsWith("sharpen") && l.Contains("0.55")), "the running size: " + size + " / " + flown.Single(l => l.StartsWith("stereo_output_multiplier=")));
                // The other way round, at a size that is no round number in binary, and with another size chosen in flight.
                foreach (var change in new Func<VrProfile, VrProfile>[] { p => p with { FrameGen = FrameGeneration.Nvidia }, p => p with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = .8 } })
                {
                    var without = whole with { FrameGen = FrameGeneration.Off, QuadSharpening = 0.7 }; f.Service.SyncApplied(without, inventory);
                    Require(File.ReadAllText(installedFiles[0]).Contains("stereo_output_multiplier=1.2\n"), "120% without frame generation");
                    WhileDcsRuns(f, () => f.Service.ApplyLive(change(without) with { QuadSharpening = 0.55 }, inventory));
                    flown = File.ReadAllLines(installedFiles[0]);
                    Require(flown.Contains("stereo_output_multiplier=1.2") && flown.Any(l => l.StartsWith("sharpen") && l.Contains("0.55")), "sharpening changes in flight, the picture's size waits");
                }
            }
            finally { PimaxFovea.SettingsPath = previous; }
        });
        Test("Live: applied and waiting are counted against what is installed now, not profile.json (R148 steps 15 and 16)", () =>
        {
            var f = E2e("live-installed"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && !draft.EngineDiagnosticHooks);
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
            // Steps 1-2 and 14: Quad Views' sharpening and periphery contrast live, then Diagnostic hooks on.
            var sharp = draft with { QuadSharpening = 0.3, QuadPeripheryContrast = 0.6 };
            var first = WhileDcsRuns(f, () => f.Service.ApplyLive(sharp, inventory));
            Require(first.Written.SequenceEqual([settings]) && first.Applied.Order().SequenceEqual(new[] { "quadPeripheryContrast", "quadSharpening" }) && first.Waiting.Count == 0, first.Message);
            var hooks = sharp with { EngineDiagnosticHooks = true };
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(hooks, inventory));
            Require(on.Written.SequenceEqual([engine]) && on.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "quadPeripheryContrast", "quadSharpening" }) && on.Waiting.Count == 0, on.Message);
            // Step 15: Quad Views turbo waits, and settings.cfg with it; the sharpening and contrast written before are in effect
            // (R148 listed them as waiting too).
            var turbo = WhileDcsRuns(f, () => f.Service.ApplyLive(hooks with { QuadTurbo = !draft.QuadTurbo }, inventory));
            Require(turbo.Written.Count == 0 && turbo.Waiting.SequenceEqual(["quadTurbo"]) && turbo.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "quadPeripheryContrast", "quadSharpening" }), turbo.Message);
            Require(turbo.Message == "Already in effect. 1 setting waits for the next launch.", turbo.Message);
            // Step 16, back to the launched profile: Quad Views goes back live; Diagnostic hooks stay in until DCS restarts, so
            // the engine file waits and the hooks are listed as waiting (R148: waiting []).
            var back = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(back.Written.SequenceEqual([settings]) && back.Applied.Order().SequenceEqual(new[] { "quadPeripheryContrast", "quadSharpening" }) && back.Waiting.SequenceEqual(["engineDiagnosticHooks"]), back.Message);
            Require(IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)))["General.Diagnostics"] == "1" && IniFile.Parse(File.ReadAllText(settings))["exe:DCS.sharpen_focus_view"] == IniFile.Parse(ConfigurationWriters.QuadViews(draft))["exe:DCS.sharpen_focus_view"], "hooks kept, sharpening back");
            var still = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(still.Written.Count == 0 && still.Applied.Count == 0 && still.Waiting.SequenceEqual(["engineDiagnosticHooks"]), still.Message);
            var record = Path.Combine(f.Service.StateRoot, "live.json");
            Require(File.Exists(record) && File.ReadAllText(record).Contains("engineDiagnosticHooks"), "recorded");
            // Launch DCS (a new apply) makes profile.json what is in effect again.
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "the engine file differs from the launched one");
            var fresh = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(fresh.Written.Count == 0 && fresh.Applied.Count == 0 && fresh.Waiting.Count == 0, fresh.Message);
            // A record that cannot be read counts for nothing.
            File.WriteAllText(record, "{ not json");
            Require(WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadSharpening = 0.4 }, inventory)).Applied.SequenceEqual(["quadSharpening"]), "unreadable record");
        });
    }
}
