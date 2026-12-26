using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>DLSS: Cheeky, Foveated Super Resolution, DLSS 5 and its runtime, DLSS improvements and presets.</summary>
static class DlssTests
{
    /// <summary>A stereo DLSS 5 distribution (Cheeky components with their hash files) and DCS fixture for ControlService.Preview.</summary>
    internal static (ControlService Service, InventorySnapshot Inventory, string Options) NeuralFixture(string name)
    {
        var prefix = "saved-runtime/" + name;
        var distribution = Path.Combine(root, prefix, "dist");
        foreach (var file in new[] { "components/cheeky-focus/dxgi.dll", "components/cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "components/cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "components/CheekyOpenXRLayer.dll" })
        {
            var path = Make(prefix + "/dist/" + file, "Never load this fixture: " + file);
            AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path));
        }
        var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
        Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
        return (new ControlService(distribution, Path.Combine(root, prefix, "state")), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, options);
    }
    internal static readonly VrProfile stereoNeural = new VrProfile { Id = "stereo-dlss5", QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Off, NeuralRendering = true, NeuralRuntimePath = null };

    public static void Register()
    {
        Test("Foveated Super Resolution is stereo only: Quad Views turns it off and never deploys Cheeky for it", () =>
        {
            foreach (var provider in new[] { QuadProvider.QuadViewsFoveated, QuadProvider.PimaxNative })
            {
                var p = new VrProfile { QuadViews = provider, FoveatedDlss = true, QuadFocusAdapter = true };
                Require(!p.UsesFoveatedDlss && !p.UsesCheeky && !p.UsesQuadFocus, provider + ": ignored with Quad Views");
                Require(!ProfileValidation.Validate(p).Any(i => i.Code.StartsWith("quad-")), provider + ": no Cheeky error, DLSS is simply off");
                Require(ProfileValidation.ResolveFeatures(p) is { FoveatedDlss: false, QuadFocusAdapter: false } r && r.QuadViews == provider, provider + ": settled to DLSS off, provider kept");
            }
            var dlss5 = ProfileValidation.ResolveFeatures(ProfilePresets.All[5] with { FoveatedDlss = true });
            Require(dlss5 is { FoveatedDlss: false, NeuralRendering: true, UsesQuadFocus: true }, "DLSS 5 with Quad Views keeps the focus adapter without Foveated Super Resolution");
            Require(ConfigurationWriters.Cheeky(ProfilePresets.All[5] with { FoveatedDlss = true }).Split('\n').Any(l => l.Trim() == "Enabled=0"), "A Quad Views profile never writes Enabled=1");
            var stereo = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
            Require(stereo.UsesFoveatedDlss && stereo.UsesCheeky && ProfileValidation.ResolveFeatures(stereo).FoveatedDlss && ConfigurationWriters.Cheeky(stereo).Split('\n').Any(l => l.Trim() == "Enabled=1"), "Stereo keeps it");
            var exe = Make("qv-foveated-only/bin/DCS.exe", "fixture"); var options = Make("qv-foveated-only/options.lua", Lua);
            var runtime = Make("qv-foveated-only/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("qv-foveated-only/runtime.dll", "fixture");
            var plan = new DeploymentPlanner(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release")))
                .Build(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true, QuadFocusAdapter = true }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "qv-foveated-only/managed"));
            Require(plan.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "0" && !plan.Files.Any(f => f.Path.Contains("CheekyFoveatedDLSS", StringComparison.OrdinalIgnoreCase) || f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)), "No Cheeky files for Quad Views + Foveated Super Resolution alone");
        });
        Test("Advanced DLSS 5 tuning reaches the renderer", () =>
        {
            var profile = ProfilePresets.All[5] with { DeveloperOptions = true, NeuralIntensity = .6, NeuralLocalTone = 1.3, NeuralLocalStructure = .8, NeuralSkinStructure = 1.1, NeuralAutomaticMask = true, NeuralUiCorrection = true,
                NeuralColorStrength = 1.2, NeuralTransferStrength = .9, NeuralPaperWhiteScale = 2, NeuralDepth = NeuralDepthMode.Reversed, NeuralMotionScaleX = -1, NeuralMotionScaleY = 1 };
            var ini = ConfigurationWriters.Cheeky(profile);
            foreach (var expected in new[] { "NrIntensity=0.6", "NrLocalToneStrength=1.3", "NrLocalStructureStrength=0.8", "NrSkinStructureStrength=1.1", "NrAutomaticMask=1", "NrUiCorrection=1", "NrColorStrength=1.2", "NrHdrTransferStrength=0.9", "NrPaperWhiteScale=2", "NrDepthConvention=2", "NrMotionScaleXMultiplier=-1", "NrMotionScaleYMultiplier=1" }) Require(ini.Contains(expected), expected);
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(profile)) == profile);
        });
        Test("Neural tuning validates all runtime ranges", () =>
        {
            var p = new VrProfile { NeuralLocalTone=3, NeuralLocalStructure=-1, NeuralSkinStructure=double.NaN, NeuralColorStrength=3, NeuralTransferStrength=-1, NeuralPaperWhiteScale=0, NeuralMotionScaleX=5, NeuralMotionScaleY=-5, NeuralDepth=(NeuralDepthMode)7 };
            Require(ProfileValidation.Validate(p).Count(i => i.Severity == IssueSeverity.Error) == 9);
        });
        Test("Neural ABI compatibility is explicit", () =>
        {
            Require(NativeBinary.SupportsNeuralContract("310,8,0,0") && NativeBinary.SupportsNeuralContract("310.8.0.0") && NativeBinary.SupportsNeuralContract("310,9,16,0"));
            foreach (var version in new string?[] { null, "310.2.1.0", "310.10.0.0", "311.0.0.0", "junk", "310.80.0.0", "310.90.0.0" }) Require(!NativeBinary.SupportsNeuralContract(version));
        });
        Test("Cheeky uses real settings schema", () => { var schema = File.ReadAllText(Path.Combine(workspace, "native/cheeky/source/uevr/settings_fields.inc")); foreach (var key in ConfigurationWriters.Cheeky(new()).Split('\n').Where(l => l.Contains('=')).Select(l => l.Split('=')[0].Trim()).Where(k => k != "SchemaVersion")) Require(schema.Contains(key, StringComparison.Ordinal), key); });
        Test("Cheeky ratios are written inside Cheeky's own range, so it never rewrites them", () =>
        {
            // Stereo DLSS 5 alone still takes Quad Views' periphery value (Foveated Super Resolution has its own, below).
            var ini = ConfigurationWriters.Cheeky(new VrProfile { PeripheralScale = .19, FoveaWidth = .1, FoveaHeight = .37, QuadViews = QuadProvider.None, NeuralRendering = true });
            Require(ini.Contains("PeripheralDlaaScale=0.2") && ini.Contains("Width=0.2") && ini.Contains("Height=0.37") && ini.Contains("NrWidth=0.2"));
            Require(ConfigurationWriters.Cheeky(new VrProfile { NeuralStyle = NeuralStyle.Cinematic }).Contains("NrStyle=2"));
        });
        Test("Foveated Super Resolution writes its own periphery and presets to Cheeky in stereo only", () =>
        {
            static IReadOnlyDictionary<string, string> Ini(VrProfile p) => ConfigurationWriters.Cheeky(p).Split('\n').Select(l => l.Trim()).Where(l => l.Contains('='))
                .ToDictionary(l => l[..l.IndexOf('=')], l => l[(l.IndexOf('=') + 1)..]);
            // A new profile: Cheeky's own defaults (periphery 0.75 of the render resolution, E), DCS's preset in the focus.
            var stereo = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
            Require(stereo.FoveatedDlssPeripheralScale == .75 && stereo.FoveatedDlssCenterPreset == 0 && stereo.FoveatedDlssPeripheryPreset == 5, "defaults");
            var ini = Ini(stereo);
            Require(ini["Enabled"] == "1" && ini["PeripheralDlaaScale"] == "0.75" && ini["CenterPreset"] == "0" && ini["PeripheralDlaaPreset"] == "5", "stereo defaults: " + string.Join(", ", ini));
            // The pilot's choices; Quad Views' periphery value no longer reaches Cheeky here.
            ini = Ini(stereo with { FoveatedDlssPeripheralScale = .5, FoveatedDlssCenterPreset = 12, FoveatedDlssPeripheryPreset = 13, PeripheralScale = .3 });
            Require(ini["PeripheralDlaaScale"] == "0.5" && ini["CenterPreset"] == "12" && ini["PeripheralDlaaPreset"] == "13", "stereo choices: " + string.Join(", ", ini));
            // Off, or with Quad Views (where it is ignored and then cleared): the file is as before, none of its values.
            var chosen = stereo with { FoveatedDlssPeripheralScale = .5, FoveatedDlssCenterPreset = 12, FoveatedDlssPeripheryPreset = 13, PeripheralScale = .3 };
            foreach (var (what, p) in new[] { ("off", chosen with { FoveatedDlss = false, NeuralRendering = true }), ("Quad Views", chosen with { QuadViews = QuadProvider.QuadViewsFoveated }),
                         ("Quad Views + DLSS 5", chosen with { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, QuadFocusAdapter = true, FocusDlssPreset = 11 }) })
            {
                ini = Ini(p);
                Require(!ini.ContainsKey("PeripheralDlaaPreset") && ini["PeripheralDlaaScale"] == "0.3" && ini["CenterPreset"] == (p.UsesQuadFocus ? "11" : "0") && ini["Enabled"] == "0", what + ": " + string.Join(", ", ini));
            }
            var resolved = ProfileValidation.ResolveFeatures(chosen with { QuadViews = QuadProvider.QuadViewsFoveated });
            Require(!resolved.FoveatedDlss && !resolved.UsesFoveatedDlss && !Ini(resolved).ContainsKey("PeripheralDlaaPreset"), "Quad Views clears it");
            // Validation: Cheeky's range and presets; J or "DCS's preset" for the periphery are refused.
            bool Has(VrProfile p, string code) => ProfileValidation.Validate(p).Any(i => i.Code == code && i.Severity == IssueSeverity.Error);
            Require(!Has(stereo, "foveated-sr-periphery") && !Has(stereo, "foveated-sr-center-preset") && !Has(stereo, "foveated-sr-periphery-preset"), "defaults are valid");
            foreach (var v in new[] { .19, 1.01, double.NaN }) Require(Has(stereo with { FoveatedDlssPeripheralScale = v }, "foveated-sr-periphery"), "scale " + v);
            Require(!Has(stereo with { FoveatedDlssPeripheralScale = .2 }, "foveated-sr-periphery") && !Has(stereo with { FoveatedDlssPeripheralScale = 1 }, "foveated-sr-periphery"), "0.2 and 1 are valid");
            foreach (var v in new[] { 0, 5, 11, 12, 13 }) Require(!Has(stereo with { FoveatedDlssCenterPreset = v }, "foveated-sr-center-preset"), "center " + v);
            foreach (var v in new[] { 1, 10, 14 }) Require(Has(stereo with { FoveatedDlssCenterPreset = v }, "foveated-sr-center-preset"), "center " + v);
            foreach (var v in new[] { 5, 11, 12, 13 }) Require(!Has(stereo with { FoveatedDlssPeripheryPreset = v }, "foveated-sr-periphery-preset"), "periphery " + v);
            foreach (var v in new[] { 0, 6, 10 }) Require(Has(stereo with { FoveatedDlssPeripheryPreset = v }, "foveated-sr-periphery-preset"), "periphery " + v);
            // Saved only when changed, so a profile at the defaults stays one 0.7.0-0.7.5 open; a choice round-trips.
            var json = JsonData.Serialize(stereo);
            Require(!json.Contains("foveatedDlssPeripheralScale") && !json.Contains("foveatedDlssCenterPreset") && !json.Contains("foveatedDlssPeripheryPreset"), json);
            var choice = stereo with { FoveatedDlssPeripheralScale = .5, FoveatedDlssCenterPreset = 12, FoveatedDlssPeripheryPreset = 13 };
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(choice)) == choice, "round trip");
        });
        Test("Foveated Super Resolution profiles saved by 0.7.4 load Cheeky's periphery 0.75, not Quad Views' 0.19 (raised to 0.2)", () =>
        {
            // A real 0.7.4 preset (fixtures/profiles-0.7.4, written by that tag's DcsVr.Core) switched to stereo Foveated Super
            // Resolution: it has no key of its own, so it loads the new defaults; Quad Views' value stays as it was for Quad Views.
            var node = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/profiles-0.7.4/presets/Daily.json")))!.AsObject();
            node["foveatedDlss"] = true; node["quadViews"] = "None";
            var loaded = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            Require(loaded.UsesFoveatedDlss && loaded.PeripheralScale == .19 && loaded.FoveatedDlssPeripheralScale == .75 && loaded.FoveatedDlssCenterPreset == 0 && loaded.FoveatedDlssPeripheryPreset == 5, "loaded defaults");
            var ini = ConfigurationWriters.Cheeky(loaded);
            Require(ini.Contains("PeripheralDlaaScale=0.75") && !ini.Contains("PeripheralDlaaScale=0.2") && ini.Contains("PeripheralDlaaPreset=5"), ini);
            // Saved again at the defaults it is still a file 0.7.4 reads (no new key).
            var saved = JsonData.Serialize(loaded);
            Require(new[] { "foveatedDlssPeripheralScale", "foveatedDlssCenterPreset", "foveatedDlssPeripheryPreset" }.All(k => !saved.Contains(k, StringComparison.Ordinal)), "no new key at the defaults");
            // The one-time update (ProfileMigrations.FoveatedSrPeriphery, audit 2026-12-08 F3): Quad Views' default 0.19 keeps the
            // new 0.75; a Peripheral resolution of the pilot's own keeps running, clamped to Cheeky's 0.2-1; with Quad Views on, or
            // Foveated Super Resolution off, nothing changes. A preset (import of a file written before the change) and the draft.
            var before = new DateTime(2026, 12, 1, 0, 0, 0, DateTimeKind.Utc);
            VrProfile Migrated(double scale, string quadViews = "None", bool foveated = true)
            {
                var n = node.DeepClone().AsObject(); n["peripheralScale"] = scale; n["quadViews"] = quadViews; n["foveatedDlss"] = foveated;
                return JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(n.ToJsonString(), before));
            }
            Require(Migrated(.19).FoveatedDlssPeripheralScale == .75, "Quad Views' default: Cheeky's 0.75");
            Require(Migrated(.4) is { FoveatedDlssPeripheralScale: .4, PeripheralScale: .4 }, "the pilot's own value keeps running");
            Require(Migrated(.1).FoveatedDlssPeripheralScale == .2 && Migrated(1).FoveatedDlssPeripheralScale == 1, "clamped to 0.2-1");
            Require(Migrated(.4, "QuadViewsFoveated").FoveatedDlssPeripheralScale == .75 && Migrated(.4, foveated: false).FoveatedDlssPeripheralScale == .75, "Quad Views on or Foveated SR off: 0.75");
            Require(ProfileMigrations.ForImport(node.ToJsonString(), DateTime.UtcNow) == node.ToJsonString(), "a file written after the change is left as it is");
            var draftState = Path.Combine(root, "foveated-sr-migration"); Directory.CreateDirectory(Path.Combine(draftState, "presets"));
            var own = node.DeepClone().AsObject(); own["peripheralScale"] = .3;
            File.WriteAllText(Path.Combine(draftState, "draft.json"), new System.Text.Json.Nodes.JsonObject { ["profile"] = own }.ToJsonString());
            File.WriteAllText(Path.Combine(draftState, "presets", "Quad.json"), JsonData.Serialize(loaded with { QuadViews = QuadProvider.QuadViewsFoveated, PeripheralScale = .3 }));
            Require(ProfileMigrations.Run(draftState).Contains(ProfileMigrations.FoveatedSrPeriphery), "runs once");
            var draftProfile = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(draftState, "draft.json")))!["profile"]!.ToJsonString();
            Require(JsonData.Deserialize<VrProfile>(draftProfile).FoveatedDlssPeripheralScale == .3, "the draft keeps 0.3: " + draftProfile);
            Require(!File.ReadAllText(Path.Combine(draftState, "presets", "Quad.json")).Contains("foveatedDlssPeripheralScale", StringComparison.Ordinal), "a Quad Views preset is left as it is");
            Require(ProfileMigrations.Status(JsonData.Deserialize<VrProfile>(own.ToJsonString()), JsonData.Deserialize<VrProfile>(draftProfile))?.Contains("Foveated Super Resolution keeps your periphery resolution", StringComparison.Ordinal) == true, "the editor's line");
        });
        Test("The DLSS 5 toggle key reaches Cheeky as virtual-key:modifiers and unknown keys are rejected", () =>
        {
            Require(NeuralHotkeys.Environment(NeuralHotkeys.Default) == "123:5" && NeuralHotkeys.Environment("Off") == "0:0");
            Require(NeuralHotkeys.Environment("Ctrl+Alt+Shift+F10") == "121:7");
            Require(new VrProfile().NeuralToggleKey == "Ctrl+Shift+F12");
            Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "Scroll" }).Any(i => i.Code == "neural-hotkey" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(new VrProfile()).All(i => i.Code != "neural-hotkey"));
        });
        Test("Installed NVIDIA DLSS signature checked offline", () =>
        {
            var inv = new WindowsInventory().Capture(); if (inv.DcsExecutable is null) { Skip("no DCS installed on this PC"); return; }
            var v = NativeBinary.Inspect(Path.Combine(Path.GetDirectoryName(inv.DcsExecutable)!, "nvngx_dlss.dll")); Require(v.IsX64); Require(v.TrustedSignature); Require(NativeBinary.IsNvidiaSigner(v.Signer));
        });
        Test("Diagnostics explains DLSS 5 on the focus area from the last session of Cheeky's log", () =>
        {
            const string start = "22:29:05.544 [T16224] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit";
            const string init = "22:29:30.000 [T1] DLSS-NR 310.8 feature-18 runtime initialized";
            const string periphery = "22:30:14.011 [T10000] DCS quad focus: reject handle=0x247330A4030 count=2048 reason=no-proof matches=0 exact=0 copy=0 size_route=output-not-focus-size ngx=(0,0 816x804) resource=0x248068BB780";
            const string detail = "22:30:14.012 [T10000] DCS quad focus: detail handle=0x247330A4030 focusL=(0,0 1520x1480 arr=0 flags=0x7 res=0x1 chain=0x2 size=differ) focusR=(0,0 1520x1480 arr=1 flags=0x7 res=0x1 chain=0x2 size=differ) copy_edges=0 submitted_copies=0";
            const string accepted = "22:30:15.000 [T10000] DCS quad focus: mapped focus accepted handle=0x1 resource=0x2 route=size-bijection output=(0,0 1520x1480) census=focus2/peripheral2/other0";
            var applied = Diagnostics.DiagnoseDlssFocus([start, init, periphery, detail, accepted]);
            // Cheeky's "DLSS-NR 310.8" is its contract, not the file's version: no version unless the deployed file's is known.
            Require(applied.State == "applied" && applied.Accepted == 1 && applied.Rejected == 1 && applied.Version is null && !applied.Summary.Contains("310.8") && applied.Explanation!.Contains("peripheral"), "peripheral rejections are normal");
            var appliedKnown = Diagnostics.DiagnoseDlssFocus([start, init, accepted], "310.9.16.0");
            Require(appliedKnown.Version == "310.9.16.0" && appliedKnown.Summary.Contains("310.9.16.0") && !appliedKnown.Summary.Contains("310.8"), appliedKnown.Summary);
            // An earlier session's acceptance does not count for the last one.
            var notApplied = Diagnostics.DiagnoseDlssFocus([start, accepted, start, init, periphery, detail, periphery]);
            Require(notApplied.State == "not-applied" && notApplied.Reason == "no-proof/output-not-focus-size" && notApplied.Rejected == 2 && notApplied.DlssSize == "816x804" && notApplied.FocusSize == "1520x1480");
            Require(Diagnostics.Explain("no-proof/focus-pair-size-mismatch", null, null).Contains("before 0.7.7") && !Diagnostics.Explain("no-proof/peripheral-equals-focus-size", null, null).Contains("eyes")
                && Diagnostics.Explain("no-proof/handle-census-eyes", null, null) is var eyes && eyes.Contains("one eye") && !eyes.Contains("more images")); // GitHub #78
            Require(notApplied.Explanation!.Contains("816×804") && notApplied.Explanation.Contains("1520×1480"), notApplied.Explanation);
            Require(Diagnostics.DiagnoseDlssFocus([start, init]).State == "no-dlss");
            // Focus images Cheeky's layout check refuses (mip-mapped, array, rectangle outside the swapchain) name the Quad Views setup.
            var invalid = Diagnostics.DiagnoseDlssFocus([start, init, "22:30:14.011 [T10000] DCS quad focus: reject handle=0x247330A4030 count=1 reason=no-proof matches=0 exact=0 copy=0 size_route=layout-invalid ngx=(0,0 1520x1480) resource=0x248068BB780"]);
            Require(invalid.Reason == "no-proof/layout-invalid" && invalid.Explanation == "Another OpenXR layer changed the focus images, so DLSS 5 could not use them. Keep Bundled Quad Views as the only Quad Views layer and turn off layers that change the image.", invalid.Explanation ?? "");
            // The focus area needs a headset that shows DCS, not eye tracking.
            Require(Diagnostics.Explain("snapshot-not-ready", null, null) is var late && late.EndsWith("If it lasts, check that the headset is awake and shows DCS.") && !late.Contains("eye tracking"), "snapshot-not-ready");
            Require(Diagnostics.DiagnoseDlssFocus(["x DCS quad focus: reject handle=0x1 count=1 reason=snapshot-unavailable layer_module=missing abi_compatible=0"]).Reason == "snapshot-unavailable");
            Require(Diagnostics.DiagnoseDlssFocus(Path.Combine(root, "no-dcs-bin")).State == "no-session");
        });
        Test("Diagnostics and Last flight report DLSS 5 stopped by NVIDIA's runtime, with the wrong-runtime hint for 0xBAD00005 (GitHub #56)", () =>
        {
            const string start = "16:00:01.000 [T1] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit";
            const string init = "16:00:30.000 [T1] DLSS-NR 310.8 feature-18 runtime initialized";
            const string accepted = "16:01:40.000 [T9576] DCS quad focus: mapped focus accepted handle=0x1 resource=0x2 route=size-bijection output=(0,0 1520x1480) census=focus2/peripheral2/other0";
            const string failed = "16:01:44.663 [T9576] DLSS-NR feature 18 evaluation failed view=2182437446128 result=0xBAD00005";
            const string stopped = "16:01:44.969 [T9576] DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2182437446128 result=0xBAD00005 deviceRemovedReason=0x00000000; the game's DLSS image is used without DLSS 5";
            var report = Diagnostics.DiagnoseDlssFocus([start, init, accepted, failed, failed, stopped]);
            Require(report.State == "failed" && report.Summary == "DLSS 5 failed: NVIDIA's runtime rejected every frame." && !report.Summary.Contains("Applied"), report.Summary);
            Require(report.Explanation!.Contains("0xBAD00005") && report.Explanation.Contains("The selected file is not the DLSS 5 runtime. Under DLSS 5, select NVIDIA's nvngx_dlssnr.dll") && report.Version is null && report.Evidence[0].Contains("stopped for this session"), report.Explanation);
            // Another result: still failed, without the wrong-runtime hint.
            var other = Diagnostics.DiagnoseDlssFocus([start, init, accepted, stopped.Replace("0xBAD00005", "0xBAD00002")]);
            Require(other.State == "failed" && other.Explanation!.Contains("0xBAD00002") && !other.Explanation.Contains("not the DLSS 5 runtime"), other.Explanation ?? "");
            Require(other.Summary == "DLSS 5 stopped: NVIDIA's runtime kept failing.", other.Summary);
            // A lost device, from the result or from the device-removed reason: the driver, not the runtime file.
            foreach (var lost in new[] { stopped.Replace("30 consecutive", "1 consecutive").Replace("0xBAD00005", "0x887A0005"),
                                         stopped.Replace("30 consecutive", "1 consecutive").Replace("0xBAD00005", "0xBAD00007").Replace("deviceRemovedReason=0x00000000", "deviceRemovedReason=0x887A0006") })
            {
                var gone = Diagnostics.DiagnoseDlssFocus([start, init, accepted, lost]);
                Require(gone.State == "failed" && gone.Summary == "DLSS 5 stopped: the graphics driver stopped responding." && gone.Explanation!.Contains("0x887A000") && !gone.Explanation.Contains("not the DLSS 5 runtime"), gone.Summary + " | " + gone.Explanation);
            }
            // A stop in an earlier session does not count for the last one.
            Require(Diagnostics.DiagnoseDlssFocus([start, stopped, start, init, accepted]).State == "applied");
            // DLSS 5 never started (Last flight says failed for the same lines): the focus views were found all the same.
            foreach (var line in new[] { "22:29:31.000 [T1] DLSS-NR Init_Ext failed result=0xBAD00002", "22:29:31.000 [T1] DLSS-NR feature 18 creation failed result=0xBAD00005" })
            {
                var never = Diagnostics.DiagnoseDlssFocus([start, line, accepted]);
                Require(never is { State: "failed", Reason: "dlss-nr-failed", Accepted: 1 } && !never.Summary.Contains("Applied") && never.Evidence[0] == line, never.State + ": " + never.Summary);
                Require(Diagnostics.DiagnoseDlssFocus([start, line, start, init, accepted]).State == "applied", "an earlier session's failure does not count");
            }
            var flight = LastFlight.ParseCheeky([start, init, failed, stopped], []);
            Require(flight is { State: "failed", Error: { } error } && error.StartsWith("DLSS-NR feature 18 evaluation failed") && error.Contains("The selected file is not the DLSS 5 runtime."), flight.Error ?? "");
            Require(LastFlight.ParseCheeky(["16:00:00.000 [T1] DLSS-NR feature creation failed error=-1160773628"], []).Error is { } plain && !plain.Contains("not the DLSS 5 runtime"), "Other failures keep their own text");
        });
        Test("The DLSS 5 runtime must be DLSS-NR, not another NVIDIA DLSS DLL renamed (GitHub #56)", () =>
        {
            // The version resource's InternalName decides; the marker strings are read only when it is not DLSSNR.
            var scanned = 0;
            Require(NativeBinary.NeuralIdentityProblem("DLSSNR", () => { scanned++; return false; }) is null && scanned == 0, "DLSSNR passes without a scan");
            var sr = NativeBinary.NeuralIdentityProblem("DLSS", () => { scanned++; return false; });
            Require(sr == "This is nvngx_dlss.dll (DLSS Super Resolution) renamed. DLSS 5 needs NVIDIA's DLSS 5 runtime file, nvngx_dlssnr.dll (about 170-270 MB)." && scanned == 1, sr ?? "");
            Require(NativeBinary.NeuralIdentityProblem("DLSSD", () => false)!.Contains("Ray Reconstruction") && NativeBinary.NeuralIdentityProblem("DLSSG", () => false)!.Contains("Frame Generation"));
            Require(NativeBinary.NeuralIdentityProblem(null, () => false)!.StartsWith("This is not NVIDIA's DLSS 5 runtime."));
            // A patched copy whose version resource changed still carries DLSS-NR's own strings.
            Require(NativeBinary.NeuralIdentityProblem("DLSS", () => true) is null, "Marker strings accept a patched copy");
            // Marker scan: both strings needed; in a stream also across block boundaries.
            var both = Encoding.ASCII.GetBytes(new string('x', 37) + "DLSSNR.Color" + new string('y', 50) + "DLSSNR.MVec" + new string('z', 9));
            Require(NativeBinary.HasNeuralMarkers(both) && !NativeBinary.HasNeuralMarkers(Encoding.ASCII.GetBytes("xx DLSSNR.Color yy")) && !NativeBinary.HasNeuralMarkers(Encoding.ASCII.GetBytes("DLSS SR only")));
            foreach (var block in new[] { 1, 5, 16, 40, 45, 64, 1 << 20 })
                Require(NativeBinary.HasNeuralMarkers(new MemoryStream(both), block), "Found with block size " + block);
            Require(!NativeBinary.HasNeuralMarkers(new MemoryStream(Encoding.ASCII.GetBytes("DLSSNR.Colo DLSSNR.MVec")), 4), "A cut marker is not found");
            // Files: a synthetic one with the markers passes, one without is refused (no version resource: the generic message),
            // a DLL with another InternalName too.
            var good = Make("neural-identity/marked/nvngx_dlssnr.dll", "MZ" + new string('.', 3000) + "DLSSNR.Color" + new string('.', 500) + "DLSSNR.MVec");
            var bad = Make("neural-identity/plain/nvngx_dlssnr.dll", "MZ not the runtime");
            Require(NativeBinary.NeuralIdentityProblem(good) is null);
            Require(NativeBinary.NeuralIdentityProblem(bad) is { } refused && refused.Contains("nvngx_dlssnr.dll (about 170-270 MB)"));
            var system = Path.Combine(Environment.SystemDirectory, "kernel32.dll");
            if (File.Exists(system)) Require(NativeBinary.NeuralIdentityProblem(system) is { } k && k.StartsWith("This is not NVIDIA's DLSS 5 runtime."), "kernel32.dll");
            Require(NativeBinary.NeuralIdentityProblem(Path.Combine(root, "neural-identity/missing/nvngx_dlssnr.dll")) is null, "A missing file is left to the other checks");
            // Readiness reports a selected or saved wrong file instead of it failing in flight.
            var issues = ProfileValidation.Validate(new VrProfile { NeuralRendering = true, NeuralRuntimePath = bad });
            Require(issues.Any(i => i.Code == "neural-runtime-identity" && i.Severity == IssueSeverity.Error && i.Message.Contains("DLSS 5 runtime")), string.Join("; ", issues.Select(i => i.Code)));
            Require(!ProfileValidation.Validate(new VrProfile { NeuralRendering = true, NeuralRuntimePath = good }).Any(i => i.Code == "neural-runtime-identity"));
            Require(!ProfileValidation.Validate(new VrProfile { NeuralRendering = false, NeuralRuntimePath = bad }).Any(i => i.Code == "neural-runtime-identity"));
            // Preset load and import skip the file read; a remote path is never opened.
            Require(!ProfileValidation.Validate(new VrProfile { NeuralRendering = true, NeuralRuntimePath = bad }, checkRuntimeIdentity: false).Any(i => i.Code == "neural-runtime-identity"), "checkRuntimeIdentity: false still read the file");
            Require(!ProfileValidation.Validate(new VrProfile { NeuralRendering = true, NeuralRuntimePath = @"\\dcsvr-test-no-such-host\share\nvngx_dlssnr.dll" }).Any(i => i.Code == "neural-runtime-identity"), "a remote runtime path was checked");
            // A saved profile naming the wrong file still opens (preset, import, CLI --profile): the problem is on the Checks list.
            var wrongFile = Path.Combine(root, "neural-identity", "wrong-runtime.json");
            var loader = new ControlService(root, Path.Combine(root, "neural-identity/state"));
            loader.SaveProfile(new VrProfile { NeuralRendering = true, NeuralRuntimePath = bad }, wrongFile);
            var opened = loader.LoadProfile(wrongFile);
            Require(opened.NeuralRuntimePath == bad && ProfileValidation.Validate(opened).Any(i => i.Code == "neural-runtime-identity"), "LoadProfile keeps a profile with the wrong runtime file");
            // The real runtime (when available) is DLSSNR by name.
            if (RealNeuralRuntime() is { } real) Require(NativeBinary.NeuralIdentityProblem(real) is null && System.Diagnostics.FileVersionInfo.GetVersionInfo(real).InternalName == "DLSSNR", real);
        });
        Test("Cheeky's per-process startup logs in TEMP are pruned to the newest ten (blind-spot audit C7)", () =>
        {
            var temp = Path.Combine(root, "cheeky-temp");
            Directory.CreateDirectory(temp);
            for (var i = 0; i < 14; i++) Make($"cheeky-temp/CheekyOpenXR-{1000 + i}-{133000000000000000L + i * 1000}.log", "x");
            Make("cheeky-temp/CheekyOpenXR-startup.log", "not a process log");
            Make("cheeky-temp/CheekyFoveatedDLSS_crash.log", "rolled by Cheeky itself");
            Make("cheeky-temp/other.log", "x");
            using (var held = new FileStream(Path.Combine(temp, "CheekyOpenXR-1000-133000000000000000.log"), FileMode.Open, FileAccess.Read, FileShare.Read))
                Require(CheekyTempLogs.Prune(temp) == 3, "the four oldest go, but one in use stays");
            var left = Directory.EnumerateFiles(temp).Select(Path.GetFileName).ToArray();
            Require(left.Length == 14 && left.Contains("CheekyOpenXR-1000-133000000000000000.log") && left.Contains("CheekyOpenXR-1013-133000000000013000.log") &&
                !left.Contains("CheekyOpenXR-1001-133000000000001000.log") && left.Contains("CheekyOpenXR-startup.log") && left.Contains("CheekyFoveatedDLSS_crash.log") && left.Contains("other.log"), string.Join(",", left));
            Require(CheekyTempLogs.Prune(temp) == 1 && CheekyTempLogs.Prune(Path.Combine(root, "cheeky-temp-missing")) == 0, "once free it goes; a missing folder is no error");
        });
        Test("The occlusion fill of the 0.7.1 development builds is gone: a profile with it (a mode, a bool, frameGenOcclusionFillOverHud) loads without it", () =>
        {
            foreach (var json in new[] { "{\"frameGenOcclusionFill\":true}", "{\"frameGenOcclusionFill\":true,\"frameGenOcclusionFillOverHud\":true}",
                "{\"FrameGenOcclusionFillOverHud\":true,\"FRAMEGENOCCLUSIONFILL\":false}", "{\"frameGenOcclusionFill\":\"Always\"}", "{\"frameGenOcclusionFill\":\"WithSharpHud\",\"frameGenHudGuard\":true,\"developerOptions\":true}" })
            {
                var loaded = JsonData.Deserialize<VrProfile>(json);
                var saved = JsonData.Serialize(loaded);
                // The HUD guard is kept: a developer profile keeps the Fine-tune options (a pilot's loads them off: VrProfile.ForPilots).
                Require(!saved.Contains("OcclusionFill", StringComparison.OrdinalIgnoreCase) && loaded.FrameGenHudGuard == json.Contains("frameGenHudGuard"), json + " -> " + saved);
            }
        });
        Test("Free unused DLSS memory is gone (0.7): an older profile with it loads, and [DLSS] ReleaseIdleSets is never written", () =>
        {
            string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
            var engine = new VrProfile { EngineOptimizations = true };
            var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, EngineOptimizations = true };
            foreach (var json in new[] { "{\"engineOptimizations\":true,\"engineReleaseIdleDlss\":true}", "{\"engineOptimizations\":true,\"engineReleaseIdleDlss\":false,\"usesReleaseIdleDlss\":false}" })
            {
                var loaded = JsonData.Deserialize<VrProfile>(json)!;
                Require(Module(loaded) == Module(engine) && !JsonData.Serialize(loaded).Contains("ReleaseIdle", StringComparison.OrdinalIgnoreCase), "an older profile with the key loads, writes no ReleaseIdleSets and is saved without it");
            }
            foreach (var p in new[] { engine, engine with { Desktop = true }, qv, qv with { PeripheryDlssPreset = PeripheryDlssPreset.E }, qv with { EngineOptimizations = false, DepthBoost = true } })
                Require(!Module(p).Contains("ReleaseIdleSets"), "no ReleaseIdleSets: the module's default (0) applies");
            Require(!Module(engine).Contains("[DLSS]") && Module(qv with { PeripheryDlssPreset = PeripheryDlssPreset.E }).Split('\n').Count(l => l.Trim() == "[DLSS]") == 1, "[DLSS] only with the periphery preset, once");
        });
        Test("Periphery DLSS preset: Off, E, F and M are offered; a saved K loads as E", () =>
        {
            foreach (var (saved, loaded) in new[] { ("Off", PeripheryDlssPreset.Off), ("E", PeripheryDlssPreset.E), ("F", PeripheryDlssPreset.F), ("K", PeripheryDlssPreset.E), ("M", PeripheryDlssPreset.M) })
            {
                var p = JsonData.Deserialize<VrProfile>("{\"quadViews\":\"QuadViewsFoveated\",\"engineOptimizations\":true,\"peripheryDlssPreset\":\"" + saved + "\"}")!;
                Require(p.PeripheryDlssPreset == loaded && (loaded == PeripheryDlssPreset.Off || ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n").Contains("\nPeripheryPreset=" + loaded + "\n")), "periphery preset " + saved + " loads as " + loaded);
            }
        });
        Test("DLSS improvements: one switch, off by default; every part on by default, so turning it on runs them all; off writes no part key", () =>
        {
            string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
            int Sections(string text) => text.Split('\n').Count(l => l.Trim() == "[DLSS]");
            var d = new VrProfile();
            Require(!d.DlssImprovements && d.DlssEdgeRepair && d.DlssLightMotion && d.DlssEdgeRepairEffects && d.DlssEdgeRepairGlass && d.DlssAutoExposure, "defaults: switch off, every part on");
            Require(string.Join(",", DlssParts.All.Where(x => x.Default).Select(x => x.Json)) == "dlssAutoExposure,dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "the descriptor list reads the same defaults");
            var engine = new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia };
            var off = Module(engine);
            Require(!off.Contains("EdgeRepair") && !off.Contains("ForceAutoExposure") && Sections(off) == 0, "switch off, every part on: no part key, no [DLSS]");
            var on = Module(engine with { DlssImprovements = true });
            Require(Sections(on) == 1 && on.Contains("\nEdgeRepair=1") && on.Contains("\nEdgeRepairLightMotion=1") && on.Contains("\nEdgeRepairParticles=25") && on.Contains("\nEdgeRepairGlass=10") && on.Contains("\nForceAutoExposure=1"),
                "switch on: every part in one [DLSS]:\n" + on);
            // The [DLSS] lines exactly, from the descriptor list: comment, key=value; the light motion written 0 without its part.
            var every = Module(engine with { DlssImprovements = true });
            Require(every.Contains("\n[DLSS]\n; DLSS works out the exposure itself (applies at the next mission load).\nForceAutoExposure=1\n"
                + "; Trails behind canopy frames and aircraft: what a nearer object just uncovered, from the current frame (live).\nEdgeRepair=1\n"
                + "; Lights and afterburner flames take the motion of the aircraft they sit on (live).\nEdgeRepairLightMotion=1\n"
                + "; Wing vapour and LERX vortices take the motion of their aircraft (live).\nEdgeRepairParticles=25\n"
                + "; The edges of the cockpit glass move with the cockpit, not with the world outside (live).\nEdgeRepairGlass=10"), "every part, in the list's order:\n" + every);
            // The page's fold: the parts that work in flight first, auto exposure (next mission) last.
            var catalog = System.Text.Json.JsonDocument.Parse(System.Text.Json.JsonSerializer.Serialize(DlssParts.Catalog)).RootElement.EnumerateArray().Select(x => x.GetProperty("json").GetString()).ToArray();
            Require(string.Join(",", catalog) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass,dlssAutoExposure", string.Join(",", catalog));
            var qv = engine with { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, PeripheryDlssPreset = PeripheryDlssPreset.E };
            var both = Module(qv with { DlssImprovements = true, DlssAutoExposure = true });
            Require(Sections(both) == 1 && both.Contains("\nPeripheryPreset=E\n") && both.Contains("\nForceAutoExposure=1") && both.Contains("\nEdgeRepair=1"), "beside the periphery preset: one section");
            Require(!Module(qv).Contains("EdgeRepair") && Sections(Module(qv)) == 1, "the preset alone: no part key");
            // 0.7.4: no Engine Optimizations needed (the module's Perception-only mode runs them), and on a monitor too.
            var noEngine = engine with { EngineOptimizations = false, DlssImprovements = true, DlssAutoExposure = true };
            Require(noEngine.UsesDlssImprovements && noEngine.UsesAnyDlssImprovement && noEngine.EngineModuleRequired && noEngine.UsesEngineModule
                && Module(noEngine).Contains("\nPerceptionOnly=1\n") && Module(noEngine).Contains("\nEdgeRepair=1") && Module(noEngine).Contains("\nForceAutoExposure=1"),
                "without Engine Optimizations: the parts written, the module installed for them in its Perception-only mode");
            var monitor = engine with { Desktop = true, DlssImprovements = true };
            Require(monitor.UsesDlssImprovements && monitor.UsesDlssEdgeRepair && Module(monitor).Contains("\nEdgeRepair=1"), "on a monitor too");
            var monitorOnly = new VrProfile { Desktop = true, DlssImprovements = true };
            Require(monitorOnly.UsesAnyDlssImprovement && monitorOnly.EngineModuleRequired && monitorOnly.UsesEngineModule && Module(monitorOnly).Contains("\nPerceptionOnly=1\n")
                && Module(monitorOnly).Contains("\nEdgeRepair=1") && Module(monitorOnly).Contains("\nEdgeRepairLightMotion=1"),
                "a monitor without Engine Optimizations: the module is installed for DLSS improvements alone");
            Require(!(monitorOnly with { DlssImprovements = false }).UsesEngineModule
                && !(monitorOnly with { DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false, DlssAutoExposure = false }).UsesEngineModule,
                "nothing to run: no module for them (switch off, or on with every part off)");
            Require((engine with { DlssImprovements = true, FrameGen = FrameGeneration.Off }).UsesDlssEdgeRepair, "no frame generation needed (depth source)");
            var none = engine with { DlssImprovements = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false, DlssAutoExposure = false };
            Require(none.UsesDlssImprovements && !none.UsesAnyDlssImprovement && Sections(Module(none)) == 0, "switch on, every part off: nothing written");
            foreach (var name in new[] { "dlssImprovements", "dlssEdgeRepair", "dlssLightMotion", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass", "dlssAutoExposure" })
                Require(LiveSettings.Find(name) is not null, name + " is live");
            // EdgeRepairLowLight=1 (REVIEW_R4 #4): only with Low light only and the edge repair part running; Always writes nothing.
            var lowLight = engine with { DlssImprovements = true };
            Require(lowLight.DlssEdgeRepairLight == DlssRepairLight.LowLight && Module(lowLight).Contains("\nEdgeRepairLowLight=1")
                && !Module(lowLight with { DlssEdgeRepairLight = DlssRepairLight.Always }).Contains("EdgeRepairLowLight")
                && !Module(lowLight with { DlssEdgeRepair = false }).Contains("EdgeRepairLowLight")
                && !Module(engine).Contains("EdgeRepairLowLight") && !Module(lowLight with { DlssImprovements = false }).Contains("EdgeRepairLowLight"),
                "EdgeRepairLowLight=1 only with Low light only while the edge repair part runs");
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.EdgeRepairLowLight", "1", null), "DLSS.EdgeRepairLowLight is a live key");
            foreach (var (key, value) in new[] { ("DLSS.EdgeRepair", "1"), ("DLSS.EdgeRepairLightMotion", "0"), ("DLSS.EdgeRepairParticles", "25"), ("DLSS.EdgeRepairGlass", "10") })
                Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, key, value, null), key + " is a live key");
        });
        Test("DLSS improvements: each part runs on its own, never needing or switching off another", () =>
        {
            string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
            var none = new VrProfile { EngineOptimizations = true, DlssImprovements = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false, DlssAutoExposure = false };
            // Vapour and smoke alone: its key, EdgeRepair not written (the module reads 0) and the light motion written 0.
            var vapour = Module(none with { DlssEdgeRepairEffects = true });
            Require(vapour.Contains("\nEdgeRepairParticles=25") && !vapour.Contains("\nEdgeRepair=") && vapour.Contains("\nEdgeRepairLightMotion=0") && !vapour.Contains("EdgeRepairGlass") && !vapour.Contains("ForceAutoExposure"),
                "vapour alone: EdgeRepairParticles, EdgeRepair off, EdgeRepairLightMotion=0:\n" + vapour);
            var glass = Module(none with { DlssEdgeRepairGlass = true });
            Require(glass.Contains("\nEdgeRepairGlass=10") && !glass.Contains("\nEdgeRepair=") && glass.Contains("\nEdgeRepairLightMotion=0") && !glass.Contains("EdgeRepairParticles"), "glass alone");
            var light = Module(none with { DlssLightMotion = true });
            Require(light.Contains("\nEdgeRepairLightMotion=1") && !light.Contains("\nEdgeRepair=") && !light.Contains("EdgeRepairParticles") && !light.Contains("EdgeRepairGlass"), "light motion alone");
            var edge = Module(none with { DlssEdgeRepair = true });
            Require(edge.Contains("\nEdgeRepair=1") && edge.Contains("\nEdgeRepairLightMotion=0") && !edge.Contains("EdgeRepairParticles") && !edge.Contains("EdgeRepairGlass"), "Canopy frame and aircraft trails alone: the light motion written off");
            var exposure = Module(none with { DlssAutoExposure = true });
            Require(exposure.Contains("\nForceAutoExposure=1") && !exposure.Contains("\nEdgeRepair=") && exposure.Contains("\nEdgeRepairLightMotion=0"), "auto exposure alone");
            // Every part's Uses* is its own switch and the master's, whatever the other parts are.
            var all = none with { DlssEdgeRepair = true, DlssLightMotion = true, DlssEdgeRepairEffects = true, DlssEdgeRepairGlass = true, DlssAutoExposure = true };
            (string Name, Func<VrProfile, VrProfile> Off, Func<VrProfile, bool> Uses)[] parts =
            [
                ("edge", p => p with { DlssEdgeRepair = false }, p => p.UsesDlssEdgeRepair), ("light", p => p with { DlssLightMotion = false }, p => p.UsesDlssLightMotion),
                ("effects", p => p with { DlssEdgeRepairEffects = false }, p => p.UsesDlssEdgeRepairEffects), ("glass", p => p with { DlssEdgeRepairGlass = false }, p => p.UsesDlssEdgeRepairGlass),
                ("exposure", p => p with { DlssAutoExposure = false }, p => p.UsesDlssAutoExposure),
            ];
            foreach (var a in parts)
                foreach (var b in parts.Where(b => b.Name != a.Name))
                    Require(b.Uses(a.Off(all)), $"{b.Name} runs with {a.Name} off");
            Require(parts.All(x => !x.Uses(all with { DlssImprovements = false })), "the switch off: no part runs");
        });
        Test("DLSS improvements: a profile from before the switch keeps what it ran", () =>
        {
            VrProfile Load(string json) => JsonData.Deserialize<VrProfile>(json);
            // Earlier 0.7.4 preview builds: the four switches off by default and written only when on; Effects and Glass ran only with the edge repair.
            var edge = Load("{\"engineOptimizations\":true,\"dlssEdgeRepair\":true}");
            Require(edge.DlssImprovements && edge.DlssEdgeRepair && edge.DlssLightMotion && !edge.DlssEdgeRepairEffects && !edge.DlssEdgeRepairGlass && !edge.DlssAutoExposure, "Canopy frame and aircraft trails alone: the switch on, its light motion on, nothing else");
            var all = Load("{\"engineOptimizations\":true,\"dlssEdgeRepair\":true,\"dlssEdgeRepairEffects\":true,\"dlssEdgeRepairGlass\":true,\"dlssAutoExposure\":true}");
            Require(all.DlssImprovements && all.DlssEdgeRepair && all.DlssLightMotion && all.DlssEdgeRepairEffects && all.DlssEdgeRepairGlass && all.DlssAutoExposure, "all four on: all five parts");
            var exposure = Load("{\"engineOptimizations\":true,\"dlssAutoExposure\":true}");
            Require(exposure.DlssImprovements && exposure.DlssAutoExposure && !exposure.DlssEdgeRepair && !exposure.DlssLightMotion && !exposure.DlssEdgeRepairEffects && !exposure.DlssEdgeRepairGlass, "auto exposure alone: only it");
            var effectsOnly = Load("{\"engineOptimizations\":true,\"dlssEdgeRepairEffects\":true}");
            // Before, vapour ran only with the edge repair: a vapour switch alone ran nothing and stays off after migration.
            Require(effectsOnly.DlssImprovements && !effectsOnly.DlssEdgeRepairEffects && !effectsOnly.DlssEdgeRepair && !effectsOnly.DlssLightMotion, "a part that ran nothing stays off");
            var effectsWithRepair = Load("{\"engineOptimizations\":true,\"dlssEdgeRepair\":true,\"dlssEdgeRepairEffects\":true}");
            Require(effectsWithRepair.DlssImprovements && effectsWithRepair.DlssEdgeRepairEffects && effectsWithRepair.DlssEdgeRepair && effectsWithRepair.DlssLightMotion, "a part that ran keeps its value");
            var nothing = Load("{\"engineOptimizations\":true}");
            Require(!nothing.DlssImprovements && nothing.DlssEdgeRepair && nothing.DlssLightMotion && nothing.DlssEdgeRepairEffects && nothing.DlssEdgeRepairGlass && nothing.DlssAutoExposure, "none on: the new defaults (switch off, every part on)");
            // This version: the switch and every part are written whenever one of them differs from its default, so a saved
            // profile names every part and a later default change never alters it.
            foreach (var p in new VrProfile[] { new() { DlssAutoExposure = false }, new() { DlssEdgeRepairEffects = false }, new() { DlssImprovements = true, DlssEdgeRepair = false, DlssLightMotion = false },
                new() { DlssImprovements = true }, new() { DlssImprovements = true, DlssEdgeRepairGlass = false, DlssEdgeRepairEffects = false, DlssAutoExposure = false }, new() { DlssEdgeRepair = false },
                new() { DlssImprovements = true, DlssAutoExposure = false }, new() { DlssEdgeRepairGlass = false, DlssAutoExposure = false } })
            {
                var saved = JsonData.Serialize(p);
                Require(saved.Contains("\"dlssImprovements\"") && DlssParts.All.All(x => saved.Contains("\"" + x.Json + "\"")) && JsonData.Serialize(Load(saved)) == saved
                    && Load(saved).DlssImprovements == p.DlssImprovements && DlssParts.All.All(x => x.Get(Load(saved)) == x.Get(p)),
                    "round-trips with the switch and every part written: " + saved);
            }
            Require(!DlssParts.All.Select(x => x.Json).Append("dlssImprovements").Any(JsonData.Serialize(new VrProfile()).Contains), "a new profile writes none of them");
            // A preset file and the draft load through the same reader.
            var preset = Make("dlss-migration/presets/old.json", "{\"engineOptimizations\":true,\"dlssEdgeRepair\":true,\"dlssEdgeRepairGlass\":true}");
            var fromFile = Load(File.ReadAllText(preset));
            Require(fromFile.UsesDlssEdgeRepair && fromFile.UsesDlssLightMotion && fromFile.UsesDlssEdgeRepairGlass && !fromFile.UsesDlssEdgeRepairEffects, "a saved preset");
        });
        Test("DLSS improvements: a profile from the 0.7.4 preview builds with the switch keeps exactly the parts it had", () =>
        {
            VrProfile Load(string json) => JsonData.Deserialize<VrProfile>(json);
            string Parts(VrProfile p) => string.Join(",", DlssParts.All.Where(x => x.Get(p)).Select(x => x.Json));
            // Those builds (30ed7cc on) wrote "dlssImprovements" with any change, and a part only when it differed from its default
            // then: every part on but auto exposure. A part not written had that default, whatever a new profile has now.
            Require(string.Join(",", DlssParts.All.Where(x => x.PreviewDefault).Select(x => x.Json)) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "the preview builds' defaults");
            var on = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true}");
            Require(on.UsesDlssImprovements && Parts(on) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "switch on, nothing else written: the four parts on as before, auto exposure off: " + Parts(on));
            var noGlass = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true,\"dlssEdgeRepairGlass\":false}");
            Require(Parts(noGlass) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects", "glass turned off: stays off, vapour stays on");
            var noVapour = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true,\"dlssEdgeRepairEffects\":false,\"dlssAutoExposure\":true}");
            Require(Parts(noVapour) == "dlssAutoExposure,dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairGlass", "vapour off and auto exposure on: kept");
            var switchOff = Load("{\"engineOptimizations\":true,\"dlssImprovements\":false,\"dlssEdgeRepair\":false}");
            Require(!switchOff.DlssImprovements && Parts(switchOff) == "dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "switch off with a part changed: every part as it was");
            var allOff = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true,\"dlssEdgeRepair\":false,\"dlssLightMotion\":false,\"dlssEdgeRepairEffects\":false,\"dlssEdgeRepairGlass\":false}");
            Require(allOff.DlssImprovements && Parts(allOff) == "" && !allOff.UsesAnyDlssImprovement, "every part off: stays off");
            // Saved again by this version, such a profile names every part, so it loads the same from then on.
            foreach (var old in new[] { on, noGlass, noVapour, switchOff, allOff })
            {
                var saved = JsonData.Serialize(old);
                Require(DlssParts.All.All(x => saved.Contains("\"" + x.Json + "\"")) && Parts(Load(saved)) == Parts(old) && Load(saved).DlssImprovements == old.DlssImprovements, "saved again: " + saved);
            }
            // This version's own profile with the switch on and every part at its default: auto exposure (on now, off in the
            // preview builds) is written true, so it is not read as the preview builds' default. The same through the profile
            // JSON the app passes to and from the page (ProfileNode), and with auto exposure turned off.
            const string allParts = "dlssAutoExposure,dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass";
            var switchOn = new VrProfile { EngineOptimizations = true, DlssImprovements = true };
            var fresh = JsonData.Serialize(switchOn);
            Require(fresh.Contains("\"dlssAutoExposure\": true") && DlssParts.All.All(x => fresh.Contains("\"" + x.Json + "\": true")) && Parts(Load(fresh)) == allParts && Load(fresh).UsesDlssAutoExposure,
                "this version's switch-on profile: every part written and loaded on: " + fresh);
            var node = JsonData.ProfileNode(switchOn).ToJsonString();
            Require(Parts(Load(node)) == allParts && Load(node).DlssImprovements, "the page's profile JSON: every part on: " + Parts(Load(node)));
            var exposureOff = switchOn with { DlssAutoExposure = false };
            Require(Parts(Load(JsonData.Serialize(exposureOff))) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass"
                && Parts(Load(JsonData.ProfileNode(exposureOff).ToJsonString())) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "auto exposure turned off: stays off");
            // Auto exposure is on by default again after the 0.7.5 trial (pilot, 2026-12-06), as in 0.7.4. A 0.7.4 profile keeps
            // what it wrote, a 0.7.4 profile at its defaults loads on, and a trial profile that wrote the block with auto exposure
            // off (its default then, or turned off) keeps it off: the file says false, and a value written is never re-read as a
            // default. This version writes auto exposure off as false with every part, so 0.7.4 opens it off too.
            var from074 = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true,\"dlssAutoExposure\":true,\"dlssEdgeRepair\":true,\"dlssLightMotion\":true,\"dlssEdgeRepairEffects\":true,\"dlssEdgeRepairGlass\":true}");
            Require(Parts(from074) == allParts && from074.UsesDlssAutoExposure, "a 0.7.4 profile with the switch on keeps auto exposure on");
            var default074 = Load("{\"engineOptimizations\":true}");
            Require(!default074.DlssImprovements && Parts(default074) == allParts && (default074 with { DlssImprovements = true }).UsesDlssAutoExposure, "a 0.7.4 profile at its defaults: auto exposure on");
            var trialOff = Load("{\"engineOptimizations\":true,\"dlssImprovements\":true,\"dlssAutoExposure\":false,\"dlssEdgeRepair\":true,\"dlssLightMotion\":true,\"dlssEdgeRepairEffects\":true,\"dlssEdgeRepairGlass\":true}");
            Require(trialOff.DlssImprovements && !trialOff.DlssAutoExposure && Parts(trialOff) == "dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass", "a trial profile with auto exposure written false keeps it off");
            var savedOff = JsonData.Serialize(exposureOff);
            Require(savedOff.Contains("\"dlssAutoExposure\": false") && savedOff.Contains("\"dlssImprovements\": true"), "auto exposure off is written false with the switch, which 0.7.4 reads as off: " + savedOff);
            // Every combination of the switch and the five parts round-trips exactly through the file and the page's JSON.
            for (var mask = 0; mask < 64; mask++)
            {
                var p = new VrProfile { DlssImprovements = (mask & 32) != 0 };
                for (var i = 0; i < DlssParts.All.Count; i++) p = DlssParts.All[i].Set(p, (mask & (1 << i)) != 0);
                foreach (var json in new[] { JsonData.Serialize(p), JsonData.ProfileNode(p).ToJsonString() })
                {
                    var back = Load(json);
                    Require(back.DlssImprovements == p.DlssImprovements && Parts(back) == Parts(p), $"round trip {mask}: {Parts(back)} != {Parts(p)}");
                }
            }
            // A preview profile at every default wrote no DLSS key: it loads the new defaults (the switch was off, nothing of it ran).
            var untouched = Load("{\"engineOptimizations\":true}");
            Require(!untouched.DlssImprovements && Parts(untouched) == allParts, "no DLSS key at all: the new defaults");
        });
        Test("DCS's pixel density: [DLSS] DcsPixelDensity in every form of the section, from options.lua, left out when it is 1, unknown or not one", () =>
        {
            // Quad Views gives DCS its images' sizes; DCS's DLSS makes them times this density, and the engine module tells the
            // views apart by DLSS's size (native/dcsqvcull/src/dlss_views.h, AtDensity and UsableDensity: 0.1 to 10, else 1).
            var exe = Make("density/game/bin/DCS.exe", "fixture"); var runtime = Make("density/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("density/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("density/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("density/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("density/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var planner = new DeploymentPlanner(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), PupilShiftDll: Make("density/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer"), EngineDirectory: engine));
            string Module(VrProfile p, string density)
            {
                var options = Make("density/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n" + density + "\t},\n}\n");
                var plan = planner.Build(p, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "density/managed"));
                Require(!(plan.Files.SingleOrDefault(f => f.Path == options)?.LuaChanges ?? []).Any(c => c.Path == "VR.pixel_density"), "DCS's own setting is read, never written");
                return Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content.AsSpan(2));
            }
            string? Density(VrProfile p, string lua) => IniFile.Parse(Module(p, lua)).GetValueOrDefault("DLSS.DcsPixelDensity");
            static string Is(string value) => "\t\t[\"pixel_density\"] = " + value + ",\n";
            var none = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, EngineOptimizations = true, DlssImprovements = false };
            var parts = none with { DlssImprovements = true, DlssEdgeRepair = true };
            var forms = new[] { ("the Periphery DLSS preset", none with { PeripheryDlssPreset = PeripheryDlssPreset.K }), ("the Focus DLSS preset alone", none with { FocusDlssPreset = 11 }), ("DLSS improvements alone", parts),
                ("both presets and DLSS improvements", parts with { PeripheryDlssPreset = PeripheryDlssPreset.K, FocusDlssPreset = 11 }) };
            var saved = System.Globalization.CultureInfo.CurrentCulture;
            try
            {
                foreach (var culture in new[] { "", "it-IT", "ar-SA" })
                {
                    System.Globalization.CultureInfo.CurrentCulture = System.Globalization.CultureInfo.GetCultureInfo(culture);
                    foreach (var (name, p) in forms)
                    {
                        // DCS writes a number; a slider's 0.9 may read 0.89999997615814.
                        foreach (var (raw, value) in new[] { ("0.9", "0.9"), ("1.25", "1.25"), ("\"0.8\"", "0.8"), ("0.89999997615814", "0.9"), ("2", "2"), ("0.1", "0.1"), ("10", "10") })
                            Require(Density(p, Is(raw)) == value, $"{name}, {raw}, culture '{culture}': {Density(p, Is(raw)) ?? "left out"}");
                        foreach (var raw in new[] { Is("1"), Is("1.0"), Is("\"1\""), Is("0.99999999"), "", Is("0"), Is("-1"), Is("0.05"), Is("11"), Is("\"high\""), Is("nil"), Is("{ 0.9 }") })
                            Require(Density(p, raw) is null, $"{name}, {raw.Trim()}: {Density(p, raw)}");
                        // Nothing else in the file depends on it.
                        Require(IniFile.Parse(Module(p, Is("0.9"))).Where(k => k.Key != "DLSS.DcsPixelDensity").SequenceEqual(IniFile.Parse(Module(p, Is("1")))), name + ": the other keys as before");
                    }
                    // No [DLSS] section for it alone.
                    Require(!Module(none, Is("0.9")).Contains("[DLSS]") && Module(none, Is("0.9")) == Module(none, Is("1")), "no DLSS setting: the file as it was");
                }
            }
            finally { System.Globalization.CultureInfo.CurrentCulture = saved; }
        });
        Test("Periphery DLSS preset: [DLSS] and the layer's [DlssPreset] only while it runs, the focus preset fallback, and off every file as before", () =>
        {
            var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, EngineOptimizations = true };
            string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
            string Layer(VrProfile p) => ConfigurationWriters.PupilShift(p).ReplaceLineEndings("\n");
            // Off (the default), and set where it cannot run: the files exactly as without the setting.
            Require(new VrProfile().PeripheryDlssPreset == PeripheryDlssPreset.Off && JsonData.Deserialize<VrProfile>("{\"engineOptimizations\":true}")!.PeripheryDlssPreset == PeripheryDlssPreset.Off, "off by default, also for an older profile");
            var eyeQv = qv with { Gaze = GazeMode.EyeTracked };
            foreach (var p in new[] { qv, eyeQv with { PupilShift = true }, eyeQv with { DepthBoost = true }, eyeQv with { GazeDof = true }, new VrProfile(), qv with { EngineDevMode = true } })
            {
                Require(!p.UsesPeripheryDlssPreset && !Module(p).Contains("[DLSS]") && !Module(p).Contains("IgnoreDriverPreset") && !Layer(p).Contains("DlssPreset") && !Layer(p).Contains("OpenXrEyeGaze"), "off: no new keys");
                foreach (var set in new[] { p with { PeripheryDlssPreset = PeripheryDlssPreset.E, QuadViews = QuadProvider.None }, p with { PeripheryDlssPreset = PeripheryDlssPreset.K, QuadViews = QuadProvider.PimaxNative }, p with { PeripheryDlssPreset = PeripheryDlssPreset.M, Desktop = true } })
                {
                    var plain = set with { PeripheryDlssPreset = PeripheryDlssPreset.Off };
                    Require(!set.UsesPeripheryDlssPreset && Module(set) == Module(plain) && Layer(set) == Layer(plain) && set.UsesPerceptionLayer == plain.UsesPerceptionLayer && set.UsesEngineModule == plain.UsesEngineModule, "set but not running: byte-identical files, nothing more deployed");
                }
            }
            // On: the module's three keys after [Perception]; with them removed, the file as before.
            var on = qv with { PeripheryDlssPreset = PeripheryDlssPreset.E };
            Require(on.UsesPeripheryDlssPreset && on.UsesPerceptionLayer && !on.UsesLayerEyeDistance && on.UsesEngineModule, "it runs, with the layer and the module");
            const string intro = "\n\n; Periphery DLSS preset (applies at the next mission load): its own preset outside the Quad Views focus, the focus\n; keeps its own. The pupil shift layer hides the driver profile's forced preset from DLSS (read-only).\n[DLSS]\n";
            string Block(string periphery, string focus) => intro + "PeripheryPreset=" + periphery + "\nFocusPreset=" + focus + "\nIgnoreDriverPreset=1";
            Require(Module(on).Contains(Block("E", "M") + "\n\n[Dev]\n") && Module(on).Replace(Block("E", "M"), "") == Module(qv), "[DLSS] PeripheryPreset=E FocusPreset=M IgnoreDriverPreset=1, nothing else changed");
            // FocusPreset: the Focus DLSS preset's letter, else M (always written: the driver's preset is hidden from DLSS).
            foreach (var (focus, letter) in new[] { (0, "M"), (5, "E"), (11, "K"), (12, "L"), (13, "M") })
                Require(Module(on with { FocusDlssPreset = focus }).Contains(Block("E", letter)) && ConfigurationWriters.FocusPresetLetter(on with { FocusDlssPreset = focus }) == letter, $"focus preset {focus}: {letter}");
            foreach (var preset in new[] { PeripheryDlssPreset.F, PeripheryDlssPreset.K, PeripheryDlssPreset.M })
                Require(Module(on with { PeripheryDlssPreset = preset }).Contains(Block(preset.ToString(), "M")), "periphery " + preset);
            // The layer: [DlssPreset] IgnoreDriverPreset=1 at the end; alone it needs no eye gaze ([PupilShift] OpenXrEyeGaze=0).
            const string layerBlock = "\n\n; Periphery DLSS preset: the NVIDIA driver profile's forced DLSS preset is hidden from DLSS inside DCS only, so the\n; engine module's per-view presets apply (read-only: nothing in the NVIDIA settings changes). Needs a DCS restart.\n[DlssPreset]\nIgnoreDriverPreset=1";
            const string gazeOff = "\n\n; The layer runs only for the Periphery DLSS preset: no eye gaze.\nOpenXrEyeGaze=0";
            var layerOn = Layer(on);
            Require(layerOn.EndsWith(layerBlock + "\n", StringComparison.Ordinal) && layerOn.Contains("SimulateGazeYDeg=0" + gazeOff + "\n\n; Depth boost") && layerOn.Contains("[PupilShift]\nEnabled=0\n") && layerOn.Contains("[DepthBoost]\nEnabled=0\n"), "layer: [DlssPreset] and no gaze, Pupil shift and Depth boost off");
            Require(layerOn.Replace(layerBlock, "").Replace(gazeOff, "") == Layer(qv), "layer: nothing else changed");
            var withPupil = on with { Gaze = GazeMode.EyeTracked, PupilShift = true };
            Require(Layer(withPupil).Contains(layerBlock) && !Layer(withPupil).Contains("OpenXrEyeGaze") && Layer(withPupil).Replace(layerBlock, "") == Layer(withPupil with { PeripheryDlssPreset = PeripheryDlssPreset.Off }), "with Pupil shift the layer keeps its gaze");
            // Deployment: the layer first (even with Pupil shift and Depth boost off), the module with [DLSS]; off: no layer.
            var exe = Make("periphery/game/bin/DCS.exe", "fixture"); var runtime = Make("periphery/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("periphery/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("periphery/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("periphery/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("periphery/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var planner = new DeploymentPlanner(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), PupilShiftDll: Make("periphery/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer"), EngineDirectory: engine));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = Make("periphery/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n"), PimaxRuntime = runtime };
            var plan = planner.Build(on, inventory, Path.Combine(root, "periphery/managed"));
            var planIni = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
            var planModule = Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content.AsSpan(2)).ReplaceLineEndings("\n");
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';')[0] == "XR_APILAYER_DCSVR_pupil_shift" && planIni.Contains("[DlssPreset]\nIgnoreDriverPreset=1\n") && planModule.Contains(Block("E", "M")), "layer deployed first with the key, module with [DLSS]");
            Require(!(plan.Files.SingleOrDefault(f => f.Path.EndsWith("options.lua"))?.LuaChanges ?? []).Any(c => c.Path.StartsWith("graphics.") || c.Path.StartsWith("VR.custom_IPD")), "DCS's Upscaling and IPD left alone");
            var offPlan = planner.Build(qv, inventory, Path.Combine(root, "periphery/managed-off"));
            Require(!offPlan.Files.Any(f => f.Path.Contains("pupilshift")) && !offPlan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("pupil_shift"), "off: no layer");
            // Validation: what it needs, DCS's DLSS, and a value that is not a preset.
            bool Has(VrProfile p, string code, InventorySnapshot? inv = null) => ProfileValidation.Validate(p, inv).Any(i => i.Code == code);
            Require(!Has(on with { EngineOptimizations = false }, "periphery-preset-needs") && (on with { EngineOptimizations = false }).UsesPeripheryDlssPreset && Has(on with { QuadViews = QuadProvider.PimaxNative }, "periphery-preset-needs") && !Has(on, "periphery-preset-needs") && !Has(on with { Desktop = true }, "periphery-preset-needs"), "needs the bundled Quad Views, not Engine Optimizations");
            {
                // 0.7.4: without Engine Optimizations the module runs it in its Perception-only mode: the same [DLSS] block.
                var noEngine = on with { EngineOptimizations = false };
                Require(noEngine.EngineModuleRequired && noEngine.UsesPerceptionLayer && Module(noEngine).Contains("\nPerceptionOnly=1\n") && Module(noEngine).Contains(Block("E", "M")) && Layer(noEngine).Contains(layerBlock),
                    "without Engine Optimizations: the module (Perception-only) and the layer, with the same keys");
                // The Focus DLSS preset on its own (no Periphery preset): [DLSS] PeripheryPreset=0, the focus letter, the layer's
                // [DlssPreset]; not while Cheeky upscales the focus (its CenterPreset), not on a monitor or with Pimax native.
                var focusOnly = qv with { EngineOptimizations = false, FocusDlssPreset = 11 };
                const string focusIntro = "\n\n; Focus DLSS preset (applies at the next mission load): its own preset inside the Quad Views focus, the periphery\n; keeps DCS's. The pupil shift layer hides the driver profile's forced preset from DLSS (read-only).\n[DLSS]\n";
                const string focusLayer = "\n\n; Focus DLSS preset: the NVIDIA driver profile's forced DLSS preset is hidden from DLSS inside DCS only, so the\n; engine module's per-view presets apply (read-only: nothing in the NVIDIA settings changes). Needs a DCS restart.\n[DlssPreset]\nIgnoreDriverPreset=1";
                Require(focusOnly.UsesFocusDlssPreset && focusOnly.UsesDlssViewPresets && !focusOnly.UsesPeripheryDlssPreset && focusOnly.UsesPerceptionLayer && focusOnly.EngineModuleRequired
                    && Module(focusOnly).Contains(focusIntro + "PeripheryPreset=0\nFocusPreset=K\nIgnoreDriverPreset=1") && Layer(focusOnly).Contains(focusLayer)
                    && Layer(focusOnly).Contains("\n\n; The layer runs only for the Focus DLSS preset: no eye gaze.\nOpenXrEyeGaze=0"), "the Focus DLSS preset alone: its own [DLSS] block and the layer's key");
                foreach (var notHere in new[] { focusOnly with { Desktop = true }, focusOnly with { QuadViews = QuadProvider.PimaxNative }, focusOnly with { QuadViews = QuadProvider.None }, focusOnly with { NeuralRendering = true, QuadFocusAdapter = true }, focusOnly with { FocusDlssPreset = 0 } })
                    Require(!notHere.UsesFocusDlssPreset && !Module(notHere).Contains("FocusPreset=") && !Layer(notHere).Contains("DlssPreset"), "the Focus DLSS preset through the module: not here");
                Require(ProfileValidation.Validate(focusOnly, With("\"TAA\"")).Single(i => i.Code == "periphery-preset-dlss").Message.StartsWith("Focus DLSS preset does nothing now: DLSS is off in DCS.", StringComparison.Ordinal)
                    && !Has(focusOnly, "periphery-preset-dlss", With("\"DLSS\"")), "the Focus DLSS preset alone: warned when DCS does not upscale with DLSS");
            }
            Require(ProfileValidation.Validate(on with { PeripheryDlssPreset = (PeripheryDlssPreset)9 }).Any(i => i.Code == "periphery-preset" && i.Severity == IssueSeverity.Error) && !(on with { PeripheryDlssPreset = (PeripheryDlssPreset)9 }).UsesPeripheryDlssPreset, "not a preset: refused");
            InventorySnapshot With(string? upscaling) => inventory with { DcsSettings = upscaling is null ? new Dictionary<string, string>() : new Dictionary<string, string> { ["graphics.Upscaling"] = upscaling } };
            Require(Has(on, "periphery-preset-dlss", With("\"TAA\"")) && !Has(on, "periphery-preset-dlss", With("\"DLSS\"")) && !Has(on, "periphery-preset-dlss", With(null)), "warned only when DCS's Upscaling is known not to be DLSS");
            // DLAA is DCS's DLSS at full size: presets and improvements work on it. With Upscaling and Anti-aliasing both off they do not
            // (GitHub #87: presets set, DLSS off in DCS, and only the Checks page said so).
            InventorySnapshot Aa(string upscaling, string aa) => inventory with { DcsSettings = new Dictionary<string, string> { ["graphics.Upscaling"] = upscaling, ["graphics.AA"] = aa } };
            Require(!Has(on, "periphery-preset-dlss", Aa("\"OFF\"", "\"DLAA\"")) && Has(on, "periphery-preset-dlss", Aa("\"OFF\"", "\"OFF\"")) && Has(on, "periphery-preset-dlss", Aa("\"FSR\"", "\"TAA\""))
                && !Has(on, "periphery-preset-dlss", Aa("\"DLSS\"", "\"DLAA\"")) && ProfileValidation.DcsUsesDlss(on with { NeuralRendering = true }, Aa("\"OFF\"", "\"OFF\"")) == true, "DLAA counts as DLSS on; off, TAA or FSR do not; DLSS 5 turns it on at launch");
            var reread = Make("periphery/reread/options.lua", "options = {\n\t[\"graphics\"] = {\n\t\t[\"AA\"] = \"DLAA\",\n\t\t[\"Upscaling\"] = \"OFF\",\n\t},\n}\n");
            Require(ProfileValidation.DcsUsesDlss(on, inventory with { DcsSettings = WindowsInventory.ReadDcsSettings(reread) }) == true, "read from options.lua");
            // DLSS improvements: one check for the switch (the same DLSS warning, and Engine Optimizations needed), none per part.
            var fixes = on with { PeripheryDlssPreset = PeripheryDlssPreset.Off, DlssImprovements = true };
            Require(Has(fixes, "dlss-improvements-dlss", With("\"TAA\"")) && !Has(fixes, "dlss-improvements-dlss", With("\"DLSS\"")) && !Has(fixes, "dlss-improvements-dlss", With(null))
                && Has(fixes with { EngineOptimizations = false }, "dlss-improvements-dlss", With("\"TAA\"")) && Has(fixes with { EngineOptimizations = false, Desktop = true }, "dlss-improvements-dlss", With("\"TAA\"")),
                "DLSS improvements: warned only when DCS's Upscaling is known not to be DLSS (with or without Engine Optimizations, in VR or on a monitor)");
            // Without an NVIDIA RTX card DCS's DLSS cannot be turned on: the card is named, not the DCS setting.
            var adapters = GpuInfo.Adapters;
            try
            {
                GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "32.0.1.0")];
                foreach (var (p, code) in new[] { (on, "periphery-preset-dlss"), (fixes, "dlss-improvements-dlss") })
                    Require(ProfileValidation.Validate(p, With("\"FSR\"")).Single(i => i.Code == code) is { Severity: IssueSeverity.Warning } card && card.Message.Contains("needs an NVIDIA RTX graphics card; this PC has AMD Radeon RX 7900 XTX.") && !card.Message.Contains("DLAA"), code + " on a Radeon");
            }
            finally { GpuInfo.Adapters = adapters; }
            var vapourOnly = fixes with { DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairGlass = false, DlssEdgeRepairEffects = true };
            Require(new[] { fixes, fixes with { EngineOptimizations = false }, fixes with { EngineOptimizations = false, Desktop = true }, vapourOnly with { EngineOptimizations = false } }.All(x => x.UsesDlssImprovements
                    && !ProfileValidation.Validate(x).Any(i => i.Code.StartsWith("dlss-improvements") || i.Code is "edge-trails-needs" or "dlss-auto-exposure-needs"))
                && Has(vapourOnly, "dlss-improvements-dlss", With("\"TAA\"")), "DLSS improvements need neither Engine Optimizations nor VR (no 'needs' check any more); no part needs another");
            // GitHub #79: frame generation on DCS's DLSS image without DLSS improvements warns of smearing; not with any part on,
            // without frame generation, on a monitor, or while DCS's Upscaling is not DLSS or unknown.
            var fgPlain = on with { PeripheryDlssPreset = PeripheryDlssPreset.Off, FrameGen = FrameGeneration.Nvidia, DlssImprovements = false };
            Require(Has(fgPlain, "fg-dlss-improvements-off", With("\"DLSS\"")) && Has(fgPlain with { FrameGen = FrameGeneration.FidelityFx }, "fg-dlss-improvements-off", With("\"DLSS\""))
                && !Has(fgPlain with { DlssImprovements = true }, "fg-dlss-improvements-off", With("\"DLSS\"")) && !Has(fgPlain with { DlssImprovements = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairGlass = false, DlssAutoExposure = false }, "fg-dlss-improvements-off", With("\"DLSS\""))
                && !Has(fgPlain with { FrameGen = FrameGeneration.Off }, "fg-dlss-improvements-off", With("\"DLSS\"")) && !Has(fgPlain with { Desktop = true }, "fg-dlss-improvements-off", With("\"DLSS\""))
                && !Has(fgPlain, "fg-dlss-improvements-off", With("\"TAA\"")) && !Has(fgPlain, "fg-dlss-improvements-off", With(null)),
                "frame generation with DCS's DLSS and DLSS improvements off: warned (GitHub #79)");
            Require(ProfileValidation.Validate(fgPlain, With("\"DLSS\"")).Single(i => i.Code == "fg-dlss-improvements-off").Severity == IssueSeverity.Warning, "the #79 check is a warning");
            // The Checks note through the seam: a forced preset, DLSS in use, VR.
            var previous = NvidiaSettings.DlssPresetForDcs;
            try
            {
                NvidiaSettings.DlssPresetForDcs = () => new(13, true, true);
                var note = ProfileValidation.Validate(qv, With("\"DLSS\"")).SingleOrDefault(i => i.Code == "nvidia-dlss-preset");
                Require(note is { Severity: IssueSeverity.Info } && note.Message == "The NVIDIA App forces DLSS preset M for DCS. At Quad Views sizes, K costs about 0.6 ms less; the Periphery DLSS preset can lighten the periphery without changing NVIDIA settings.", note?.Message ?? "no note");
                Require(ProfileValidation.Validate(on, With("\"DLSS\"")).Single(i => i.Code == "nvidia-dlss-preset").Message.EndsWith("the Periphery DLSS preset you turned on lightens the periphery without changing NVIDIA settings.", StringComparison.Ordinal), "with the option on");
                Require(ProfileValidation.Validate(on with { PeripheryDlssPreset = PeripheryDlssPreset.M }, With("\"DLSS\"")).Single(i => i.Code == "nvidia-dlss-preset").Message.EndsWith("sets M in the periphery without changing NVIDIA settings.", StringComparison.Ordinal), "with M: not 'lightens'");
                Require(!Has(qv, "nvidia-dlss-preset", With("\"TAA\"")) && !Has(qv, "nvidia-dlss-preset", With(null)) && !Has(qv with { Desktop = true }, "nvidia-dlss-preset", With("\"DLSS\"")) && !Has(qv, "nvidia-dlss-preset"), "only while DCS uses DLSS in VR");
                Require(Has(qv with { NeuralRendering = true }, "nvidia-dlss-preset", With(null)), "DLSS 5 sets DCS's DLSS itself");
                foreach (var notForced in new DlssPresetSetting?[] { new(DlssPresetSetting.Off, true), new(DlssPresetSetting.Default, false), null })
                {
                    NvidiaSettings.DlssPresetForDcs = () => notForced;
                    Require(!Has(qv, "nvidia-dlss-preset", With("\"DLSS\"")), "no note when nothing is forced: " + notForced);
                }
                NvidiaSettings.DlssPresetForDcs = () => new(11, false);
                Require(ProfileValidation.Validate(qv, With("\"DLSS\"")).Single(i => i.Code == "nvidia-dlss-preset").Message == "The NVIDIA App forces DLSS preset K for DCS; the Periphery DLSS preset can lighten the periphery without changing NVIDIA settings.", "K: no cost sentence");
                Require(new DlssPresetSetting(5, true).Name == "E" && new DlssPresetSetting(DlssPresetSetting.Latest, true) is { Name: "latest", Forced: true } && !new DlssPresetSetting(DlssPresetSetting.Default, true).Forced, "names");
            }
            finally { NvidiaSettings.DlssPresetForDcs = previous; }
        });
        Test("NVIDIA settings: the driver is not read while DCS runs (the read before the launch is kept); without one, only after DCS's first minute", () =>
        {
            var cache = new NvidiaSettings.ReadCache(); var t0 = new DateTime(2026, 12, 7, 10, 0, 0, DateTimeKind.Utc);
            var settings = new NvidiaSettings.DriverSettings(null, new MfaaSetting(true, true), null);
            NvidiaSettings.DriverSettings Read() => settings;
            TimeSpan? age = null;
            // DCS closed: read, then kept 20 s, then read again.
            Require(cache.Get(t0, () => age, Read).Mfaa!.On && cache.Reads == 1, "first read");
            Require(cache.Get(t0.AddSeconds(19), () => age, Read) == settings && cache.Reads == 1, "kept 20 s");
            Require(cache.Get(t0.AddSeconds(21), () => age, Read) == settings && cache.Reads == 2, "read again after 20 s with DCS closed");
            // DCS running (4 s old, then an hour): the read from before the launch answers, the driver is not asked.
            age = TimeSpan.FromSeconds(4);
            Require(cache.Get(t0.AddSeconds(60), () => age, Read) == settings && cache.Reads == 2, "DCS starting: kept value, no read");
            age = TimeSpan.FromHours(1);
            Require(cache.Get(t0.AddHours(1), () => age, Read) == settings && cache.Reads == 2, "in flight: kept value, no read");
            // DCS exited: the next check reads (a change made in flight shows now).
            age = null;
            Require(cache.Get(t0.AddHours(1).AddSeconds(1), () => age, Read) == settings && cache.Reads == 3, "read after DCS exits");
            // The app opened during a flight: nothing read before. A young DCS gets no answer (no warning yet); after a minute, one read.
            var late = new NvidiaSettings.ReadCache();
            age = TimeSpan.FromSeconds(10);
            Require(late.Get(t0, () => age, Read) is { Mfaa: null, Threaded: null, DlssPreset: null } && late.Reads == 0, "young DCS: no read, nothing said");
            age = NvidiaSettings.MinDcsAge;
            Require(late.Get(t0.AddSeconds(50), () => age, Read) == settings && late.Reads == 1, "after the first minute: one read");
            Require(late.Get(t0.AddMinutes(30), () => age, Read) == settings && late.Reads == 1, "then kept for the flight");
        });
        Test("Combined profiles opt into the bounded focus adapter", () =>
        {
            foreach (var p in ProfilePresets.All.Where(p => p.QuadFocusAdapter))
            {
                Require(p.UsesQuadFocus && p.NeuralRendering && p.FrameGen == FrameGeneration.Nvidia);
                var issues = ProfileValidation.Validate(p with { NeuralRuntimePath = "nvngx_dlssnr.dll" });
                Require(!issues.Any(i => i.Severity == IssueSeverity.Error));
            }
        });
        Test("Focus adapter rejects unverified alternative compositors", () => Require(ProfileValidation.Validate(new() { QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true, QuadViewsLayerDirectory = "alternative" }).Any(i => i.Code == "quad-adapter-provider")));
        Test("Focus configuration avoids nested foveation and duplicate peripheral processing", () =>
        {
            var ini = ConfigurationWriters.Cheeky(ProfilePresets.All[5] with { QuadNeuralEdgeFade = false });
            foreach (var field in new[] { "PeripheralDlaa=0", "Width=1", "Height=1", "CenterMode=0", "AutoStereoAlignment=0", "NrFoveated=0", "NrUseSrFoveation=0", "D3D11D3D12Transport=1" }) Require(ini.Split('\n').Any(l => l.Trim() == field), field);
        });
        Test("Periphery DLAA runs only with Foveated SR", () =>
        {
            bool Has(VrProfile p, string field) => ConfigurationWriters.Cheeky(p).Split('\n').Any(l => l.Trim() == field);
            var stereo = ProfilePresets.All[3] with { QuadViews = QuadProvider.None, QuadFocusAdapter = false, FoveatedDlss = false, NeuralRendering = true, NeuralBeforeUpscaling = true };
            Require(!stereo.UsesQuadFocus && !stereo.UsesFoveatedDlss && Has(stereo, "PeripheralDlaa=0"), "Stereo DLSS 5 alone");
            var fsr = stereo with { FoveatedDlss = true };
            Require(fsr.UsesFoveatedDlss && Has(fsr, "PeripheralDlaa=1"), "Foveated SR");
            // Without Foveated SR the focus covers the whole view: a periphery DLAA would cost GPU time and never be seen.
            Require(Has(stereo with { NeuralBeforeUpscaling = false }, "PeripheralDlaa=0") && Has(fsr with { NeuralBeforeUpscaling = false }, "PeripheralDlaa=1"), "Stereo DLSS 5 with NR after upscaling, without and with Foveated SR");
            var focus = ProfilePresets.All[5];
            Require(focus.UsesQuadFocus && Has(focus, "PeripheralDlaa=0") && Has(focus with { NeuralBeforeUpscaling = false }, "PeripheralDlaa=0"), "Quad Views focus");
        });
        Test("DLSS 5 area writes a central feathered NR region only with the focus adapter", () =>
        {
            bool Has(VrProfile p, params string[] fields) { var lines = ConfigurationWriters.Cheeky(p).Split('\n').Select(l => l.Trim()).ToHashSet(); return fields.All(lines.Contains); }
            var focus = ProfilePresets.All[5] with { NeuralBeforeUpscaling = false, NeuralRuntimePath = "nvngx_dlssnr.dll" };
            Require(focus.NeuralFocusArea == 100 && !focus.UsesCentralNeuralArea, "Whole focus area is the default");
            Require(Has(focus with { QuadNeuralEdgeFade = false }, "NrFoveated=0", "NrUseSrFoveation=0", "NrWidth=1", "NrHeight=1", "Enabled=0", "PeripheralDlaa=0"), "Whole focus area keeps whole-view NR");
            // By default the whole-area DLSS 5 fades out with the Quad Views edge band (round or rectangular), capped at 0.45.
            Require(focus.UsesNeuralEdgeFade && Has(focus with { QuadEdgeBlend = 0.1, QuadRoundFocus = true }, "NrFoveated=1", "NrUseSrFoveation=0", "NrWidth=1", "NrHeight=1", "NrRoundness=1", "NrTransitionWidth=0.2", "Enabled=0"), "Edge fade, round");
            Require(Has(focus with { QuadEdgeBlend = 0.3, QuadRoundFocus = false }, "NrFoveated=1", "NrRoundness=0", "NrTransitionWidth=0.45"), "Edge fade, rectangle, capped");
            Require(Has(focus with { QuadEdgeBlend = 0 }, "NrFoveated=0") && !(focus with { QuadEdgeBlend = 0 }).UsesNeuralEdgeFade, "A sharp Quad Views edge keeps whole-view NR");
            foreach (var area in new[] { 90, 80, 70, 50 })
                Require(Has(focus with { NeuralFocusArea = area }, "NrFoveated=1", "NrUseSrFoveation=0", $"NrWidth=0.{area / 10}", $"NrHeight=0.{area / 10}",
                    focus.QuadRoundFocus ? "NrRoundness=1" : "NrRoundness=0", "NrTransitionWidth=0.12", "Enabled=0", "PeripheralDlaa=0", "CenterMode=0", "AutoStereoAlignment=0", "NrProcessingOrder=0"), "Central " + area + "%");
            Require(!(focus with { NeuralRendering = false, NeuralFocusArea = 70 }).UsesCentralNeuralArea, "The area applies only to DLSS 5");
            Require(Has(focus with { FoveatedDlss = true, NeuralFocusArea = 70 }, "Enabled=0", "NrFoveated=1", "NrWidth=0.7"), "Foveated Super Resolution never runs on the focus views");
            var stereo = ProfilePresets.All[3] with { NeuralFocusArea = 50 };
            Require(!stereo.UsesCentralNeuralArea && Has(stereo, "NrFoveated=1", "NrUseSrFoveation=1", "NrWidth=0.57", "NrHeight=0.34"), "Stereo NR coverage is unchanged");
            Require(!ProfileValidation.Validate(focus with { NeuralFocusArea = 70 }).Any(i => i.Code == "neural-area"));
            foreach (var invalidArea in new[] { 0, 60, 101 }) Require(ProfileValidation.Validate(focus with { NeuralFocusArea = invalidArea }).Any(i => i.Code == "neural-area" && i.Severity == IssueSeverity.Error), "Rejects " + invalidArea);
            var saved = focus with { NeuralFocusArea = 70 };
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(saved)) == saved && JsonData.Serialize(saved).Contains("\"neuralFocusArea\": 70"));
            var legacy = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(focus))!.AsObject(); legacy.Remove("neuralFocusArea");
            Require(JsonData.Deserialize<VrProfile>(legacy.ToJsonString()).NeuralFocusArea == 100, "Profiles saved before the option load as whole focus area");
        });
        Test("Focus adapter fails closed when adapted binaries are missing", () =>
        {
            var exe = Make("missing-adapter/bin/DCS.exe", "fixture"); var options = Make("missing-adapter/options.lua", Lua);
            var runtime = Make("missing-adapter/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("missing-adapter/runtime.dll", "fixture");
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true };
            Throws<InvalidDataException>(() => new DeploymentPlanner(new(null, "unused", "unused")).Build(p, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "missing-adapter/managed")));
        });
        foreach (var runtimeKind in new[] { RuntimeKind.Pimax, RuntimeKind.SboysSteamVr })
            Test("Combined focus deployment and restoration " + runtimeKind, () =>
            {
                // Cheeky runs with Quad Views only for DLSS 5, whose signed runtime file is never in the repository.
                if (RealNeuralRuntime() is not { } neuralRuntime) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
                var dir = "combined-" + runtimeKind; var exe = Make(dir + "/bin/DCS.exe", "fixture"); var options = Make(dir + "/options.lua", Lua);
                var runtime = Make(dir + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(dir + "/runtime.dll", "fixture");
                var ofxr = new ComponentCache(Path.Combine(root, dir + "/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
                var upstream = Path.Combine(workspace, ".cache/packages/cheeky");
                var focus = Path.Combine(root, dir + "/focus"); Directory.CreateDirectory(Path.Combine(focus, "CheekyFoveatedDLSS"));
                File.Copy(Path.Combine(upstream, "dxgi.dll"), Path.Combine(focus, "dxgi.dll"));
                foreach (var name in new[] { "CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSSRuntime.dll" }) File.Copy(Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS", name), Path.Combine(focus, "CheekyFoveatedDLSS", name));
                var p = new VrProfile { Runtime = runtimeKind, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true, NeuralRuntimePath = neuralRuntime, FrameGen = FrameGeneration.Nvidia, Gaze = runtimeKind == RuntimeKind.Pimax ? GazeMode.EyeTracked : GazeMode.Fixed };
                var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, SteamVrRuntime = runtime };
                var plan = new DeploymentPlanner(new(ofxr, focus, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), Path.Combine(workspace, "external/quadviews/bin/x64/Release"), DeferredOfxr)).Build(p, inv, Path.Combine(root, dir + "/managed"));
                Require(plan.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "1");
                Require(plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] == "123:6" && plan.LaunchEnvironment["DCSVR_DIAG_OVERLAY"] == "0" && plan.LaunchEnvironment["DCSVR_NR_HOTKEY"] == NeuralHotkeys.Environment(p.NeuralToggleKey));
                Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic");
                // Ultraleap hand tracking installed: below Quad Views (GitHub #20), above OFXR (GitHub #35).
                var handsDll = Make(dir + "/ultraleap/UltraleapHandTracking.dll", "fixture");
                var handsManifest = Make(dir + "/ultraleap/UltraleapHandTracking.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"}}");
                var withHands = new DeploymentPlanner(new(ofxr, focus, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), Path.Combine(workspace, "external/quadviews/bin/x64/Release"), DeferredOfxr))
                    .Build(p, inv with { Layers = [new("LocalMachine", handsManifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", handsDll, true)] }, Path.Combine(root, dir + "/managed-hands"));
                Require(withHands.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", withHands.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
                var runtimeFile = plan.Files.Single(f => f.Path.EndsWith("CheekyFoveatedDLSSRuntime.dll")); Require(Hashing.BytesSha256(runtimeFile.Content) == Hashing.FileSha256(Path.Combine(focus, "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll")));
                var store = new OriginalsStore(Path.Combine(root, dir + "/originals")); store.Apply(plan); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(options) == Lua);
            });
        Test("Cheeky package never extracts the version.dll fallback loader", () =>
        {
            Require(PackageCatalog.Get("cheeky").ExcludedEntries!.Contains("version.dll"));
            var z = Zip("excluded.zip", ("dxgi.dll", "a"), ("version.dll", "b"), ("CheekyFoveatedDLSS/x.dll", "c"));
            var d = Path.Combine(root, "excluded"); ComponentCache.ExtractZip(z, d, ["version.dll"]);
            Require(File.Exists(Path.Combine(d, "dxgi.dll")) && !File.Exists(Path.Combine(d, "version.dll")) && File.Exists(Path.Combine(d, "CheekyFoveatedDLSS/x.dll")));
        });
        Test("The tests' DLSS 5 runtime: the demo folder's file counts only when NVIDIA signed it", () =>
        {
            var junk = Make("neural-candidates/DcsVrDemo/Downloads/nvngx_dlssnr.dll", "MZ not a real runtime"); var other = Make("neural-candidates/own/nvngx_dlssnr.dll", "the pilot's own choice");
            var missing = Path.Combine(root, "neural-candidates/none/nvngx_dlssnr.dll");
            Require(PickNeuralRuntime([(null, false), ("", false), (missing, false), (junk, true), (other, false)]) == other, "An unsigned file in the demo folder is passed over");
            Require(PickNeuralRuntime([(missing, false), (junk, true)]) is null, "Nothing else: no runtime, the tests skip");
            Require(PickNeuralRuntime([(other, false), (junk, true)]) == other && PickNeuralRuntime([(junk, false)]) == junk, "A named file is taken as it is, first come first");
            // A signed x64 DLL that is not NVIDIA's (the .NET runtime's own) is not the runtime either.
            var signedOther = Path.Combine(root, "neural-candidates/signed/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(signedOther)!);
            File.Copy(Path.Combine(System.Runtime.InteropServices.RuntimeEnvironment.GetRuntimeDirectory(), "coreclr.dll"), signedOther, true);
            Require(NativeBinary.Inspect(signedOther) is { IsX64: true, TrustedSignature: true } && PickNeuralRuntime([(signedOther, true)]) is null, "Signed by someone else");
            if (RealNeuralRuntime() is { } real && !NativeBinary.IsModifiedRuntime(NativeBinary.Inspect(real))) Require(PickNeuralRuntime([(real, true), (other, false)]) == real, "NVIDIA's signed runtime passes the check");
        });
        Test("Saved runtime: an invalid or wrongly named file is refused and nothing is saved", () =>
        {
            var service = new ControlService(root, Path.Combine(root, "saved-runtime/invalid/state"));
            var junk = Make("saved-runtime/invalid/source/nvngx_dlssnr.dll", "MZ not a real runtime");
            Throws<InvalidDataException>(() => service.RememberNeuralRuntime(junk));
            // Signed x64 Windows code that is not NVIDIA's runtime.
            var signed = PathPolicy.UnderRoot(root, "saved-runtime/invalid/signed/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(signed)!);
            File.Copy(Path.Combine(Environment.SystemDirectory, "ntdll.dll"), signed);
            Throws<InvalidDataException>(() => service.RememberNeuralRuntime(signed));
            Throws<InvalidDataException>(() => service.RememberNeuralRuntime(Make("saved-runtime/invalid/source/other.dll", "MZ")));
            Require(service.SavedRuntime.Read() is null && !File.Exists(service.SavedRuntime.DllPath), "Nothing saved");
            Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null, "Without a saved copy the path stays empty");
            Require(ProfileValidation.Validate(service.ResolveNeuralRuntime(stereoNeural)).Any(i => i.Code == "neural-runtime" && i.Severity == IssueSeverity.Error), "The file is still asked for");
            Require(!service.ForgetNeuralRuntime(), "Forget without a copy is harmless");
        });
        Test("GitHub #70: the DLSS 5 picker says which file it looks for when the folder has no nvngx_dlssnr.dll, and takes the one next to another file picked", () =>
        {
            void Refused(Action action, Func<InvalidDataException, bool> says) { try { action(); } catch (InvalidDataException e) { Require(says(e), e.Message); return; } throw new Exception("Expected InvalidDataException"); }
            // A DLSS Swapper style folder: only nvngx_dlss.dll.
            var dlss = Make("picker-70/swapper/nvngx_dlss.dll", "MZ super resolution");
            var folder = Path.GetDirectoryName(dlss)!;
            Refused(() => NeuralRuntimeStore.Locate(dlss), e => e.Message.StartsWith("nvngx_dlss.dll is the regular DLSS file", StringComparison.Ordinal) && e.Message.Contains("nvngx_dlssnr.dll") && e.Message.Contains("this folder has none"));
            Refused(() => NeuralRuntimeStore.Locate(folder), e => e.Message.StartsWith("This folder has only nvngx_dlss.dll", StringComparison.Ordinal) && e.Message.Contains("nvngx_dlssnr.dll"));
            var other = Make("picker-70/other/readme.dll", "MZ");
            Refused(() => NeuralRuntimeStore.Locate(other), e => e.Message.StartsWith("readme.dll is not the DLSS 5 file", StringComparison.Ordinal));
            Directory.CreateDirectory(PathPolicy.UnderRoot(root, "picker-70/empty"));
            Refused(() => NeuralRuntimeStore.Locate(PathPolicy.UnderRoot(root, "picker-70/empty")), e => e.Message.StartsWith("No nvngx_dlssnr.dll in this folder", StringComparison.Ordinal));
            // nvngx_dlssnr.dll next to it, or the folder picked: that file, then checked as before (here a fixture, so refused by the checks).
            var nr = Make("picker-70/swapper/nvngx_dlssnr.dll", "MZ not a real runtime");
            Require(NeuralRuntimeStore.Locate(dlss) == nr && NeuralRuntimeStore.Locate(folder) == nr && NeuralRuntimeStore.Locate(nr) == nr, "the DLSS 5 file of that folder");
            var service = new ControlService(root, Path.Combine(root, "picker-70/state"));
            Refused(() => service.RememberNeuralRuntime(dlss), e => !e.Message.Contains("regular DLSS file"));
            Require(service.SavedRuntime.Read() is null, "nothing saved");
        });
        Test("Saved runtime: a selected signed runtime is saved once and used by drafts without their own file", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            var service = new ControlService(root, Path.Combine(root, "saved-runtime/select/state"));
            var saved = service.RememberNeuralRuntime(real);
            Require(saved.Path == Path.Combine(service.StateRoot, "runtimes", "nvngx_dlssnr.dll") && saved.OriginalPath == real && NativeBinary.SupportsNeuralContract(saved.Version), "Recorded");
            Require(Hashing.FileSha256(saved.Path) == saved.Sha256 && saved.Sha256 == Hashing.FileSha256(real) && saved.Bytes == new FileInfo(real).Length, "Exact bytes");
            var record = JsonData.Deserialize<SavedNeuralRuntime>(File.ReadAllText(service.SavedRuntime.InfoPath));
            Require(record.Sha256 == saved.Sha256 && record.Version == saved.Version && record.OriginalPath == real && record.SavedAt == saved.SavedAt && !record.Forgotten, "JSON next to the copy");
            var written = File.GetLastWriteTimeUtc(saved.Path);
            Require(service.RememberNeuralRuntime(real).SavedAt == saved.SavedAt && File.GetLastWriteTimeUtc(saved.Path) == written, "The same file again changes nothing");
            Require(Directory.GetFiles(Path.Combine(service.StateRoot, "runtimes")).Length == 2, "Only the copy and its record, no leftovers");
            // A draft without a runtime path, or with one that no longer exists, uses the saved copy; its own file wins.
            Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath == saved.Path);
            Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRuntimePath = Path.Combine(root, "moved-away/nvngx_dlssnr.dll") }).NeuralRuntimePath == saved.Path, "A missing original falls back to the copy");
            Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRuntimePath = real }).NeuralRuntimePath == real, "An explicit file is kept");
            Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRendering = false }).NeuralRuntimePath is null, "Untouched without DLSS 5");
            Require(!ProfileValidation.Validate(service.ResolveNeuralRuntime(stereoNeural)).Any(i => i.Code == "neural-runtime"), "Validation accepts an empty path with a saved copy");
            Require(service.ForgetNeuralRuntime() == false && service.SavedRuntime.Read() is null && !File.Exists(saved.Path), "Forget deletes the copy when nothing applied uses it");
            Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null, "Forgotten copy no longer used");
        });
        Test("Saved runtime: NVIDIA's runtime changed by a compatibility patch is accepted when selected, never by Detect", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            // The RTX 20/30/40 patches rewrite GPU code inside NVIDIA's file: version and certificate stay, the signature breaks.
            var patched = PathPolicy.UnderRoot(root, "saved-runtime/patched/source/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(patched)!);
            var bytes = File.ReadAllBytes(real); bytes[bytes.Length / 2] ^= 0xFF; File.WriteAllBytes(patched, bytes);
            var inspection = NativeBinary.Inspect(patched);
            Require(!inspection.TrustedSignature && NativeBinary.SupportsNeuralContract(inspection.Version) && NativeBinary.IsModifiedRuntime(inspection), "Fixture: signature broken, version kept");
            Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(bytes)); // The strict check refuses it.
            Require(NativeBinary.VerifyNeuralRuntime(bytes, allowModified: true).Sha256 == Hashing.BytesSha256(bytes), "Accepted for a file the user selected");
            Require(!NativeBinary.IsModifiedRuntime(NativeBinary.Inspect(real)), "The signed original is not modified");
            var (service, inventory, _) = NeuralFixture("patched");
            var saved = service.RememberNeuralRuntime(patched);
            Require(saved.Modified && saved.Sha256 == Hashing.BytesSha256(bytes) && NativeBinary.SupportsNeuralContract(saved.Version), "Saved and recorded as modified");
            Require(JsonData.Deserialize<SavedNeuralRuntime>(File.ReadAllText(service.SavedRuntime.InfoPath)).Modified, "Recorded in the JSON");
            var deployed = service.Preview(stereoNeural, inventory).Files.Single(f => f.Path.EndsWith(@"CheekyFoveatedDLSS\nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase));
            Require(Hashing.BytesSha256(deployed.Content) == saved.Sha256, "Deployed from the saved copy");
            Require(service.Preview(stereoNeural with { NeuralRuntimePath = patched }, inventory).Files.Any(f => f.Path.EndsWith("nvngx_dlssnr.dll")), "Also as the profile's own file");
            Require(!service.RememberNeuralRuntime(real).Modified, "Selecting the signed file again replaces it, not modified");
            // Detect only ever picks validly signed files, even when a patched one sits in the folder it searches.
            var downloads = PathPolicy.UnderRoot(root, "saved-runtime/patched-detect/downloads"); Directory.CreateDirectory(Path.Combine(downloads, "DLSSNR"));
            File.Copy(patched, Path.Combine(downloads, "DLSSNR", "nvngx_dlssnr.dll"));
            var store = new NeuralRuntimeStore(Path.Combine(root, "saved-runtime/patched-detect/state/runtimes"));
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [downloads], ProcessRunning = _ => false, SavedRuntimes = store };
            SetupDetection.Detect(stereoNeural, new(), sources);
            Require(store.Current() is null, "Detect ignored the patched file");
        });
        Test("Saved runtime: deployment copies the hash-checked saved copy; Forget while applied keeps it until restore", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            var (service, inventory, options) = NeuralFixture("deploy");
            var original = File.ReadAllText(options);
            Throws<InvalidDataException>(() => service.Preview(stereoNeural, inventory)); // Nothing selected yet.
            var saved = service.RememberNeuralRuntime(real);
            var plan = service.Preview(stereoNeural, inventory);
            var deployed = plan.Files.Single(f => f.Path.EndsWith(@"CheekyFoveatedDLSS\nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase));
            Require(Hashing.BytesSha256(deployed.Content) == saved.Sha256, "Deployed from the saved copy");
            var profileJson = JsonData.Deserialize<VrProfile>(Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("profile.json")).Content));
            Require(profileJson.NeuralRuntimePath is null, "profile.json keeps the empty path meaning the saved copy");
            var readiness = Readiness.Check(stereoNeural, inventory, service);
            Require(readiness.Checks.Single(c => c.Id == "deployment").State == CheckState.Pass && !readiness.Checks.Any(c => c.Id == "neural-runtime"), "Readiness uses the saved copy");
            service.Apply(plan);
            Require(service.AppliedUsesSavedRuntime());
            Require(service.ForgetNeuralRuntime(), "Kept while the applied profile was installed from it");
            Require(File.Exists(saved.Path) && service.SavedRuntime.Read()!.Forgotten && service.SavedRuntime.Current() is null, "Kept, but not used for new drafts");
            Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null);
            Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == original);
            Require(!File.Exists(saved.Path) && service.SavedRuntime.Read() is null, "Deleted once that profile is restored");
            // A saved copy that changed after it was saved is refused, even with the same length.
            saved = service.RememberNeuralRuntime(real);
            using (var stream = new FileStream(saved.Path, FileMode.Open, FileAccess.ReadWrite)) { stream.Position = stream.Length - 1; var last = stream.ReadByte(); stream.Position = stream.Length - 1; stream.WriteByte((byte)(last ^ 0xFF)); }
            try { service.Preview(stereoNeural, inventory); throw new Exception("A changed saved copy was deployed"); }
            catch (InvalidDataException e) { Require(e.Message.Contains("changed since it was saved"), e.Message); }
            Require(service.RememberNeuralRuntime(real).Sha256 == Hashing.FileSha256(saved.Path), "Selecting the file again repairs the copy");
            Require(service.Preview(stereoNeural, inventory).Files.Any(f => f.Path.EndsWith("nvngx_dlssnr.dll")));
        });
        Test("Saved runtime: Detect saves a found runtime and uses the copy for a profile whose file moved", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            var folder = PathPolicy.UnderRoot(root, "saved-runtime/detect/downloads/DLSSNR"); Directory.CreateDirectory(folder);
            var found = Path.Combine(folder, "nvngx_dlssnr.dll"); File.Copy(real, found);
            var store = new NeuralRuntimeStore(Path.Combine(root, "saved-runtime/detect/state/runtimes"));
            var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [Path.GetDirectoryName(folder)!], ProcessRunning = _ => false, SavedRuntimes = store };
            var first = SetupDetection.Detect(stereoNeural, new(), sources);
            Require(store.Current() is { } copy && copy.OriginalPath == found && first.Profile.NeuralRuntimePath is null, "Found file saved, profile uses the copy");
            // Whichever supported version the runtime at hand is (310.8 or 310.9).
            Require(first.Detected.Single(d => d.Field == "neuralRuntimePath").Value is var shown && shown.StartsWith("Saved copy · version 310", StringComparison.Ordinal) && NativeBinary.SupportsNeuralContract(shown["Saved copy · version ".Length..]), "The saved copy's version is shown");
            File.Delete(found);
            var moved = SetupDetection.Detect(stereoNeural with { NeuralRuntimePath = found }, new(), sources with { NeuralRuntimeFolders = [] });
            Require(moved.Profile.NeuralRuntimePath is null && moved.Detected.Any(d => d.Field == "neuralRuntimePath"), "A profile whose file is gone switches to the copy");
            var again = SetupDetection.Detect(stereoNeural, new(), sources with { NeuralRuntimeFolders = [] });
            Require(again.Profile.NeuralRuntimePath is null && again.Detected.All(d => d.Field != "neuralRuntimePath") && again.Notes.Any(n => n.Contains("saved copy")), "Nothing to change when the copy is already used");
        });
        Test("DLSS 5 focus: a central area is round with a round focus, and the focus preset reaches Cheeky", () =>
        {
            var focus = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralFocusArea = 90, FocusDlssPreset = 11 };
            var ini = ConfigurationWriters.Cheeky(focus);
            Require(focus.UsesCentralNeuralArea && (!focus.QuadRoundFocus || ini.Contains("NrRoundness=1")) && ini.Contains("NrWidth=0.9") && ini.Contains("CenterPreset=11"), ini);
            Require(ConfigurationWriters.Cheeky(focus with { FocusDlssPreset = 0 }).Contains("CenterPreset=0"));
            Require(ProfileValidation.Validate(focus with { FocusDlssPreset = 10 }).Any(i => i.Code == "focus-preset"), "J is not offered");
        });
        Test("DLSS 5 model: Faster leaves Cheeky's file as it was, Original adds NrPreset=1", () =>
        {
            foreach (var p in ProfilePresets.All.Append(new VrProfile()).Append(new VrProfile { NeuralRendering = true }).Append(LiveCheekyDraft()))
            {
                var ini = ConfigurationWriters.Cheeky(p); var original = ConfigurationWriters.Cheeky(p with { NeuralModel = NeuralModel.Original });
                Require(p.NeuralModel == NeuralModel.Faster && !ini.Contains("NrPreset"), p.Id + ": NVIDIA's own default, no key");
                Require(IniFile.Parse(original)["CheekyFoveatedDLSS.NrPreset"] == "1" && original.Split('\n').Where(l => !l.StartsWith("NrPreset=")).SequenceEqual(ini.Split('\n')), p.Id + ": one line more, nothing else changes");
            }
            // Earlier versions refuse a key they do not know: only Original names it.
            var fresh = new VrProfile(); var chosen = fresh with { NeuralModel = NeuralModel.Original };
            Require(!JsonData.Serialize(fresh).Contains("neuralModel") && JsonData.Serialize(chosen).Contains("\"neuralModel\": \"Original\"") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(chosen)) == chosen, "written when changed, read back");
            Require(ControlService.ChangedSettings(fresh, chosen).SequenceEqual(["neuralModel"]) && ControlService.ChangedSettings(chosen, fresh).SequenceEqual(["neuralModel"]), "a change each way");
            Require(ProfileValidation.Validate(fresh with { NeuralModel = (NeuralModel)9 }).Any(i => i.Code == "neural-model") && !ProfileValidation.Validate(chosen).Any(i => i.Code == "neural-model"), "validation");
        });
        Test("DLSS 5 key: with Quad Views and without, only with DLSS 5; without it the key is free for others", () =>
        {
            var quad = ProfileValidation.ResolveFeatures(new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, PupilShift = true, PupilShiftToggleKey = NeuralHotkeys.Default });
            var stereo = ProfileValidation.ResolveFeatures(quad with { QuadViews = QuadProvider.None });
            var off = quad with { NeuralRendering = false };
            Require(quad.UsesNeuralToggleKey && stereo.UsesNeuralToggleKey && !off.UsesNeuralToggleKey, "who has the key");
            Require(ProfileValidation.Validate(quad).Any(i => i.Code == "hotkey-conflict") && !ProfileValidation.Validate(off).Any(i => i.Code == "hotkey-conflict"), "a conflict only where both are used");
        });
        Test("Without Quad Views too DLSS 5 and Foveated Super Resolution, together or alone, run DCS Control's build of Cheeky", () =>
        {
            var f = E2e("stereo-cheeky"); var bin = Path.GetDirectoryName(f.Exe)!;
            ApplyPlan Plan(VrProfile p) => new DeploymentPlanner(new(null, Path.Combine(f.Base, "dist/components/cheeky-focus"), Path.Combine(f.Base, "dist/components/CheekyOpenXRLayer.dll")))
                .Build(p, E2eInventory(f), Path.Combine(f.Base, "managed"));
            string Text(ApplyPlan plan, string file) => Encoding.UTF8.GetString(plan.Files.Single(x => Path.GetFullPath(x.Path) == Path.GetFullPath(Path.Combine(bin, file))).Content);
            string[] files = ["dxgi.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll"];
            // Foveated Super Resolution alone had the release's host and runtime up to 0.8.1, where F8 opened a window that took
            // the mouse, two more keys switched it off unseen, and an ended mission's focus DLSS stayed in video memory. Our
            // build makes the same DLSS calls and pictures for it (DcsStereoParity, native/cheeky). No DLSS 5 key, the same settings.
            var foveated = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true, FrameGen = FrameGeneration.Off }; var alone = Plan(foveated);
            foreach (var file in files) Require(Text(alone, file).Contains("focus", StringComparison.Ordinal), "Foveated Super Resolution alone: DCS Control's build of " + file);
            Require(alone.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "0" && alone.LaunchEnvironment["DCSVR_NR_HOTKEY"] == "0:0" && Text(alone, "CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini") == ConfigurationWriters.Cheeky(foveated), "and its settings");
            if (RealNeuralRuntime() is not { } runtime) { Skip("no nvngx_dlssnr.dll on this PC"); return; }
            var neural = new VrProfile { QuadViews = QuadProvider.None, NeuralRendering = true, NeuralRuntimePath = runtime, FrameGen = FrameGeneration.Off };
            foreach (var (name, profile) in new[] { ("DLSS 5", neural), ("DLSS 5 and Foveated Super Resolution", neural with { FoveatedDlss = true }) })
            {
                var plan = Plan(profile); var ini = IniFile.Parse(Text(plan, "CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini"));
                Require(!profile.UsesQuadFocus && files.All(x => Text(plan, x).Contains("focus", StringComparison.Ordinal)), name + ": DCS Control's build, all three files");
                // The Quad Views part of that build stays off, and the frame stays on DCS's render thread as before.
                Require(plan.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "0" && plan.LaunchEnvironment["DCSVR_NR_HOTKEY"] == NeuralHotkeys.Environment(profile.NeuralToggleKey), name + ": environment");
                Require(ini["CheekyFoveatedDLSS.DcsTransportWorker"] == "0" && ini["CheekyFoveatedDLSS.NrUseSrFoveation"] == "1" && ini["CheekyFoveatedDLSS.NrBrightnessMatch"] == "0", name + ": settings");
            }
        });
        // Up to 0.8.1 these profiles had the release's files, or its host and a corrected runtime.
        void Upgrade(string name, Func<VrProfile> pick) => Test("An 0.8.1 install of " + name + " without Quad Views: the next launch replaces Cheeky's files, and Back to stock DCS brings the pilot's back", () =>
        {
            var neural = RealNeuralRuntime(); var wanted = pick();
            if (wanted.NeuralRendering && neural is null) { Skip("no nvngx_dlssnr.dll on this PC"); return; }
            var f = E2e("stereo-upgrade-" + (wanted.NeuralRendering ? "dlss5" : "foveated")); var bin = Path.GetDirectoryName(f.Exe)!; var own = Path.Combine(bin, "dxgi.dll"); File.WriteAllText(own, "MZ the pilot's own dxgi");
            var baseTree = E2eTree(f, "game", "sg"); var inventory = E2eInventory(f);
            string[] files = ["CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "dxgi.dll"];
            void Ship(string content) { foreach (var file in files) { var path = Path.Combine(f.Base, "dist/components/cheeky-focus", file); File.WriteAllText(path, content + " " + file); AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path)); } }
            bool Installed(string content) => files.All(x => File.ReadAllText(Path.Combine(bin, x)).Contains(content));
            var profile = ProfileValidation.ResolveFeatures(wanted with { Id = "stereo-upgrade", QuadViews = QuadProvider.None, NeuralRuntimePath = wanted.NeuralRendering ? neural : null, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            // The same installed files and record as 0.8.1 left, with its files in today's folder.
            Ship("MZ release 0.8.1");
            Require(f.Service.SyncApplied(profile, inventory).Kind == LaunchSyncKind.Applied && Installed("release 0.8.1"), "installed as 0.8.1 did");
            Ship("MZ this version, own build");
            var updated = f.Service.SyncApplied(null, inventory);
            Require(updated.Kind == LaunchSyncKind.Applied, "the next launch writes them: " + updated.Kind + " " + updated.Message);
            Require(Installed("own build"), "all three files are this version's own build");
            Require(f.Service.SyncApplied(null, inventory).Kind == LaunchSyncKind.Unchanged, "once");
            if (wanted.NeuralRendering)
            {
                // To Foveated Super Resolution alone and back: the same build, with and without NVIDIA's file.
                var foveated = ProfileValidation.ResolveFeatures(profile with { NeuralRendering = false, NeuralRuntimePath = null, FoveatedDlss = true });
                Require(f.Service.SyncApplied(foveated, inventory).Kind == LaunchSyncKind.Applied && Installed("own build") && !File.Exists(Path.Combine(bin, "CheekyFoveatedDLSS/nvngx_dlssnr.dll")), "without DLSS 5");
                Require(f.Service.SyncApplied(profile, inventory).Kind == LaunchSyncKind.Applied && Installed("own build") && File.Exists(Path.Combine(bin, "CheekyFoveatedDLSS/nvngx_dlssnr.dll")), "and back");
            }
            Require(f.Service.RestoreOriginals().Complete, "Back to stock DCS");
            var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree) && File.ReadAllText(own) == "MZ the pilot's own dxgi", "DCS's folders differ: " + E2eDiff(baseTree, after));
        });
        Upgrade("DLSS 5", () => new VrProfile { NeuralRendering = true });
        Upgrade("Foveated Super Resolution", () => new VrProfile { FoveatedDlss = true });
    }
}
