using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Live mode per component: OFXR, Quad Views, Cheeky, the pupil shift layer and the engine module.</summary>
static class LiveComponentTests
{
    // ---- Live mode phase 2: Quad Views' settings.cfg, OFXR's flow keys, Cheeky's DLSS 5 tuning; engine R144 ----------------
    // The applied profile as if an app before 0.6.2 (no app version in its record) had installed it.
    internal static void LiveAsOldInstall(E2eFixture f)
    {
        var path = Path.Combine(f.Service.Originals.Directory, "baseline.json");
        var node = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!;
        Require(node["current"]?["appVersion"]?.GetValue<string>() == ProductInfo.Version, "the record names the app version that applied it");
        node["current"]!.AsObject().Remove("appVersion");
        AtomicFile.WriteText(path, node.ToJsonString(JsonData.Options));
    }

    public static void Register()
    {
        Test("DLSS card Live: the four settings are live with a payload that reads them; an earlier payload makes them wait", () =>
        {
            var f = E2e("dlssfix-live");
            var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
            File.WriteAllBytes(payload, [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("EdgeRepairLightMotion")]); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
            var monitor = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-dlssfix-live", Name = "DLSS live", Desktop = true, EngineOptimizations = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            Require(f.Service.SyncApplied(monitor, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            var journal = f.Service.Originals.ReadCurrent()!;
            string[] dlss = ["dlssImprovements", "dlssAutoExposure", "dlssEdgeRepair", "dlssEdgeRepairLight", "dlssLightMotion", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass"];
            var fields = LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal);
            Require(LiveSettings.DlssFixesInstalled(journal) && dlss.All(fields.Contains), "offered live: " + string.Join(",", fields.Where(x => x.StartsWith("dlss", StringComparison.Ordinal))));
            var oldPayload = Path.Combine(root, "e2e-dlssfix-old", "DcsQvCullPayload.dll"); Directory.CreateDirectory(Path.GetDirectoryName(oldPayload)!); File.WriteAllBytes(oldPayload, [.. PayloadFixture(), .. Encoding.Unicode.GetBytes("EdgeRepairGlass")]);
            var old = journal with { Entries = [.. journal.Entries.Select(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll" ? e with { Path = oldPayload } : e)] };
            var oldFields = LiveSettings.AvailableFields(monitor, old);
            Require(!LiveSettings.DlssFixesInstalled(old) && !dlss.Any(oldFields.Contains), "earlier payload: they wait for the next launch");
        });
        Test("DLSS card Live without Engine Optimizations (0.7.4): live with a payload that runs the DLSS parts in its Perception-only mode, waiting with an earlier one", () =>
        {
            var f = E2e("dlssfix-live-noengine");
            var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
            File.WriteAllBytes(payload, [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("EdgeRepairLightMotion"), .. Encoding.Unicode.GetBytes("toggle_dlss.flag")]); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
            var monitor = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-dlssfix-live-noengine", Name = "DLSS live without the engine", Desktop = true, EngineOptimizations = false, DlssImprovements = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            Require(monitor.UsesEngineModule && f.Service.SyncApplied(monitor, E2eInventory(f)).Kind == LaunchSyncKind.Applied, "applied: the module installed for DLSS improvements alone");
            var journal = f.Service.Originals.ReadCurrent()!;
            string[] dlss = ["dlssImprovements", "dlssAutoExposure", "dlssEdgeRepair", "dlssLightMotion", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass"];
            var fields = LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal);
            // The switch itself waits here: nothing else needs the module, so turned off it is not installed any more.
            Require(!fields.Contains("dlssImprovements") && f.Service.ApplyLive(monitor with { DlssImprovements = false }, E2eInventory(f)).Waiting.Contains("dlssImprovements"), "the module goes with DLSS improvements: waits");
            Require(LiveSettings.AvailableFields(monitor with { BinauralAudio = true }, journal).Contains("dlssImprovements"), "with 3D audio the module stays: live");
            Require(LiveSettings.DlssOutsideEngineInstalled(journal) && dlss.Skip(1).All(fields.Contains) && !fields.Contains("engineBeeps"),
                "offered live without Engine Optimizations, on a monitor; the engine parts still are not: " + string.Join(",", fields.Where(x => x.StartsWith("dlss", StringComparison.Ordinal) || x.StartsWith("engine", StringComparison.Ordinal))));
            // A 0.7.3 payload reads the keys but ticks the DLSS parts only with Engine Optimizations: they wait for the next launch.
            var oldPayload = Path.Combine(root, "e2e-dlssfix-noengine-old", "DcsQvCullPayload.dll"); Directory.CreateDirectory(Path.GetDirectoryName(oldPayload)!); File.WriteAllBytes(oldPayload, [.. PayloadFixture(), .. Encoding.Unicode.GetBytes("EdgeRepairLightMotion")]);
            var old = journal with { Entries = [.. journal.Entries.Select(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll" ? e with { Path = oldPayload } : e)] };
            var oldFields = LiveSettings.AvailableFields(monitor, old);
            Require(LiveSettings.DlssFixesInstalled(old) && !LiveSettings.DlssOutsideEngineInstalled(old) && !dlss.Any(oldFields.Contains), "earlier payload without the engine: they wait");
            Require(dlss.All(LiveSettings.AvailableFields(monitor with { EngineOptimizations = true }, old).Contains), "with Engine Optimizations the earlier payload still takes them live");
        });
        Test("Packed distant trees Live (REVIEW_R10 #7): BillboardPack=272 only to a payload with flat packing; an earlier one gets 16, so its G-buffer trees stay packed", () =>
        {
            // The pure rule: only 272 becomes 16, and only for a payload without the contract.
            const string sample = "[D3D]\nBillboardVbSpread=256\nBillboardPack=272\n";
            Require(IniFile.Parse(LiveSettings.EngineIniForPayload(sample, false))["D3D.BillboardPack"] == "16" && LiveSettings.EngineIniForPayload(sample, true) == sample
                && LiveSettings.EngineIniForPayload(sample.Replace("=272", "=0", StringComparison.Ordinal), false) == sample.Replace("=272", "=0", StringComparison.Ordinal)
                && LiveSettings.EngineIniForPayload(sample.Replace("\n", "\r\n", StringComparison.Ordinal), false).Contains("\r\nBillboardPack=16\r\n", StringComparison.Ordinal), "272 -> 16 for an earlier payload, nothing else");
            var f = E2e("flatpack-live");
            var monitor = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-flatpack-live", Name = "Packed trees live", Desktop = true, EngineOptimizations = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            Require(monitor.UsesBillboardPack && f.Service.SyncApplied(monitor, E2eInventory(f)).Kind == LaunchSyncKind.Applied, "applied with Packed distant trees on");
            var journal = f.Service.Originals.ReadCurrent()!;
            var installed = journal.Entries.Single(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll").Path;
            var engineIni = journal.Entries.Single(e => Path.GetFileName(e.Path) == LiveSettings.EngineFile).Path;
            Require(LiveSettings.FlatPackInstalled(journal) && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engineIni)))["D3D.BillboardPack"] == ConfigurationWriters.BillboardPackOn.ToString(), "the payload of this version: the profile value installed");
            // DCS started with a payload from before flat packing (an earlier app installed it): a live write sends 16.
            // (each write with its own time: the check is cached by size and time)
            void Payload(byte[] bytes, int minute) { File.WriteAllBytes(installed, bytes); File.SetLastWriteTimeUtc(installed, new DateTime(2026, 12, 6, 12, minute, 0, DateTimeKind.Utc)); }
            Payload(PayloadFixtureBeforeFlat(), 1);
            Require(!LiveSettings.FlatPackInstalled(journal), "an earlier payload has no contract");
            var beeps = WhileDcsRuns(f, () => f.Service.ApplyLive(monitor with { EngineBeeps = !monitor.EngineBeeps }, E2eInventory(f)));
            var written = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engineIni)));
            Require(beeps.Applied.Contains("engineBeeps") && beeps.Written.Single().EndsWith(LiveSettings.EngineFile, StringComparison.Ordinal) && written["D3D.BillboardPack"] == "16", "16 to the earlier payload: " + beeps.Message);
            // The contract number counts from 1: a payload with /0 is not one.
            Payload([.. PayloadFixtureBeforeFlat(), .. Encoding.ASCII.GetBytes(LiveSettings.FlatPackMarker + "0")], 2);
            Require(!LiveSettings.FlatPackInstalled(journal), "contract 0 does not count");
            // The payload of this version again: the next live write sends the profile value.
            Payload(PayloadFixture(), 3);
            var back = WhileDcsRuns(f, () => f.Service.ApplyLive(monitor, E2eInventory(f)));
            Require(LiveSettings.FlatPackInstalled(journal) && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engineIni)))["D3D.BillboardPack"] == ConfigurationWriters.BillboardPackOn.ToString(), "profile value again: " + back.Message);
        });
        Test("Live phase 2: the key lists match the components, and the tags follow the install", () =>
        {
            // Quad Views: exactly the eight keys of dcsvr_live.h, in any section; never its sizes, shape, turbo, gaze or debug keys.
            foreach (var key in new[] { "sharpen_focus_view", "smoothen_focus_view_edges", "dcsvr_sharpen_taper", "dcsvr_periphery_sharpen", "dcsvr_temporal", "dcsvr_temporal_tau_ms", "dcsvr_temporal_ramp_deg", "dcsvr_temporal_clip" })
                Require(LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null) && LiveSettings.IsLiveKey(LiveSettings.QuadFile, "." + key, "1", null) && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null, current: false), key);
            foreach (var key in new[] { "focus_view_shape", "turbo_mode", "focus_multiplier", "peripheral_multiplier", "horizontal_focus_section", "force_no_eye_tracking", "dcsvr_far_depth", "dcsvr_temporal_debug", "dcsvr_two_layers", "dcsvr_edge_match" })
                Require(!LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null), key);
            // 0.7 (Quad Views 0026): the eye-tracking filter, Far depth's curve and key; only with a 0.7 install.
            var hpp07 = File.ReadAllText(Path.Combine(workspace, "native/quadviews/dcsvr_live.h"));
            foreach (var key in new[] { "dcsvr_saccade_widening", "dcsvr_saccade_speed", "dcsvr_saccade_lead_ms", "dcsvr_saccade_max_extend", "dcsvr_saccade_hold_ms", "dcsvr_saccade_end_speed", "dcsvr_saccade_tail", "dcsvr_gaze_deadzone", "dcsvr_lost_ease_ms", "dcsvr_far_depth_preset", "dcsvr_far_depth_world_ipd", "dcsvr_far_depth_z0_m", "dcsvr_far_depth_gamma", "dcsvr_far_depth_toggle",
                "dcsvr_temporal_saccade_reset", "dcsvr_gaze_glide_ms", "dcsvr_focus_fade_in", "dcsvr_band_match", "dcsvr_band_match_color",
                "dcsvr_head_focus", "dcsvr_head_yaw_gain", "dcsvr_head_pitch_gain", "dcsvr_head_yaw_deadzone", "dcsvr_head_pitch_deadzone" })
                Require(LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null) && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null, current07: false) && hpp07.Contains('"' + key + '"'), key);
            // The text Quad Views gets has every live key the profile writes.
            var quadKeys = IniFile.Parse(ConfigurationWriters.QuadViews(new VrProfile())).Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.QuadFile, k, "1", null)).Count();
            var quadKeys06 = IniFile.Parse(ConfigurationWriters.QuadViews(new VrProfile())).Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.QuadFile, k, "1", null, current07: false)).Count();
            Require(quadKeys == 24 && quadKeys06 == 8, "Quad Views writes " + quadKeys + " live keys, " + quadKeys06 + " for an older install");
            // OFXR: the NVIDIA flow keys, not the preset (R148: OFXR re-initialises the flow for it, DCS froze for 6.8 s); from 0.7
            // the headset panel's keys; the flow keys only when DCS started with NVIDIA frame generation.
            var ofxr = IniFile.Parse(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }));
            // OFXR 0104/0123: the generated-frame quality keys, with NVIDIA frame generation and an OFXR that reads them.
            string[] fgQualityKeys = ["ofxr.dcs_motion_hud_guard", "ofxr.dcs_motion_mask_band", "ofxr.dcs_motion_sky_occlusion", "ofxr.nvidia_edge_choice"];
            // OFXR 0140/0157 (GitHub #68): the generated-frame mode's two keys, with fgMode.
            Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null)).Order().SequenceEqual(new[] { "ofxr.adaptive_frame_gen", "ofxr.dcs_motion_hud_guard", "ofxr.dcs_motion_mask_band", "ofxr.dcs_motion_sky_occlusion",
                "ofxr.diag_vram", "ofxr.hud_fix", "ofxr.native_frame_gen", "ofxr.nvidia_bidirectional", "ofxr.nvidia_edge_choice", "ofxr.nvidia_input_scale", "ofxr.nvidia_occlusion_aware", "ofxr.triple_frame_gen", "overlay.panel_position", "overlay.position" }));
            Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, current07: false, fgQuality: false, fgMode: false, hudFix: false)).Order().SequenceEqual(new[] { "ofxr.nvidia_bidirectional", "ofxr.nvidia_input_scale", "ofxr.nvidia_occlusion_aware" }));
            Require(fgQualityKeys.All(ofxr.ContainsKey) && fgQualityKeys.All(k => !LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, fgQuality: false) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, nvidiaFlow: false)), "an older OFXR or no NVIDIA flow: they wait");
            Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, nvidiaFlow: false)).Order().SequenceEqual(new[] { "ofxr.diag_vram", "overlay.panel_position", "overlay.position" }));
            Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.smooth_cursor", "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.cursor_follow_mouse", "1", null), "the smooth cursor waits");
            Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.nvidia_preset", "fast", null), "the preset waits");
            Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.backend", "nvidia", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.triple_frame_gen", "1", null, fgMode: false) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.nvidia_preset", "fast", null, current: false));
            // Cheeky: the nineteen keys of dcs_live_keys, each one Cheeky's writer emits (the model only for Original); its start-only keys never.
            var cheeky = IniFile.Parse(ConfigurationWriters.Cheeky(new VrProfile { FoveatedDlss = true, NeuralModel = NeuralModel.Original }));
            var hpp = File.ReadAllText(Path.Combine(workspace, "native/cheeky/source/uevr/dcs_live_reload.hpp"));
            var liveKeys = cheeky.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.NeuralFile, k, "1", null)).ToArray();
            Require(liveKeys.Length == 19 && liveKeys.All(k => hpp.Contains('"' + k[(k.IndexOf('.') + 1)..] + '"')), "Cheeky live keys: " + string.Join(", ", liveKeys));
            foreach (var key in new[] { "Enabled", "D3D11D3D12Transport", "NrFoveated", "NrUseSrFoveation", "NrProcessingOrder", "PeripheralDlaa", "D3D12LowerHook", "NrWidth", "NrHeight", "NrWorkingScale", "Width", "Height", "PeripheralDlaaScale", "CenterMode", "AutoStereoAlignment", "EyeCalibrationContinuous" })
                Require(!LiveSettings.IsLiveKey(LiveSettings.NeuralFile, "CheekyFoveatedDLSS." + key, "1", null), key);
            // Tags: Quad Views, OFXR and Cheeky only for a profile a current app applied; OFXR only with NVIDIA frame generation;
            // Diagnostic hooks only while off; an older install keeps phase 1.
            TransactionJournal Journal(string? version, params string[] files) => new() { Id = "j", ProfileId = "p", AppVersion = version, Entries = [.. files.Select(n => new JournalEntry { Path = Path.Combine(root, "x", n), InstalledSha256 = "0" })] };
            string[] all = [LiveSettings.EngineFile, LiveSettings.QuadFile, LiveSettings.FlowFile, LiveSettings.NeuralFile, "CheekyFoveatedDLSSRuntime.dll"];
            Make("x/CheekyFoveatedDLSSRuntime.dll", "MZ runtime (fixture) " + CheekyReloads());  // DCS Control's own build of Cheeky
            var nvidia = new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated };
            var tags = LiveSettings.AvailableFields(nvidia, Journal(ProductInfo.Version, all));
            Require(new[] { "quadSharpening", "quadEdgeBlend", "peripheryStabilityStrength", "nvidiaFlowScale", "bidirectionalFlow", "neuralIntensity", "neuralStyle", "neuralMotionScaleX", "engineDiagnosticHooks", "engineModelAllocator" }.All(tags.Contains) && !tags.Contains("flowPreset"), string.Join(", ", tags));
            var old = LiveSettings.AvailableFields(nvidia, Journal(null, all));
            Require(old.Contains("engineBeeps") && old.Contains("engineModelAllocator") && !old.Contains("quadSharpening") && !old.Contains("flowPreset") && !old.Contains("neuralIntensity") && !old.Contains("engineDiagnosticHooks"), string.Join(", ", old));
            Require(!LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, Journal(ProductInfo.Version, all)).Contains("nvidiaFlowScale"), "FidelityFX: the flow keys mean nothing");
            // The quality options: only with an OFXR whose DLL has their live contract (0123's marker, DCSC-OFXR-LIVE-FG/2 or a
            // later number). 0.7.0's has not; nor has an OFXR with only 0104's key names (each change armed unused swapchains).
            Require(LiveSettings.FgQualityFields.All(n => LiveSettings.Find(n) is { Kind: LiveSettings.Kind.Flow }) && !LiveSettings.FgQualityFields.Any(tags.Contains), "no OFXR layer in the journal: " + string.Join(", ", tags));
            var newLayer = Path.Combine(root, "fgq-new", LiveSettings.OfxrLayerFile); var oldLayer = Path.Combine(root, "fgq-old", LiveSettings.OfxrLayerFile);
            Directory.CreateDirectory(Path.GetDirectoryName(newLayer)!); Directory.CreateDirectory(Path.GetDirectoryName(oldLayer)!);
            File.WriteAllBytes(newLayer, [.. "MZ"u8, .. "x DCSC-OFXR-LIVE-FG/2\0 y"u8]);
            File.WriteAllBytes(oldLayer, [.. "MZ"u8, .. System.Text.Encoding.Unicode.GetBytes("x nvidia_occlusion_aware y dcs_motion_hud_guard z dcs_motion_sky_occlusion")]);
            Require(LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/2"u8) && LiveSettings.HasLiveContract("a DCSC-OFXR-LIVE-FG/1 b DCSC-OFXR-LIVE-FG/12\0"u8)
                && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/1\0"u8) && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/"u8) && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/x2"u8),
                "the live contract marker: its number from 2 up, every occurrence looked at");
            TransactionJournal WithLayer(string layer) => Journal(ProductInfo.Version, all) with { Entries = [.. Journal(ProductInfo.Version, all).Entries, new JournalEntry { Path = layer, InstalledSha256 = "0" }] };
            var withNew = LiveSettings.AvailableFields(nvidia, WithLayer(newLayer));
            Require(LiveSettings.FgQualityInstalled(WithLayer(newLayer)) && !LiveSettings.FgQualityInstalled(WithLayer(oldLayer)) && LiveSettings.FgQualityFields.All(withNew.Contains)
                && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(nvidia, WithLayer(oldLayer)).Contains) && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, WithLayer(newLayer)).Contains),
                "tagged live with this OFXR and NVIDIA frame generation only");
            // HUD fix: a marker of its own, and never where it cannot work.
            Require(LiveSettings.Find("frameGenHudFix") is { Kind: LiveSettings.Kind.Flow } && !withNew.Contains("frameGenHudFix"), "an OFXR without it");
            var hudLayer = Path.Combine(root, "fgq-hud", LiveSettings.OfxrLayerFile); Directory.CreateDirectory(Path.GetDirectoryName(hudLayer)!);
            File.WriteAllBytes(hudLayer, [.. "MZ"u8, .. "x DCSC-OFXR-LIVE-FG/2\0 DCSC-OFXR-HUD-FIX/1\0"u8]);
            Require(new[] { nvidia, nvidia with { FrameGenFoveated = true }, nvidia with { FrameGenHudSymbology = true } }.All(p => LiveSettings.AvailableFields(p, WithLayer(hudLayer)).Contains("frameGenHudFix"))
                && !LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, WithLayer(hudLayer)).Contains("frameGenHudFix"), "live with an OFXR that has it");
            // 0.7: the eye-tracking refinements, Far depth's strength and key, the headset panel (whenever OFXR runs, FidelityFX
            // too); none of them for an install by an older app, whose Quad Views and OFXR read them at start.
            string[] live07 = ["quadSaccadeLead", "quadSaccadeTail", "quadGazeStabilize", "quadLostGazeEase", "farDepthPreset", "farDepthToggleKey", "showOverlay", "headsetPanelPosition", "diagnosticVram",
                "quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor"];
            Require(LiveSettings.Live07.SetEquals(live07) && live07.All(tags.Contains), string.Join(", ", tags));
            var ffxTags = LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, Journal(ProductInfo.Version, all));
            Require(ffxTags.Contains("showOverlay") && ffxTags.Contains("diagnosticVram") && ffxTags.Contains("headsetPanelPosition"), "FidelityFX: the panel is live");
            var old067 = LiveSettings.AvailableFields(nvidia, Journal("0.6.7", all));
            Require(old067.Contains("quadSharpening") && old067.Contains("nvidiaFlowScale") && !live07.Any(old067.Contains), string.Join(", ", old067));
            var noOfxr = LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.Off }, Journal(ProductInfo.Version, all));
            Require(!noOfxr.Contains("showOverlay") && !noOfxr.Contains("diagnosticVram") && noOfxr.Contains("quadSaccadeLead"), "without OFXR no panel tags");
            Require(!LiveSettings.Current07(Journal("0.6.7")) && LiveSettings.Current07(Journal("0.7.0-preview")) && LiveSettings.Current07(Journal("0.7.0")) && LiveSettings.Current07(Journal(ProductInfo.Version)));
            Require(!LiveSettings.AvailableFields(nvidia with { EngineDiagnosticHooks = true }, Journal(ProductInfo.Version, all)).Contains("engineDiagnosticHooks"), "on at start: off waits");
            Require(!LiveSettings.Current(Journal("0.6.1")) && LiveSettings.Current(Journal("0.6.2-preview")) && LiveSettings.Current(Journal("0.6.2")) && !LiveSettings.Current(Journal("garbage")));
            // Setting values in an INI keeps everything else (Cheeky's own keys, comments, line endings) and adds a missing key.
            var text = "; c\r\n[CheekyFoveatedDLSS]\r\nNrIntensity=0.5 ; x\r\nEyeCalibrationLearnedYaw=0.1\r\n";
            var set = IniFile.SetValues(text, new Dictionary<string, string> { ["CheekyFoveatedDLSS.NrIntensity"] = "0.42", ["CheekyFoveatedDLSS.NrStyle"] = "2" });
            Require(set == "; c\r\n[CheekyFoveatedDLSS]\r\nNrIntensity=0.42\r\nEyeCalibrationLearnedYaw=0.1\r\nNrStyle=2\r\n", set);
            Require(IniFile.Encode("a", [0xFF, 0xFE]) is [0xFF, 0xFE, (byte)'a', 0] && IniFile.Encode("a", [(byte)'x']) is [(byte)'a']);
        });
        Test("Head angle is live only with a supporting Quest 3 layer; sharpening stays live on older flights", () =>
        {
            var draft = LiveDraft() with { Runtime = RuntimeKind.VirtualDesktop, Gaze = GazeMode.Fixed, DepthBoost = false };
            foreach (var older in new[] { false, true })
            {
                var f = E2e(older ? "head-old" : "head-current");
                var inventory = E2eInventory(f) with { VirtualDesktopRuntime = f.SteamVr };
                f.Service.SyncApplied(draft, inventory);
                var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
                if (older)
                {
                    var layer = LiveEntry(f, "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll").Path;
                    var lines = File.ReadAllLines(settings).Where(line => !line.StartsWith("dcsvr_head_", StringComparison.Ordinal) && !line.StartsWith("dcsvr_shared_sharpening", StringComparison.Ordinal));
                    f.Service.Originals.UpdateInstalled([(layer, "previous layer"u8.ToArray()), (settings, System.Text.Encoding.UTF8.GetBytes(string.Join("\n", lines)))]);
                }
                var result = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadHeadFocus = true, QuadSharpening = .45 }, inventory));
                var values = IniFile.Parse(File.ReadAllText(settings));
                Require(values["exe:DCS.sharpen_focus_view"] == "0.45" && result.Waiting.Contains("quadHeadFocus") == older
                    && values.GetValueOrDefault("exe:DCS.dcsvr_head_focus") == (older ? null : "1"), result.Message);
            }
        });
        Test("Head angle alone can switch off and back on with the installed hook", () =>
        {
            var f = E2e("head-only");
            var inventory = E2eInventory(f) with { VirtualDesktopRuntime = f.SteamVr };
            var on = new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated,
                Gaze = GazeMode.Fixed, QuadHeadFocus = true, FoveaSource = FoveaSource.Profile, EngineOptimizations = false, EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false };
            var off = on with { QuadHeadFocus = false };
            Require(!off.UsesEngineModule, "Only Head angle needs the hook");
            f.Service.SyncApplied(off, inventory);
            var module = Path.Combine(f.Service.DistributionRoot, "components", "dcsqvcull");
            Directory.Move(module, module + ".offline");
            var pending = WhileDcsRuns(f, () => f.Service.ApplyLive(on with { QuadSharpening = .45 }, inventory));
            Directory.Move(module + ".offline", module);
            Require(pending.Waiting.SequenceEqual(["quadHeadFocus"]) && pending.Applied.Contains("quadSharpening"), pending.Message);
            f.Service.SyncApplied(on, inventory);
            var path = LiveEntry(f, LiveSettings.QuadFile).Path;
            foreach (var draft in new[] { off, on })
            {
                var result = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
                var written = IniFile.Parse(File.ReadAllText(path))["exe:DCS.dcsvr_head_focus"];
                Require(written == (draft.QuadHeadFocus ? "1" : "0") && result.Waiting.Count == 0, written + ": " + result.Message);
            }
        });
        Test("Live phase 2: Quad Views' sharpening and periphery stability are written live; its sizes and shape wait", () =>
        {
            var f = E2e("live-quad"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            f.Service.SyncApplied(draft, inventory);
            var settings = LiveEntry(f, LiveSettings.QuadFile).Path; var before = E2eTree(f, "game", "sg", "state/managed");
            var edited = draft with { QuadSharpening = 0.45, QuadPeripheryContrast = 0.1, QuadSharpenTaper = !draft.QuadSharpenTaper, PeripheryStability = true, PeripheryStabilityStrength = 0.75, QuadEdgeBlend = 0.15 };
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
            Require(result.Written.SequenceEqual([settings]) && result.Waiting.Count == 0
                && result.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "peripheryStability", "peripheryStabilityStrength", "quadEdgeBlend", "quadPeripheryContrast", "quadSharpenTaper", "quadSharpening" }), result.Message);
            var after = E2eTree(f, "game", "sg", "state/managed");
            Require(before.Keys.Union(after.Keys).Where(k => before.GetValueOrDefault(k) != after.GetValueOrDefault(k)).Select(Path.GetFileName).SequenceEqual([LiveSettings.QuadFile]), E2eDiff(before, after));
            var values = IniFile.Parse(File.ReadAllText(settings));
            Require(values["exe:DCS.sharpen_focus_view"] == "0.45" && values["exe:DCS.dcsvr_temporal"] == "1" && values["exe:DCS.dcsvr_temporal_tau_ms"] == "60" && values["exe:DCS.smoothen_focus_view_edges"] == "0.15", "new values");
            Require(LiveEntry(f, LiveSettings.QuadFile).InstalledSha256 == Hashing.FileSha256(settings), "recorded");
            // Sizes, the round shape and turbo are read at start: the whole file waits.
            foreach (var wait in new[] { edited with { FoveaWidth = draft.FoveaWidth - 0.05 }, edited with { QuadRoundFocus = !draft.QuadRoundFocus }, edited with { QuadTurbo = !draft.QuadTurbo } })
            {
                var r = WhileDcsRuns(f, () => f.Service.ApplyLive(wait with { QuadSharpening = 0.4 }, inventory));
                Require(r.Written.Count == 0 && r.Waiting.Contains("quadSharpening") && IniFile.Parse(File.ReadAllText(settings))["exe:DCS.sharpen_focus_view"] == "0.45", r.Message);
            }
            // Launch DCS afterwards applies the draft; then nothing is left to do.
            Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Applied && f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged);
        });
        Test("Live phase 2: an install by an app before 0.6.2 keeps Quad Views, OFXR and Cheeky for the next launch", () =>
        {
            var f = E2e("live-old"); var draft = LiveDraft() with { EngineModelAllocator = false }; var inventory = E2eInventory(f);
            f.Service.SyncApplied(draft, inventory);
            LiveAsOldInstall(f);
            var settings = LiveEntry(f, LiveSettings.QuadFile); var engine = LiveEntry(f, LiveSettings.EngineFile);
            var quad = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadSharpening = 0.45, ColorFixSaturation = 1.3 }, inventory));
            Require(quad.Applied.SequenceEqual(["colorFixSaturation"]) && quad.Waiting.SequenceEqual(["quadSharpening"]) && quad.Written.SequenceEqual([engine.Path]) && Hashing.FileSha256(settings.Path) == settings.InstalledSha256, quad.Message);
            // The older engine module: the allocator does not switch on live, Diagnostics waits.
            var model = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineModelAllocator = true, ColorFixSaturation = 1.3 }, inventory));
            Require(model.Waiting.Contains("engineModelAllocator") && model.Written.Count == 0, model.Message);
            var hooks = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = true, ColorFixSaturation = 1.3 }, inventory));
            Require(hooks.Waiting.Contains("engineDiagnosticHooks") && hooks.Written.Count == 0, hooks.Message);
            Require(!LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, f.Service.ReadAppliedProfile()!.Journal).Contains("quadSharpening"), "no tag");
        });
        Test("Live phase 2: engine R144 switches the Model allocator on live and Diagnostic hooks on (not off)", () =>
        {
            var f = E2e("live-r144"); var draft = LiveDraft() with { EngineModelAllocator = false }; var inventory = E2eInventory(f);
            f.Service.SyncApplied(draft, inventory);
            var engine = LiveEntry(f, LiveSettings.EngineFile).Path;
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineModelAllocator = true, EngineDiagnosticHooks = true }, inventory));
            Require(on.Written.SequenceEqual([engine]) && on.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }), on.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)));
            Require(ini["Model.AllocSlabs"] == "1" && ini["General.Diagnostics"] == "1", "written");
            // Hooks once in stay until DCS restarts: back off, the engine file waits whole (the allocator with it).
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(off.Written.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine))) is { } kept && kept["General.Diagnostics"] == "1" && kept["Model.AllocSlabs"] == "1", off.Message);
            // The draft is profile.json again, but neither is in effect: both wait (R148 step 16 listed none).
            Require(off.Applied.Count == 0 && off.Waiting.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }), off.Message);
            var allocatorOff = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = true }, inventory));
            Require(allocatorOff.Written.SequenceEqual([engine]) && allocatorOff.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }) && allocatorOff.Waiting.Count == 0
                && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)))["Model.AllocSlabs"] == "0", allocatorOff.Message);
        });
        Test("Live: Leave out tiny terrain triangles goes off live and back on; turned on first in flight it waits and holds nothing back", () =>
        {
            var f = E2e("live-cull"); var draft = LiveDraft() with { EngineComputeCull = true }; var inventory = E2eInventory(f);
            string? Cull() => IniFile.Parse(IniFile.Decode(File.ReadAllBytes(LiveEntry(f, LiveSettings.EngineFile).Path))).GetValueOrDefault("D3D.ComputeCull");
            f.Service.SyncApplied(draft, inventory);
            Require(draft.UsesComputeCull && Cull() == "2", "started with it");
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineComputeCull = false }, inventory));
            Require(off.Applied.SequenceEqual(["engineComputeCull"]) && off.Waiting.Count == 0 && Cull() is null, off.Message);
            WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(Cull() == "2", "back on");
            // DCS started without it (State filter off): State filter goes on live, the triangles wait for the next launch.
            f.Service.SyncApplied(draft with { EngineStateFilter = false }, inventory);
            Require(Cull() is null, "not without State filter");
            var filter = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(filter.Applied.SequenceEqual(["engineStateFilter"]) && filter.Waiting.Count == 0 && Cull() == "0", filter.Message);
            f.Service.SyncApplied(draft with { EngineComputeCull = false }, inventory);
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineBeeps = !draft.EngineBeeps }, inventory));
            Require(on.Applied.SequenceEqual(["engineBeeps"]) && on.Waiting.SequenceEqual(["engineComputeCull"]) && Cull() == "0", on.Message);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && Cull() == "2", "the next launch has it");
        });
        Test("Live phase 2: OFXR's NVIDIA flow is written live only when DCS started with NVIDIA frame generation", () =>
        {
            var f = E2e("live-ofxr"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
            var preset = draft.FlowPreset.ToString().ToLowerInvariant();
            Require(draft.FlowPreset == NvidiaFlowPreset.Medium && !draft.BidirectionalFlow && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_occlusion_aware"] == "1", "the default flow: occlusion on");
            // R148: a preset change re-initialised OFXR's flow (5.5 s) and froze DCS for 6.8 s: it waits for the next launch,
            // and the whole file with it.
            var fast = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FlowPreset = NvidiaFlowPreset.Fast, NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
            Require(fast.Written.Count == 0 && fast.Applied.Count == 0 && fast.Waiting.Order().SequenceEqual(new[] { "bidirectionalFlow", "flowPreset", "nvidiaFlowScale" })
                && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_preset"] == preset, fast.Message);
            // Resolution and bidirectional flow apply live (one short hitch); the occlusion choice follows bidirectional flow.
            var flow = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
            Require(flow.Written.SequenceEqual([ofxr]) && flow.Applied.Order().SequenceEqual(new[] { "bidirectionalFlow", "nvidiaFlowScale" }) && flow.Waiting.Count == 0, flow.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
            Require(File.ReadAllBytes(ofxr) is [0xFF, 0xFE, ..] && ini["ofxr.nvidia_preset"] == preset && ini["ofxr.nvidia_input_scale"] == "75" && ini["ofxr.nvidia_bidirectional"] == "1" && ini["ofxr.nvidia_occlusion_aware"] == "0", "new flow, UTF-16 kept");
            // The preset on top of the live flow: only the preset waits; the live ones stay in effect.
            var slow = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FlowPreset = NvidiaFlowPreset.Slow, NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
            Require(slow.Written.Count == 0 && slow.Waiting.SequenceEqual(["flowPreset"]) && slow.Applied.Order().SequenceEqual(new[] { "bidirectionalFlow", "nvidiaFlowScale" }), slow.Message);
            // Anything else in OFXR's file is read at start; Generated frames too with this fixture's OFXR, a stand-in without
            // 0157 (the live switch: "Live: Generated frames switch between Auto, 2X and 3X").
            var factor = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NvidiaFlowScale = 75, BidirectionalFlow = true, FrameGenFactor = draft.FrameGenFactor == 3 ? 2 : 3 }, inventory));
            Require(factor.Written.Count == 0 && factor.Waiting.SequenceEqual(["frameGenFactor"]) && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_preset"] == preset, factor.Message);
            // DCS started with FidelityFX: the flow keys wait (OFXR has no NVIDIA flow to rebuild).
            var g = E2e("live-ofxr-ffx"); var ffx = draft with { FrameGen = FrameGeneration.FidelityFx }; g.Service.SyncApplied(ffx, E2eInventory(g));
            var none = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { FlowPreset = NvidiaFlowPreset.Fast }, E2eInventory(g)));
            Require(none.Written.Count == 0 && none.Waiting.SequenceEqual(["flowPreset"]), none.Message);
            // DCS started with foveated frame generation: bidirectional flow also changes a key OFXR reads at start, so it
            // waits and carries no Live tag; the flow resolution alone is still live.
            var h = E2e("live-ofxr-foveated"); var foveated = LiveDraft() with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true }; h.Service.SyncApplied(foveated, E2eInventory(h));
            var applied = h.Service.ReadAppliedProfile()!; var fovTags = LiveSettings.AvailableFields(applied.Profile, applied.Journal);
            Require(foveated.UsesFoveatedFrameGen && fovTags.Contains("nvidiaFlowScale") && !fovTags.Contains("bidirectionalFlow"), string.Join(", ", fovTags));
            var both = WhileDcsRuns(h, () => h.Service.ApplyLive(foveated with { BidirectionalFlow = true }, E2eInventory(h)));
            Require(both.Written.Count == 0 && both.Applied.Count == 0 && both.Waiting.SequenceEqual(["bidirectionalFlow"]), both.Message);
            var scale = WhileDcsRuns(h, () => h.Service.ApplyLive(foveated with { NvidiaFlowScale = 75 }, E2eInventory(h)));
            Require(scale.Written.Count == 1 && scale.Applied.SequenceEqual(["nvidiaFlowScale"]) && scale.Waiting.Count == 0, scale.Message);
        });
        Test("Live: HUD fix is written live with an OFXR that has it, on and back off, and waits without it", () =>
        {
            var f = E2e("live-ofxr-hud-fix"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            var applied = f.Service.ReadAppliedProfile()!; var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
            var layer = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path;
            var waits = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudFix = true }, inventory));
            Require(waits.Written.Count == 0 && waits.Waiting.SequenceEqual(["frameGenHudFix"]), waits.Message);
            File.WriteAllBytes(layer, [.. "MZ"u8, .. "DCSC-OFXR-LIVE-FG/2\0DCSC-OFXR-HUD-FIX/1\0"u8]);
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudFix = true }, inventory));
            Require(on.Written.SequenceEqual([ofxr]) && on.Applied.SequenceEqual(["frameGenHudFix"]) && on.Waiting.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.hud_fix"] == "1", on.Message);
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(off.Written.SequenceEqual([ofxr]) && off.Applied.SequenceEqual(["frameGenHudFix"]) && off.Waiting.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.hud_fix"] == "0", off.Message);
        });
        Test("Live: the generated-frame quality options are written live with this OFXR, on and back off", () =>
        {
            var f = E2e("live-ofxr-quality"); var draft = LiveCheekyDraft() with { DeveloperOptions = true }; var inventory = E2eInventory(f);  // developer-only options
            Require(draft.FrameGen == FrameGeneration.Nvidia && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            var applied = f.Service.ReadAppliedProfile()!;
            // The fixture's OFXR layer is a stand-in without the live contract: as installed by 0.7.0, every one waits.
            var layer = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path;
            Require(!LiveSettings.FgQualityInstalled(applied.Journal) && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains), "a layer without them");
            var waits = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudGuard = true }, inventory));
            Require(waits.Written.Count == 0 && waits.Waiting.SequenceEqual(["frameGenHudGuard"]), waits.Message);
            // This version's OFXR has them (0123's live contract marker in the DLL).
            File.WriteAllBytes(layer, [.. "MZ"u8, .. "DCSC-OFXR-LIVE-FG/2\0"u8]);
            Require(LiveSettings.FgQualityInstalled(applied.Journal) && LiveSettings.FgQualityFields.All(LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains), "this build's OFXR reads them");
            Require(LiveSettings.OfxrReadsFgQuality(DeferredOfxr) || !File.Exists(DeferredOfxr), "the built OFXR layer has the live contract marker");
            var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudGuard = true, FrameGenSkyOcclusion = true }, inventory));
            Require(on.Written.SequenceEqual([ofxr]) && on.Applied.Order().SequenceEqual(new[] { "frameGenHudGuard", "frameGenSkyOcclusion" }) && on.Waiting.Count == 0, on.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
            Require(ini["ofxr.dcs_motion_hud_guard"] == "1" && ini["ofxr.dcs_motion_sky_occlusion"] == "1" && ini["ofxr.nvidia_edge_choice"] == "0" && !ini.ContainsKey("ofxr.dcs_motion_occlusion_fill"), "written");
            var more = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenEdgeChoice = true, FrameGenHudGuard = true, FrameGenSkyOcclusion = true }, inventory));
            Require(more.Written.SequenceEqual([ofxr]) && more.Waiting.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_edge_choice"] == "1", more.Message);
            // Back to the launched profile (the settings off, so missing from profile.json): written live again, nothing waits.
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(off.Written.SequenceEqual([ofxr]) && off.Applied.Order().SequenceEqual(new[] { "frameGenEdgeChoice", "frameGenHudGuard", "frameGenSkyOcclusion" }) && off.Waiting.Count == 0, off.Message);
            var still = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(still.Written.Count == 0 && still.Applied.Count == 0 && still.Waiting.Count == 0, still.Message);
        });
        Test("Live: Generated frames switch between Auto, 2X and 3X with an OFXR that takes them live (GitHub #68)", () =>
        {
            // The keys: triple_frame_gen and adaptive_frame_gen, with NVIDIA frame generation and fgMode only; never what OFXR
            // reads at start (enabled, adaptive_cadence, cadence_preference, free_cadence is the watcher's but not the app's).
            foreach (var key in new[] { "ofxr.triple_frame_gen", "ofxr.adaptive_frame_gen" })
                Require(LiveSettings.IsLiveKey(LiveSettings.FlowFile, key, "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, key, "1", null, fgMode: false)
                    && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, key, "1", null, nvidiaFlow: false) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, key, "1", null, current: false), key);
            foreach (var key in new[] { "ofxr.enabled", "ofxr.adaptive_cadence", "ofxr.cadence_preference", "ofxr.d3d11_bridge", "ofxr.deep_pipeline" })
                Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, key, "1", null), key);
            Require(LiveSettings.CadenceStartKeys.All(k => IniFile.Parse(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia })).ContainsKey(k)), "the held keys are the writer's");
            // A session that can switch: NVIDIA in the headset, with Auto, 3X or the Smoothness buffer at start (OFXR reserves
            // the two-slot ring 3X needs); a fixed 2X without the buffer holds its multiplier.
            var nv = new VrProfile { FrameGen = FrameGeneration.Nvidia };
            Require(LiveSettings.FgModeSwitchable(nv) && LiveSettings.FgModeSwitchable(nv with { FrameGenFactor = 3, FrameGenDeepPipeline = false })
                && LiveSettings.FgModeSwitchable(nv with { FrameGenFactor = 2 }) && !LiveSettings.FgModeSwitchable(nv with { FrameGenFactor = 2, FrameGenDeepPipeline = false })
                && !LiveSettings.FgModeSwitchable(nv with { FrameGen = FrameGeneration.FidelityFx }) && !LiveSettings.FgModeSwitchable(nv with { FrameGen = FrameGeneration.Off })
                && !LiveSettings.FgModeSwitchable(nv with { Desktop = true }), "switchable sessions");
            var f = E2e("live-fg-mode"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
            Require(draft.FrameGen == FrameGeneration.Nvidia && draft.FrameGenFactor == VrProfile.FrameGenAuto && draft.UsesAdaptiveCadence && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
            var applied = f.Service.ReadAppliedProfile()!;
            var layer = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path;
            var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
            Dictionary<string, string> Ini() => IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
            // The fixture's layer has no 0157: no tag, and a change waits.
            Require(!LiveSettings.FgModeInstalled(applied.Journal) && !LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains("frameGenFactor"), "an OFXR without 0157");
            var waits = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 2 }, inventory));
            Require(waits.Written.Count == 0 && waits.Waiting.SequenceEqual(["frameGenFactor"]) && Ini()["ofxr.adaptive_frame_gen"] == "1", waits.Message);
            // An OFXR built with 0157 (its export's name in the DLL).
            File.WriteAllBytes(layer, [.. "MZ"u8, .. "x OFXR_FrameMultiplierPollV1\0 y"u8]);
            Require(LiveSettings.FgModeInstalled(applied.Journal) && LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains("frameGenFactor"), "tagged live");
            Require(LiveSettings.FgModeInstalled(applied.Journal with { Entries = [.. applied.Journal.Entries.Where(e => e.Path != layer), new JournalEntry { Path = DeferredOfxr, InstalledSha256 = "0" }] }) || !File.Exists(DeferredOfxr),
                "the built OFXR layer has 0157's export");
            var started = Ini();
            Require(started["ofxr.adaptive_cadence"] == "1" && started["ofxr.cadence_preference"] == "1", "Auto with Only when needed, Balanced");
            // Audit 2026-12-12: a session that lost its two-slot ring while running (the runtime refused the buffer's or 3X's
            // images) holds its multiplier and says so with a named event. While it is held the mode is not live: nothing is
            // written, the change waits for the next launch, and the page's Live tag goes. An event of this run's own name
            // (set at the top) stands for OFXR's, so a session running on this PC does not decide the test.
            Require(layerHeldEvent == @"Local\OFXRBridgeFixedFrameMultiplier", "the layer's event name (implicit_layer.cpp kFixedFrameMultiplierEvent)");
            {
                Require(!LiveSettings.FgMultiplierHeld(), "no session holds its multiplier");
                var modeBefore = File.ReadAllBytes(ofxr);
                using (new EventWaitHandle(false, EventResetMode.ManualReset, LiveSettings.FgMultiplierHeldEvent))
                {
                    Require(LiveSettings.FgMultiplierHeld() && !LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains("frameGenFactor"), "held: the mode is not offered live");
                    var heldMode = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 3 }, inventory));
                    Require(heldMode.Written.Count == 0 && heldMode.Applied.Count == 0 && heldMode.Waiting.SequenceEqual(["frameGenFactor"]) && File.ReadAllBytes(ofxr).AsSpan().SequenceEqual(modeBefore),
                        "held: the mode waits and is not reported applied: " + heldMode.Message);
                }
                Require(!LiveSettings.FgMultiplierHeld() && LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains("frameGenFactor"), "released (the session ended): live again");
            }
            // Auto -> 2X: the two mode keys change; Only when needed and Stop generating keep the values OFXR started with
            // (adaptive cadence stops with adaptive control and starts again with Auto).
            var two = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 2 }, inventory));
            var at2 = Ini();
            Require(two.Written.SequenceEqual([ofxr]) && two.Applied.SequenceEqual(["frameGenFactor"]) && two.Waiting.Count == 0, two.Message + " " + string.Join(", ", two.Waiting));
            Require(at2["ofxr.triple_frame_gen"] == "0" && at2["ofxr.adaptive_frame_gen"] == "0" && at2["ofxr.adaptive_cadence"] == "1" && at2["ofxr.cadence_preference"] == "1"
                && at2.Where(p => p.Key is not ("ofxr.triple_frame_gen" or "ofxr.adaptive_frame_gen")).All(p => started[p.Key] == p.Value), "only the mode keys changed");
            // 2X -> 3X, then a flow change while at 3X (the held keys do not hold the file back), then back to Auto.
            var three = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 3 }, inventory));
            Require(three.Written.SequenceEqual([ofxr]) && three.Applied.SequenceEqual(["frameGenFactor"]) && Ini()["ofxr.triple_frame_gen"] == "1" && Ini()["ofxr.adaptive_frame_gen"] == "0", three.Message);
            var flow = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 3, NvidiaFlowScale = 75 }, inventory));
            Require(flow.Written.SequenceEqual([ofxr]) && flow.Applied.Order().SequenceEqual(new[] { "frameGenFactor", "nvidiaFlowScale" }) && flow.Waiting.Count == 0 && Ini()["ofxr.nvidia_input_scale"] == "75", flow.Message);
            var auto = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
            Require(auto.Written.SequenceEqual([ofxr]) && auto.Waiting.Count == 0 && Ini().All(p => started[p.Key] == p.Value) && Ini().Count == started.Count, auto.Message);
            // Only when needed and Stop generating stay start-only: with a fixed mode chosen they wait, and the mode still goes.
            var pass = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenFactor = 2, FrameGenPassThrough = PassThroughPreference.Steady }, inventory));
            Require(pass.Applied.SequenceEqual(["frameGenFactor"]) && pass.Waiting.SequenceEqual(["frameGenPassThrough"]) && Ini()["ofxr.cadence_preference"] == "1", pass.Message);
            // Turning frame generation off stays start-only: nothing of OFXR's file is written.
            var before = File.ReadAllBytes(ofxr);
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGen = FrameGeneration.Off }, inventory));
            Require(off.Waiting.Contains("frameGen") && !off.Written.Contains(ofxr) && File.ReadAllBytes(ofxr).AsSpan().SequenceEqual(before), off.Message);
        });
        Test("Live: a generated-frame mode goes live only while DCS's frame limit at start lets DCS render what it asks (GitHub #68)", () =>
        {
            // Match the refresh rate (the frame limit follows the mode in options.lua, which DCS reads at start), 90 Hz.
            (E2eFixture F, InventorySnapshot Inventory, string Ofxr) Start(string name, VrProfile profile)
            {
                var f = E2e(name); var inventory = E2eInventory(f);
                Require(f.Service.SyncApplied(profile, inventory).Kind == LaunchSyncKind.Applied, "applied");
                var journal = f.Service.ReadAppliedProfile()!.Journal;
                File.WriteAllBytes(journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path, [.. "MZ"u8, .. "OFXR_FrameMultiplierPollV1\0"u8]);
                return (f, E2eInventory(f), LiveEntry(f, LiveSettings.FlowFile).Path);
            }
            var match = LiveCheekyDraft() with { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90 };
            // Started at Auto with Only when needed: DCS's limit is the refresh rate (90). 2X asks 45: live, though a full
            // apply would write 45 into options.lua (that waits for the next launch, as DCS reads it there).
            var a = Start("live-fg-cap-auto", match);
            Require(FramePacing.RequestedCap(match) == 90 && FramePacing.RequestedCap(match with { FrameGenFactor = 2 }) == 45, "the limits");
            var two = WhileDcsRuns(a.F, () => a.F.Service.ApplyLive(match with { FrameGenFactor = 2 }, a.Inventory));
            Require(two.Written.SequenceEqual([a.Ofxr]) && two.Applied.SequenceEqual(["frameGenFactor"]) && two.Waiting.Count == 0, two.Message + " " + string.Join(", ", two.Waiting));
            Require(new LuaOptions(File.ReadAllText(a.F.Options)).Get(["graphics", "maxFPS"]) == "90", "options.lua is not written live");
            // Started at a fixed 3X: DCS's limit is 30. 2X asks 45: the mode waits, and OFXR's file is not touched.
            var b = Start("live-fg-cap-3x", match with { FrameGenFactor = 3 });
            var before = File.ReadAllBytes(b.Ofxr);
            var held = WhileDcsRuns(b.F, () => b.F.Service.ApplyLive(match with { FrameGenFactor = 2 }, b.Inventory));
            Require(held.Written.Count == 0 && held.Waiting.SequenceEqual(["frameGenFactor"]) && File.ReadAllBytes(b.Ofxr).AsSpan().SequenceEqual(before), held.Message);
            // Auto (no Only when needed) asks half the refresh rate (45) of DCS too: waits from 3X as well.
            var autoFrom3 = WhileDcsRuns(b.F, () => b.F.Service.ApplyLive(match with { FrameGenFactor = VrProfile.FrameGenAuto, FrameGenAdaptiveCadence = false }, b.Inventory));
            Require(autoFrom3.Written.Count == 0 && autoFrom3.Waiting.Contains("frameGenFactor"), autoFrom3.Message);
            // Started at 2X without Only when needed (limit 45): 3X asks 30, live. Auto with Only when needed asks the full refresh
            // rate and adaptive cadence, which OFXR reads at start: it waits.
            var c = Start("live-fg-cap-2x", match with { FrameGenFactor = 2 });
            var three = WhileDcsRuns(c.F, () => c.F.Service.ApplyLive(match with { FrameGenFactor = 3 }, c.Inventory));
            Require(three.Written.SequenceEqual([c.Ofxr]) && three.Applied.SequenceEqual(["frameGenFactor"]), three.Message);
            var cadence = WhileDcsRuns(c.F, () => c.F.Service.ApplyLive(match, c.Inventory));
            Require(cadence.Written.Count == 0 && cadence.Waiting.Contains("frameGenFactor") && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(c.Ofxr)))["ofxr.triple_frame_gen"] == "1", cadence.Message);
            // Started at a fixed 2X without the Smoothness buffer: OFXR holds the multiplier; no tag, and a change waits.
            var d = Start("live-fg-cap-held", match with { FrameGenFactor = 2, FrameGenDeepPipeline = false });
            var dApplied = d.F.Service.ReadAppliedProfile()!;
            Require(!LiveSettings.AvailableFields(dApplied.Profile, dApplied.Journal).Contains("frameGenFactor"), "not switchable");
            var none = WhileDcsRuns(d.F, () => d.F.Service.ApplyLive(match with { FrameGenFactor = 3, FrameGenDeepPipeline = false }, d.Inventory));
            Require(none.Written.Count == 0 && none.Waiting.SequenceEqual(["frameGenFactor"]), none.Message);
        });
        Test("Live: a pilot draft has the developer-only frame generation Fine-tune options off, so turning on Canopy frame and aircraft trails holds nothing back", () =>
        {
            // A DCS started with NVIDIA frame generation, Engine Optimizations, DLSS improvements, a payload that reads the DLSS
            // keys and an OFXR with the live quality keys.
            (E2eFixture F, InventorySnapshot Inventory, string Ofxr, string Engine) Start(string name, VrProfile profile)
            {
                var f = E2e(name);
                var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
                File.WriteAllBytes(payload, [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("EdgeRepairLightMotion")]); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
                var inventory = E2eInventory(f);
                Require(f.Service.SyncApplied(profile, inventory).Kind == LaunchSyncKind.Applied, "applied");
                var journal = f.Service.ReadAppliedProfile()!.Journal;
                File.WriteAllBytes(journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path, [.. "MZ"u8, .. "DCSC-OFXR-LIVE-FG/2\0"u8]);
                Require(LiveSettings.DlssFixesInstalled(journal) && LiveSettings.FgQualityInstalled(journal), "the payload and OFXR read their live keys");
                return (f, inventory, LiveEntry(f, LiveSettings.FlowFile).Path, LiveEntry(f, LiveSettings.EngineFile).Path);
            }
            Dictionary<string, string> Ini(string path) => IniFile.Parse(IniFile.Decode(File.ReadAllBytes(path)));
            // Since 0.7.4 the options are developer-only: a pilot's draft, as the page sends it (JSON), has them off whatever it
            // says, so nothing is written for them and nothing is held back when the edge repair changes.
            VrProfile Pilot(VrProfile p) => JsonData.Deserialize<VrProfile>(JsonData.Serialize(p));
            {
                var pilot = LiveCheekyDraft() with { EngineOptimizations = true, DlssImprovements = true, DlssEdgeRepair = false, FrameGenCover = true, FrameGenSkyOcclusion = true };
                var p = Start("live-finetune-pilot", Pilot(pilot));
                Require(Ini(p.Ofxr) is var p0 && p0["ofxr.dcs_motion_cover"] == "0" && p0["ofxr.dcs_motion_sky_occlusion"] == "0", "a pilot launches with them off");
                var repairOn = WhileDcsRuns(p.F, () => p.F.Service.ApplyLive(Pilot(pilot with { DlssEdgeRepair = true, FrameGenHudGuard = true }), p.Inventory));
                Require(repairOn.Applied.SequenceEqual(["dlssEdgeRepair"]) && repairOn.Waiting.Count == 0 && repairOn.Held is not { Count: > 0 } && repairOn.Written.SequenceEqual([p.Engine])
                    && Ini(p.Ofxr)["ofxr.dcs_motion_hud_guard"] == "0", repairOn.Message);
            }
        });
        Test("Live 0.7: Quad Views' eye-tracking refinements and Far depth's strength are written live, Far depth on/off waits; OFXR's panel live with FidelityFX too", () =>
        {
            var f = E2e("live-07-quad"); var draft = LiveDraft() with { FarDepth = true }; var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && draft.UsesFarDepth, "applied with Far depth");
            var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
            var edited = draft with { QuadSaccadeTail = !draft.QuadSaccadeTail, QuadGazeStabilize = !draft.QuadGazeStabilize, QuadLostGazeEase = !draft.QuadLostGazeEase, FarDepthPreset = FarDepthPreset.Strong };
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
            Require(result.Written.SequenceEqual([settings]) && result.Waiting.Count == 0
                && result.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "farDepthPreset", "quadGazeStabilize", "quadLostGazeEase", "quadSaccadeTail" }), result.Message);
            var values = IniFile.Parse(File.ReadAllText(settings));
            Require(values["exe:DCS.dcsvr_far_depth_preset"] == "strong" && values["exe:DCS.dcsvr_far_depth"] == "1", "new values");
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(edited with { FarDepth = false }, inventory));
            Require(off.Written.Count == 0 && off.Waiting.Contains("farDepth"), off.Message);

            var g = E2e("live-07-panel"); var ffx = LiveCheekyDraft() with { FrameGen = FrameGeneration.FidelityFx }; g.Service.SyncApplied(ffx, E2eInventory(g));
            var ofxr = LiveEntry(g, LiveSettings.FlowFile).Path;
            var shown = ffx with { ShowOverlay = !ffx.ShowOverlay, DiagnosticVram = !ffx.DiagnosticVram, HeadsetPanelPosition = PanelPosition.LowerLeft };
            var panel = WhileDcsRuns(g, () => g.Service.ApplyLive(shown, E2eInventory(g)));
            Require(panel.Written.SequenceEqual([ofxr]) && panel.Waiting.Count == 0 && panel.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "diagnosticVram", "headsetPanelPosition", "showOverlay" }), panel.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
            Require(ini["overlay.panel_position"] == "lower_left" && ini["ofxr.diag_vram"] == (ffx.DiagnosticVram ? "0" : "1"), "panel values");
            // NVIDIA's flow scale changes nothing with FidelityFX; the smooth cursor waits.
            var flow = WhileDcsRuns(g, () => g.Service.ApplyLive(shown with { NvidiaFlowScale = 75 }, E2eInventory(g)));
            Require(flow.Written.Count == 0, flow.Message);
            var cursor = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { SmoothCursor = !ffx.SmoothCursor }, E2eInventory(g)));
            Require(cursor.Written.Count == 0 && cursor.Waiting.Contains("smoothCursor"), cursor.Message);
        });
        Test("Even lights: on by default and for a profile saved without it; written for any Quad Views provider, 0 on a monitor or without Quad Views", () =>
        {
            static string Lines(VrProfile p)
            {
                var ini = IniFile.Parse(ConfigurationWriters.DcsQvCull(p));
                return ini["Color.StarSize"] + ini["Views.LampLight"] + ini["Views.SunGlare"];
            }
            string[] keys = ["evenLightsCity", "evenLightsStars", "evenLightsSun"];
            var fresh = new VrProfile(); var json = JsonData.Serialize(fresh);
            Require(fresh is { EvenLightsCity: true, EvenLightsStars: true, EvenLightsSun: true } && !keys.Any(k => json.Contains('"' + k + '"')), "on, and not written while it is: an earlier version still loads the profile");
            Require(JsonData.Deserialize<VrProfile>(json) is { EvenLightsCity: true, EvenLightsStars: true, EvenLightsSun: true }, "a profile saved without the keys reads as on");
            var off = JsonData.Deserialize<VrProfile>(JsonData.Serialize(fresh with { EvenLightsSun = false }));
            Require(off is { EvenLightsCity: true, EvenLightsStars: true, EvenLightsSun: false }, "switched off stays off");
            Require(JsonData.Deserialize<VrProfile>(json.TrimEnd().TrimEnd('}') + ",\"evenLights\":false}") is { EvenLightsCity: true, EvenLightsStars: true, EvenLightsSun: true }, "the general switch of a trial version is ignored");
            Require(ProfilePresets.All.All(p => p.EvenLightsCity && p.EvenLightsStars && p.EvenLightsSun), "on in every preset");
            var quad = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, EngineOptimizations = true };
            foreach (var p in new[] { quad, quad with { QuadViews = QuadProvider.PimaxNative }, quad with { QuadViewsLayerDirectory = @"C:\my\quadviews" }, quad with { Gaze = GazeMode.EyeTracked }, quad with { Runtime = RuntimeKind.VirtualDesktop }, quad with { EngineOptimizations = false } })
                Require(p.UsesEvenLights && p.UsesEngineModule && Lines(p) == "111", "every Quad Views provider, with and without Engine Optimizations: " + Lines(p));
            foreach (var p in new[] { quad with { QuadViews = QuadProvider.None }, quad with { Desktop = true }, quad with { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false } })
                Require(!p.UsesEvenLights && Lines(p) == "000", "nothing to do: " + Lines(p));
            Require(Lines(quad with { EvenLightsStars = false }) == "011" && Lines(quad with { EvenLightsCity = false }) == "101" && Lines(quad with { EvenLightsSun = false }) == "110", "each part alone");
            Require(!ProfileValidation.Validate(quad).Any(i => i.Message.Contains("evenLights", StringComparison.OrdinalIgnoreCase)), "nothing to say about it");
        });
        Test("Even lights without Engine Optimizations: the module comes in its Perception-only mode, a distribution without it flies without them, and Back to stock takes it out", () =>
        {
            var engine = Path.GetDirectoryName(Make("evenlights/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("evenlights/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("evenlights/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var exe = Make("evenlights/game/bin/DCS.exe", "fixture"); var runtime = Make("evenlights/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("evenlights/runtime.dll", "fixture");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = Make("evenlights/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n"), PimaxRuntime = runtime };
            var native = new VrProfile { Id = "even", QuadViews = QuadProvider.PimaxNative, EngineOptimizations = false };
            Require(native.UsesEngineModule && !native.EngineModuleRequired, "wanted, not required");
            var plan = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine)).Build(native, inventory, Path.Combine(root, "evenlights/managed"));
            var ini = plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")); var text = Encoding.Unicode.GetString(ini.Content.AsSpan(2)).ReplaceLineEndings("\n");
            Require(text.Contains("\nPerceptionOnly=1\n") && text.Contains("\nStarSize=1\n") && text.Contains("\n[Views]\nLampLight=1\nSunGlare=1\n"), text);
            var hook = plan.Files.Single(f => f.Path.EndsWith(Path.Combine("Hooks", "DcsQvCull.lua"))).Path;
            Require(!new DeploymentPlanner(new(null, null, null, EngineDirectory: engine)).Build(native with { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }, inventory, Path.Combine(root, "evenlights/managed")).Files.Any(f => f.Path == ini.Path || f.Path == hook), "switched off: no module for it");
            Require(!new DeploymentPlanner(new(null, null, null)).Build(native, inventory, Path.Combine(root, "evenlights/managed")).Files.Any(f => f.Path == ini.Path || f.Path == hook), "a distribution without the module: the flight goes without");
            var store = new OriginalsStore(Path.Combine(root, "evenlights/originals")); store.Apply(plan);
            Require(File.Exists(ini.Path) && File.Exists(hook) && store.RestoreOriginals().Complete && !File.Exists(ini.Path) && !File.Exists(hook), "Back to stock");
        });
        Test("Even lights Live: the switch and its parts are written while DCS runs, with and without Engine Optimizations; an earlier module makes them wait", () =>
        {
            string[] fields = ["evenLightsCity", "evenLightsStars", "evenLightsSun"];
            foreach (var optimizations in new[] { true, false })
            {
                // Color keeps the module in the plan with Engine Optimizations off: turning Even lights off is live then.
                var f = E2e("live-evenlights-" + optimizations); var draft = LiveDraft() with { EngineOptimizations = optimizations }; var inventory = E2eInventory(f);
                var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
                File.WriteAllBytes(payload, [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("LampLight")]); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
                Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied");
                var journal = f.Service.Originals.ReadCurrent()!;
                Require(LiveSettings.EvenLightsInstalled(journal) && fields.All(LiveSettings.AvailableFields(draft, journal).Contains) && !LiveSettings.AvailableFields(draft with { Desktop = true }, journal).Any(fields.Contains), "offered live, not on a monitor");
                var engine = LiveEntry(f, LiveSettings.EngineFile).Path;
                string Lines() { var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine))); return ini["Color.StarSize"] + ini["Views.LampLight"] + ini["Views.SunGlare"]; }
                Require(Lines() == "111", "at the start: " + Lines());
                var part = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EvenLightsCity = false }, inventory));
                Require(part.Applied.SequenceEqual(["evenLightsCity"]) && part.Waiting.Count == 0 && part.Written.SequenceEqual([engine]) && Lines() == "101", part.Message + " " + Lines());
                var all = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }, inventory));
                Require(all.Waiting.Count == 0 && all.Applied.Count == 3 && Lines() == "000", all.Message + " " + Lines());
                var back = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
                Require(back.Waiting.Count == 0 && Lines() == "111", back.Message + " " + Lines());
                var oldPayload = Path.Combine(root, "live-evenlights-old-" + optimizations, "DcsQvCullPayload.dll"); Directory.CreateDirectory(Path.GetDirectoryName(oldPayload)!); File.WriteAllBytes(oldPayload, PayloadFixture());
                var old = journal with { Entries = [.. journal.Entries.Select(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll" ? e with { Path = oldPayload } : e)] };
                Require(!LiveSettings.EvenLightsInstalled(old) && !LiveSettings.AvailableFields(draft, old).Any(fields.Contains), "an earlier module: they wait");
            }
        });
        Test("Even lights on a changed DCS: each part that stayed off is said on the Engine page, in Checks and for the last flight; one switched off or at work says nothing", () =>
        {
            var options = Make("evenlights-log/sg/DCS/Config/options.lua", Lua);
            var loader = Make("evenlights-log/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("evenlights-log/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
            File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddHours(-3));
            const string start = "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n";
            IReadOnlyList<string> Said(params string[] lines)
            {
                Make("evenlights-log/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", start + string.Concat(lines.Select(l => "21:08:00.000 " + l + "\n")));
                return [.. EngineOptimizations.Read(options, null, false).Warnings.Where(w => EngineOptimizations.LightFixes.Any(f => w.StartsWith(f.Name, StringComparison.Ordinal)))];
            }
            static string Version(string part) => $"Fix {part} is off: it does not support this DCS version. DCS draws that part as usual.";
            var sun = "view fixes: the sun's glare left as DCS has it: DCS's sun.fx is not the known one";
            var stars = "stars: [Color] StarSize stays off, DCS's stars are drawn stock: Star.fx is not the expected text (gsStar)";
            Require(Said(sun).SequenceEqual([Version("sun glare")]) && Said(sun, "view fixes: lamps on, far ground's shade off, sun glare off").Count == 0, string.Join(" | ", Said(sun)));
            Require(Said(stars).SequenceEqual([Version("stars")]) && Said(stars, "stars: [Color] StarSize=0").Count == 0, string.Join(" | ", Said(stars)));
            // The lamps' upload hook: DCS's classes moved. The status line after it says "not yet"; "lamps off" is the pilot's switch.
            var classes = "view fixes: lamps left as DCS has them for now: the buffer classes do not match this build";
            Require(Said(classes, "view fixes: lamps not yet, far ground's shade off, sun glare on").SequenceEqual([Version("city lights")]), string.Join(" | ", Said(classes)));
            Require(Said(classes, "view fixes: lamps on, far ground's shade off, sun glare on").Count == 0 && Said(classes, "view fixes: lamps off, far ground's shade off, sun glare on").Count == 0, "in after all, or switched off");
            Require(Said("view fixes: lamps left as DCS has them for now: a module is missing").Count == 0, "DCS still loading is no fault");
            // The terrain constants: refused, and at work again when blocks were changed later.
            var block = "view fixes: the lamps left as DCS has it: the lamp values of the terrain constants are not the known ones";
            static string Counts(int n) => $"view fixes: lamps: blocks changed periphery L {n} R {n} (x1.900, x1.900), focus read and left L 5 R 5; stock: no focus yet 0, refused 7";
            Require(Said(block, Counts(0)).SequenceEqual([Version("city lights")]) && Said(block, Counts(1200)).Count == 0, string.Join(" | ", Said(block, Counts(0))));
            var fault = "stars: a fault in our part of the star draw: off for this session, DCS's stars are drawn stock";
            Require(Said(fault).Single().StartsWith("Fix stars turned itself off: ", StringComparison.Ordinal), string.Join(" | ", Said(fault)));
            Require(Said().Count == 0, "nothing in the log, nothing said");
            // Checks (also with Engine Optimizations off) and the In flight page's list name them.
            Said(sun, stars);
            var profile = new VrProfile { QuadViews = QuadProvider.PimaxNative };
            var line = Readiness.Check(profile, new InventorySnapshot { OptionsPath = options }, new ControlService(root, Path.Combine(root, "evenlights-log/state"))).Checks.SingleOrDefault(c => c.Id == "engine-dcs-version");
            Require(line is { State: CheckState.Warning } && line.Detail.Contains(Version("stars")) && line.Detail.Contains(Version("sun glare")), "Checks: " + line?.Detail);
            var end = DateTimeOffset.Now.AddMinutes(-1); File.SetLastWriteTimeUtc(Path.Combine(Path.GetDirectoryName(loader)!, "DcsQvCull.log"), end.UtcDateTime);
            var ran = FlightFeatures.Read(new FlightSummary(end.AddMinutes(-30), end, true, 1, null, null, null, null, null, null, Engine: new EngineFlight(17, 17, [], [], false, 0, 1800, false, 0, null, false)), engineStatus: EngineOptimizations.Read(options, null, false));
            Require(ran["evenLightsStars"] is { State: "stopped", Detail: { } star } && star == Version("stars") && ran["evenLightsSun"].Detail == Version("sun glare") && !ran.ContainsKey("evenLightsCity") && ran["engineOptimizations"].State == "ran", "last flight");
        });
        Test("Live 0.7: Hide the focus edge and its parts switch live with a 0.7 install; an install by 0.6.6 keeps them for the next launch", () =>
        {
            var f = E2e("live-07-edge"); var draft = LiveDraft(); var inventory = E2eInventory(f);
            Require(draft.QuadHideFocusEdge && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied with Hide the focus edge on (default)");
            var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
            Require(LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, f.Service.ReadAppliedProfile()!.Journal).Contains("quadHideFocusEdge"), "tagged live");
            var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadHideFocusEdge = false }, inventory));
            Require(off.Written.SequenceEqual([settings]) && off.Applied.SequenceEqual(["quadHideFocusEdge"]) && off.Waiting.Count == 0, off.Message);
            var values = IniFile.Parse(File.ReadAllText(settings));
            Require(values["exe:DCS.dcsvr_gaze_glide_ms"] == "0" && values["exe:DCS.dcsvr_focus_fade_in"] == "0" && values["exe:DCS.dcsvr_band_match"] == "0" && values["exe:DCS.dcsvr_temporal_saccade_reset"] == "1", "off: Quad Views as before");
            // Back on with another glide: both are in effect now (the switch was off in flight, not in profile.json).
            var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadGazeGlideMs = 60 }, inventory));
            Require(on.Written.SequenceEqual([settings]) && on.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "quadGazeGlideMs", "quadHideFocusEdge" }) && on.Waiting.Count == 0, on.Message);
            Require(IniFile.Parse(File.ReadAllText(settings))["exe:DCS.dcsvr_gaze_glide_ms"] == "60", "the new glide");

            // The same switch with Quad Views installed by 0.6.6 (it reads none of these keys while it runs): waits, file untouched.
            var g = E2e("live-07-edge-066"); g.Service.SyncApplied(draft, E2eInventory(g));
            var baseline = Path.Combine(g.Service.Originals.Directory, "baseline.json");
            var record = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baseline))!;
            record["current"]!["appVersion"] = "0.6.6-preview";
            AtomicFile.WriteText(baseline, record.ToJsonString(JsonData.Options));
            var old = LiveEntry(g, LiveSettings.QuadFile);
            var waits = WhileDcsRuns(g, () => g.Service.ApplyLive(draft with { QuadHideFocusEdge = false, QuadSharpening = 0.45 }, E2eInventory(g)));
            Require(waits.Waiting.Contains("quadHideFocusEdge") && !waits.Applied.Contains("quadHideFocusEdge") && Hashing.FileSha256(old.Path) == old.InstalledSha256, waits.Message);
            Require(!LiveSettings.AvailableFields(g.Service.ReadAppliedProfile()!.Profile, g.Service.ReadAppliedProfile()!.Journal).Contains("quadHideFocusEdge"), "no Live tag");

            // With Soft focus edge on, Hide the focus edge also switches dcsvr_edge_match, which Quad Views reads only at start:
            // the switch then waits for the next launch and the Quad Views file is left as it is (default profiles have it off).
            var h = E2e("live-07-edge-match"); var soft = draft with { QuadEdgeMatch = true }; h.Service.SyncApplied(soft, E2eInventory(h));
            var softEntry = LiveEntry(h, LiveSettings.QuadFile);
            var softApplied = h.Service.ReadAppliedProfile()!;
            Require(!LiveSettings.AvailableFields(softApplied.Profile, softApplied.Journal).Contains("quadHideFocusEdge")
                && LiveSettings.AvailableFields(softApplied.Profile with { QuadEdgeMatch = false }, softApplied.Journal).Contains("quadHideFocusEdge"), "no Live tag with Soft focus edge on, Live without it");
            var softOff = WhileDcsRuns(h, () => h.Service.ApplyLive(soft with { QuadHideFocusEdge = false }, E2eInventory(h)));
            Require(softOff.Written.Count == 0 && softOff.Applied.Count == 0 && softOff.Waiting.SequenceEqual(["quadHideFocusEdge"]) && Hashing.FileSha256(softEntry.Path) == softEntry.InstalledSha256, softOff.Message);
            Require(QuadEdgeLine(ConfigurationWriters.QuadViews(soft)) == "0.6" && QuadEdgeLine(ConfigurationWriters.QuadViews(soft with { QuadHideFocusEdge = false })) == "0", "the launch then writes edge match off");
            static string? QuadEdgeLine(string text) => text.Split('\n').Select(l => l.Trim()).FirstOrDefault(l => l.StartsWith("dcsvr_edge_match=", StringComparison.Ordinal))?.Split('=')[1];
        });
        Test("Live: the gaze settings wait while the launched pupil shift layer has its gaze off or would need the fixed-focus key", () =>
        {
            TransactionJournal Journal() => new() { Id = "j", ProfileId = "p", AppVersion = ProductInfo.Version, Entries = [.. new[] { LiveSettings.EngineFile, LiveSettings.PupilFile }.Select(n => new JournalEntry { Path = Path.Combine(root, "gaze-live", n), InstalledSha256 = "0" })] };
            string[] gaze = ["pupilShift", "depthBoost", "gazeDof", "gVisionUseGaze"];
            var eyeTracked = new VrProfile { EngineOptimizations = true, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax };
            // Eye-tracked Quad Views, the layer with its gaze (G vision follows the eyes): Live. As the only thing that needs the
            // layer, Pupil shift waits: turned off, the layer is not installed any more.
            Require(ConfigurationWriters.LayerInstanceKeys(eyeTracked) == (false, false) && LiveSettings.AvailableFields(eyeTracked with { GVision = true, GVisionUseGaze = true }, Journal()).Contains("pupilShift"), "eye-tracked: live");
            Require(!LiveSettings.AvailableFields(eyeTracked with { PupilShift = true }, Journal()).Contains("pupilShift") && LiveSettings.AvailableFields(eyeTracked with { PupilShift = true }, Journal()).Contains("pupilShiftEyeRadiusMm"), "the layer goes with it: waits");
            // The layer runs only for the Periphery DLSS preset: OpenXrEyeGaze=0, but with eye-tracked Quad Views the layer takes
            // the gaze from Quad Views' export whatever that key says, so the gaze settings stay Live.
            var presetOnly = eyeTracked with { PeripheryDlssPreset = PeripheryDlssPreset.K };
            var presetTags = LiveSettings.AvailableFields(presetOnly, Journal());
            Require(ConfigurationWriters.LayerInstanceKeys(presetOnly).GazeOff && ConfigurationWriters.PupilShift(presetOnly).Contains("OpenXrEyeGaze=0") && gaze.All(presetTags.Contains) && presetTags.Contains("pupilShiftEyeRadiusMm"), string.Join(", ", presetTags));
            // Pupil shift turned off there: the key is no change, and the file goes live. A change that takes that gaze away (Focus
            // movement on Fixed, another Quad Views) waits with the whole file, so Pupil shift does not stop before the next launch.
            string[] gazeKey = ["PupilShift.OpenXrEyeGaze"]; var withPupil = presetOnly with { PupilShift = true };
            Require(LiveSettings.ProfileChanges(LiveSettings.PupilFile, gazeKey, presetOnly, withPupil).Length == 0
                && LiveSettings.ProfileChanges(LiveSettings.PupilFile, gazeKey, withPupil with { Gaze = GazeMode.Fixed }, withPupil).SequenceEqual(gazeKey)
                && LiveSettings.ProfileChanges(LiveSettings.PupilFile, gazeKey, withPupil with { QuadViews = QuadProvider.None }, withPupil).SequenceEqual(gazeKey), "the gaze taken away: waits");
            // Without Quad Views the layer reads the gaze itself: 3D audio's late head tracking alone turns it off (OpenXrEyeGaze=0)
            // until the next launch.
            var headOnly = new VrProfile { EngineOptimizations = true, QuadViews = QuadProvider.None, Runtime = RuntimeKind.Pimax, BinauralAudio = true, BinauralLateHeadTracking = true, GVision = true, GVisionUseGaze = false };
            var headTags = LiveSettings.AvailableFields(headOnly, Journal());
            Require(ConfigurationWriters.LayerInstanceKeys(headOnly).GazeOff && ConfigurationWriters.PupilShift(headOnly).Contains("OpenXrEyeGaze=0") && !gaze.Any(headTags.Contains), string.Join(", ", headTags));
            // A fixed Quad Views focus on the Pimax route: turning a gaze user on adds QuadViewsFixedFocus=1, read at start.
            var fixedFocus = eyeTracked with { Gaze = GazeMode.Fixed, GVision = true, GVisionUseGaze = false };
            Require(!gaze.Any(LiveSettings.AvailableFields(fixedFocus, Journal()).Contains) && ConfigurationWriters.LayerInstanceKeys(fixedFocus with { PupilShift = true }).FixedFocus, "fixed focus: waits");
            // Pupil shift already on at launch there: the key is already written, so the others are Live (not Depth boost, which
            // does not run with a fixed focus), but turning Pupil shift itself off takes the key away again.
            var fixedOn = fixedFocus with { PupilShift = true }; var fixedTags = LiveSettings.AvailableFields(fixedOn, Journal());
            Require(fixedTags.Contains("gazeDof") && fixedTags.Contains("gVisionUseGaze") && !fixedTags.Contains("pupilShift") && !fixedTags.Contains("depthBoost") && ConfigurationWriters.PupilShift(fixedOn).Contains("QuadViewsFixedFocus=1"), "fixed focus with pupil shift on: " + string.Join(", ", fixedTags));
            // Owned INI values compared by meaning: any order, key case, float formatting.
            Require(IniFile.SameValues(new Dictionary<string, string> { ["S.A"] = "0.35", ["S.B"] = "1" }, new Dictionary<string, string> { ["s.b"] = "1", ["S.a"] = "0.349999994" })
                && !IniFile.SameValues(new Dictionary<string, string> { ["S.A"] = "1" }, new Dictionary<string, string> { ["S.A"] = "1", ["S.B"] = "1" })
                && !IniFile.SameValues(new Dictionary<string, string> { ["S.A"] = "1" }, new Dictionary<string, string> { ["S.A"] = "2" }), "IniFile.SameValues");
        });
        Test("DLSS 5 model live: Original and back with a Cheeky that takes it, at the next launch with an earlier one", () =>
        {
            var f = E2e("live-cheeky-model"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f); var original = draft with { NeuralModel = NeuralModel.Original };
            string Model(string text) => IniFile.Parse(text).GetValueOrDefault(LiveSettings.NeuralModelKey) ?? "none";
            // An earlier Cheeky reads the model at start: the file waits.
            CheekyRuntime(f, CheekyReloads()); f.Service.SyncApplied(draft, inventory); var ini = LiveEntry(f, LiveSettings.NeuralFile).Path; var launched = File.ReadAllBytes(ini);
            var early = WhileDcsRuns(f, () => f.Service.ApplyLive(original, inventory));
            Require(early.Written.Count == 0 && early.Waiting.SequenceEqual(["neuralModel"]) && File.ReadAllBytes(ini).SequenceEqual(launched), early.Message);
            // This version's: written live, kept after Cheeky's own save, and the next launch has nothing to write.
            CheekyRuntime(f, CheekyReloads() + " NrGameExposure"); f.Service.SyncApplied(draft, inventory);
            foreach (var round in new[] { "first", "second" })
            {
                var on = WhileDcsRuns(f, () => f.Service.ApplyLive(original, inventory));
                Require(on.Written.SequenceEqual([ini]) && on.Applied.SequenceEqual(["neuralModel"]) && Model(File.ReadAllText(ini)) == "1", round + ", Original: " + on.Message);
                Require(f.Service.RecheckLiveAsync(on.Rechecks!, _ => Task.CompletedTask).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Kept]), round + ", Original kept");
                // Cheeky keeps the running model when its file lacks the key: back to Faster is written as its default.
                var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
                Require(off.Written.SequenceEqual([ini]) && off.Applied.SequenceEqual(["neuralModel"]) && Model(File.ReadAllText(ini)) == "0", round + ", Faster: " + off.Message);
                Require(f.Service.RecheckLiveAsync(off.Rechecks!, _ => Task.CompletedTask).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Kept]), round + ", Faster kept");
                Require(WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory)) is { Written.Count: 0, Waiting.Count: 0 }, round + ": nothing left to write");
                var launch = f.Service.SyncApplied(draft, inventory);
                Require(launch.Kind == LaunchSyncKind.Unchanged, round + ": " + launch.Kind + " " + launch.Message);
            }
            // Launched with Original, then Faster in flight, then launched with each.
            Require(f.Service.SyncApplied(original, inventory).Kind == LaunchSyncKind.Applied && Model(File.ReadAllText(ini)) == "1" && f.Service.SyncApplied(original, inventory).Kind == LaunchSyncKind.Unchanged, "launched with Original");
            Require(WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory)).Applied.SequenceEqual(["neuralModel"]) && Model(File.ReadAllText(ini)) == "0", "Faster in flight");
            f.Service.SyncApplied(draft, inventory); Require(Model(File.ReadAllText(ini)) is "0" or "none", "launched with Faster");
            f.Service.SyncApplied(original, inventory); Require(Model(File.ReadAllText(ini)) == "1", "launched with Original again");
            Require(f.Service.RestoreOriginals().Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" });
        });
        Test("DLSS 5 off is loaded with DCS when its file is there, and goes on and off in flight; loading it never changes the pilot's DCS (PR 104)", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            string Runtime(string says) => CheekyReloads() + " NrGameExposure " + says; const string switches = "DCS Control turned DLSS 5 %s";
            var off = LiveDraft() with { NeuralRuntimePath = null }; var on = ProfileValidation.ResolveFeatures(off with { NeuralRendering = true });
            var f = E2e("live-neural-switch"); CheekyRuntime(f, Runtime(switches));
            void Upscaling(string value) { var lua = new LuaOptions(File.ReadAllText(f.Options)); File.WriteAllText(f.Options, LuaOptions.Patch(File.ReadAllText(f.Options), new Dictionary<string, object> { ["graphics.Upscaling"] = value })); }
            InventorySnapshot Inventory() => E2eInventory(f);
            bool Loaded() => f.Service.Originals.ReadCurrent()!.Entries.Any(e => e.Path.EndsWith("nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase));
            string Value(string key) => IniFile.Parse(File.ReadAllText(LiveEntry(f, LiveSettings.NeuralFile).Path))["CheekyFoveatedDLSS." + key];
            LiveApplyResult Live(VrProfile p) => WhileDcsRuns(f, () => f.Service.ApplyLive(p, Inventory()));

            Upscaling("DLSS"); f.Service.SyncApplied(off, Inventory()); Require(!Loaded(), "no DLSS 5 file: nothing is loaded");
            // The file arrives, nothing else changes: the next launch loads DLSS 5, off, with its key.
            f.Service.RememberNeuralRuntime(real); f.Service.SyncApplied(off, Inventory());
            Require(Loaded() && Value("NrEnabled") == "0" && Value("D3D11D3D12Transport") == "1", "loaded, off");
            var launched = f.Service.Preview(off, Inventory());
            Require(launched.LaunchEnvironment["DCSVR_NR_HOTKEY"] != "0:0" && launched.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "1", "the key and the focus adapter are ready");
            Require(!File.ReadAllText(LiveEntry(f, "profile.json").Path).Contains("neuralStandby", StringComparison.OrdinalIgnoreCase) && f.Service.ReadAppliedProfile()!.Profile is { NeuralStandby: true, NeuralRendering: false }, "never saved");
            var again = f.Service.SyncApplied(off, Inventory()); Require(again.Kind == LaunchSyncKind.Unchanged, "launched again: " + again.Message);
            for (var round = 0; round < 2; round++)
            {
                var turnedOn = Live(on); Require(turnedOn.Applied.Contains("neuralRendering") && turnedOn.Waiting.Count == 0 && Value("NrEnabled") == "1", "on in flight: " + turnedOn.Message + " " + string.Join(",", turnedOn.Waiting));
                Require(Live(on) is { Written.Count: 0, Waiting.Count: 0 }, "on: nothing left to write");
                var turnedOff = Live(off); Require(turnedOff.Applied.Contains("neuralRendering") && turnedOff.Waiting.Count == 0 && Value("NrEnabled") == "0", "off in flight: " + turnedOff.Message);
            }
            var preset = Live(off with { FocusDlssPreset = 12 }); Require(preset.Applied.Contains("focusDlssPreset") && Value("CenterPreset") == "12", "the focus preset stays live: " + preset.Message);
            // Loaded off, everything but the switch itself is as with DLSS 5 on, so turning it on in flight is the whole change.
            Dictionary<string, string> Installed(VrProfile p) => f.Service.Preview(p, Inventory()).Files.Where(x => x.LuaChanges is null && !x.Path.EndsWith("profile.json", StringComparison.OrdinalIgnoreCase))
                .ToDictionary(x => x.Path, x => x.IniValues is { } ini ? string.Join("\n", ini.Where(v => v.Key != LiveSettings.NeuralSwitchKey).OrderBy(v => v.Key, StringComparer.Ordinal).Select(v => v.Key + "=" + v.Value)) : x.Source.Sha256 ?? "", StringComparer.OrdinalIgnoreCase);
            var asOff = Installed(off); var asOn = Installed(on);
            Require(asOff.Count == asOn.Count && asOff.All(x => asOn.TryGetValue(x.Key, out var same) && same == x.Value), "off and on install the same: " + string.Join(", ", asOff.Keys.Union(asOn.Keys).Where(k => asOff.GetValueOrDefault(k) != asOn.GetValueOrDefault(k))));
            // The file forgotten in flight: the rest still goes live, with DLSS 5 started on or off.
            foreach (var start in new[] { on, off })
            {
                f.Service.SyncApplied(start, Inventory()); Require(Loaded(), "loaded before the file is forgotten");
                f.Service.ForgetNeuralRuntime();
                var forgotten = Live(off with { QuadSharpening = .31 }); Require(forgotten.Applied.Contains("quadSharpening"), "the file forgotten, started " + (start.NeuralRendering ? "on" : "off") + ": " + forgotten.Message);
                f.Service.RememberNeuralRuntime(real);
                // Its key given to another feature while it is off: the same.
                var key = Live(off with { QuadSharpening = .32, NeuralToggleKey = "120:6", EngineToggleKey = "120:6" }); Require(key.Applied.Contains("quadSharpening") && Value("NrEnabled") == "0", "its key taken, started " + (start.NeuralRendering ? "on" : "off") + ": " + key.Message);
            }
            // DLSS turned off in DCS since: the pilot's choice stays, and DLSS 5 is no longer loaded.
            f.Service.SyncApplied(off, Inventory()); Upscaling("OFF"); f.Service.SyncApplied(off, Inventory());
            Require(!Loaded() && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "Upscaling")!.Contains("OFF"), "DLSS turned off in DCS stays off"); Upscaling("DLSS");
            // Started with DLSS 5 on: the same, and turned off for the next launch it stays loaded.
            f.Service.SyncApplied(on, Inventory()); Require(Value("NrEnabled") == "1", "launched on");
            Require(Live(off) is { Waiting.Count: 0 } && Value("NrEnabled") == "0" && Live(on) is { Waiting.Count: 0 } && Value("NrEnabled") == "1", "off and on again");
            // An earlier runtime reads the switch at start: it waits.
            CheekyRuntime(f, Runtime("")); f.Service.SyncApplied(off, Inventory());
            var early = Live(on); Require(early.Written.Count == 0 && early.Waiting.Contains("neuralRendering") && Value("NrEnabled") == "0", "an earlier runtime: " + early.Message);
            CheekyRuntime(f, Runtime(switches)); Require(f.Service.RestoreOriginals().Complete, "restored");

            // Whatever loading it would change for a pilot who has DLSS 5 off keeps it out.
            void NotLoaded(string why, VrProfile? draft = null) { f.Service.SyncApplied(draft ?? off, Inventory()); Require(!Loaded(), why); }
            Upscaling("OFF"); NotLoaded("DCS without DLSS");
            // The pilot's DLAA is DCS's DLSS at full size: DLSS 5 loads and runs on it, and leaves both options alone (GitHub #114).
            string? Dcs(string key) => new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", key)?.Trim('"');
            void Aa(string value) => File.WriteAllText(f.Options, LuaOptions.Patch(File.ReadAllText(f.Options), new Dictionary<string, object> { ["graphics.AA"] = value }));
            var antiAliasing = Dcs("AA"); Aa("DLAA");
            f.Service.SyncApplied(off, Inventory()); Require(Loaded() && Dcs("Upscaling") == "OFF", "loaded, off, on DLAA");
            Require(Live(on) is { Waiting.Count: 0 } && Value("NrEnabled") == "1", "on in flight on DLAA");
            f.Service.SyncApplied(on, Inventory()); Require(Loaded() && Dcs("Upscaling") == "OFF" && Dcs("AA") == "DLAA", "DLSS 5 on keeps DLAA");
            Require(ProfileValidation.Validate(on, Inventory()).Single(i => i.Code == "dlaa-cost").Severity == IssueSeverity.Info && ProfileValidation.Validate(off, Inventory()).All(i => i.Code != "dlaa-cost"), "DLAA's cost is said with DLSS 5 on");
            f.Service.RestoreOriginals(); Aa("TAA");
            f.Service.SyncApplied(on, Inventory()); Require(Dcs("Upscaling") == "DLSS" && Dcs("AA") == "TAA", "without DLAA it still sets DLSS");
            f.Service.RestoreOriginals(); Aa(antiAliasing ?? "OFF"); NotLoaded("DCS without DLSS again");
            f.Service.SyncApplied(on, Inventory()); Require(Loaded() && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "Upscaling")!.Contains("DLSS"), "DLSS 5 on sets DLSS");
            NotLoaded("DLSS set for DLSS 5 goes back with it"); Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "Upscaling")!.Contains("OFF"), "the pilot's own upscaling is back");
            f.Service.RestoreOriginals(); Upscaling("DLSS");
            // DLSS already on at the first launch, turned off in DCS afterwards: DLSS 5 on sets it at the next one.
            f.Service.SyncApplied(on, Inventory()); Require(f.Service.SyncApplied(on, Inventory()).Kind == LaunchSyncKind.Unchanged, "DLSS on: nothing to write");
            Upscaling("OFF"); var set = f.Service.SyncApplied(on, Inventory()); Require(set.Kind == LaunchSyncKind.Applied && Dcs("Upscaling") == "DLSS", "DLSS turned off in DCS, DLSS 5 on: " + set.Message);
            // DCS writes DLAA beside the DLSS that Launch DCS set: DLSS stays. DLAA picked by the pilot turns upscaling off.
            Aa("DLAA"); f.Service.SyncApplied(on, Inventory()); Require(Dcs("Upscaling") == "DLSS", "DCS's own DLAA beside DLSS is no choice of full resolution");
            Require(f.Service.SyncApplied(on, Inventory()).Kind == LaunchSyncKind.Unchanged && Dcs("Upscaling") == "DLSS", "and nothing is written again");
            Upscaling("OFF"); f.Service.SyncApplied(on, Inventory()); Require(Dcs("Upscaling") == "OFF" && Dcs("AA") == "DLAA", "DLAA picked in DCS stays");
            f.Service.RestoreOriginals(); Aa(antiAliasing ?? "OFF"); Require(Dcs("Upscaling") == "OFF", "the pilot's own is back"); Upscaling("DLSS");
            NotLoaded("Foveated Super Resolution", ProfileValidation.ResolveFeatures(off with { QuadViews = QuadProvider.None, FoveatedDlss = true }));
            NotLoaded("Optimizations only", off with { Desktop = true });
            NotLoaded("its key is another feature's", off with { NeuralToggleKey = "120:6", EngineToggleKey = "120:6" });
            f.Service.RestoreOriginals(); var helpers = DcsProcess.HelperProvider;
            try
            {
                DcsProcess.HelperProvider = () => [new(5000, "DCS_server", Path.Combine(Path.GetDirectoryName(f.Exe)!, "DCS_server.exe"), "DCS_server_fixture")];
                NotLoaded("a DCS server runs: the launch goes ahead without it");
                DcsProcess.HelperProvider = () => []; f.Service.SyncApplied(off, Inventory()); Require(Loaded(), "loaded once the server is closed");
                DcsProcess.HelperProvider = () => [new(5000, "DCS_server", Path.Combine(Path.GetDirectoryName(f.Exe)!, "DCS_server.exe"), "DCS_server_fixture")];
                Require(f.Service.SyncApplied(off, Inventory()).Kind == LaunchSyncKind.Unchanged && Loaded(), "a server started since: it stays");
            }
            finally { DcsProcess.HelperProvider = helpers; }
            f.Service.RestoreOriginals(); var dxgi = Path.Combine(Path.GetDirectoryName(f.Exe)!, "dxgi.dll"); File.WriteAllText(dxgi, "MZ another program's");
            NotLoaded("another program's dxgi.dll"); Require(File.ReadAllText(dxgi) == "MZ another program's", "which stays"); File.Delete(dxgi);
            Require(f.Service.RestoreOriginals().Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" }, "clean");
        });
        Test("Round focus area changed in flight: DLSS 5's edge fade keeps the shape Quad Views runs with until the next launch", () =>
        {
            if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
            var f = E2e("live-round-focus"); var inventory = E2eInventory(f); f.Service.RememberNeuralRuntime(real);
            var draft = ProfileValidation.ResolveFeatures(LiveDraft() with { NeuralRendering = true, NeuralRuntimePath = null });
            CheekyRuntime(f, CheekyReloads()); f.Service.SyncApplied(draft, inventory);
            var ini = LiveEntry(f, LiveSettings.NeuralFile).Path; string Roundness() => IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrRoundness"];
            Require(draft is { UsesNeuralEdgeFade: true, QuadRoundFocus: true } && Roundness() == "1", "launched round, with the edge fade: " + Roundness());
            var changed = draft with { QuadRoundFocus = false }; var result = WhileDcsRuns(f, () => f.Service.ApplyLive(changed, inventory));
            Require(result.Waiting.SequenceEqual(["quadRoundFocus"]) && result.Written.Count == 0 && Roundness() == "1", "waits as a whole: " + result.Message + " " + Roundness());
            f.Service.SyncApplied(changed, inventory); Require(Roundness() == "0", "the next launch takes it");
        });
        Test("Live phase 2: Cheeky's DLSS 5 tuning is written live into its own INI, its saves tolerated, a dropped value written once more", () =>
        {
            var f = E2e("live-cheeky"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
            f.Service.SyncApplied(draft, inventory);
            var ini = LiveEntry(f, LiveSettings.NeuralFile).Path;
            // The release's runtime, as earlier versions installed it, reads its INI at start only: nothing is written or called live.
            var released = File.ReadAllBytes(ini); var stereo = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.42, NeuralBrightnessMatch = true }, inventory));
            Require(stereo.Written.Count == 0 && stereo.Applied.Count == 0 && stereo.Waiting.Order().SequenceEqual(["neuralBrightnessMatch", "neuralIntensity"]) && File.ReadAllBytes(ini).SequenceEqual(released), "the release's runtime: " + stereo.Message);
            Require(!LiveSettings.AvailableFields(draft, f.Service.ReadAppliedProfile()!.Journal).Any(n => n.StartsWith("neural", StringComparison.Ordinal)), "no DLSS 5 setting is tagged Live");
            CheekyRuntime(f, CheekyReloads()); f.Service.SyncApplied(draft, inventory);
            Require(LiveSettings.AvailableFields(draft, f.Service.ReadAppliedProfile()!.Journal).Contains("neuralIntensity"), "tagged with DCS Control's build");
            // Cheeky saves its INI itself: its own learned calibration, float formatting. The file is still the profile's.
            void CheekySaves(Func<string, string> change) => File.WriteAllText(ini, change(File.ReadAllText(ini)), new UTF8Encoding(false));
            CheekySaves(t => t.Replace("NrColorStrength=" + IniFile.Parse(t)["CheekyFoveatedDLSS.NrColorStrength"], "NrColorStrength=" + (draft.NeuralColorStrength + 1e-9).ToString("R", System.Globalization.CultureInfo.InvariantCulture)) + "EyeCalibrationLearnedYaw=0.0123\n");
            Require(Hashing.FileSha256(ini) != LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256, "Cheeky's save changed the bytes");
            var first = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.42, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
            Require(first.Written.SequenceEqual([ini]) && first.Applied.Order().SequenceEqual(new[] { "neuralIntensity", "neuralPaperWhiteScale", "neuralStyle" }) && first.Rechecks is { Count: 1 }, first.Message);
            var check = first.Rechecks![0];
            var values = IniFile.Parse(File.ReadAllText(ini));
            Require(values["CheekyFoveatedDLSS.NrIntensity"] == "0.42" && values["CheekyFoveatedDLSS.NrStyle"] == "2" && values["CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"] == "0.0123", "only the changed keys, Cheeky's own kept");
            Require(check.Values.Keys.Order(StringComparer.OrdinalIgnoreCase).SequenceEqual(new[] { "CheekyFoveatedDLSS.NrIntensity", "CheekyFoveatedDLSS.NrPaperWhiteScale", "CheekyFoveatedDLSS.NrStyle" }), string.Join(",", check.Values.Keys));
            Require(LiveEntry(f, LiveSettings.NeuralFile).IniValues!["CheekyFoveatedDLSS.NrIntensity"] == "0.42" && !LiveEntry(f, LiveSettings.NeuralFile).IniValues!.ContainsKey("CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"), "the record owns only DCS Control's values");
            // 1.5 s later (no real wait here): the values are there; Cheeky's later save is taken as the file's new bytes.
            CheekySaves(t => t.Replace("\n", "\r\n"));
            Require(f.Service.RecheckLiveAsync(first.Rechecks, _ => Task.CompletedTask).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Kept]) && LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256 == Hashing.FileSha256(ini), "kept, record follows the file");
            // A save of Cheeky's that raced the write drops a value: written once more, then kept.
            var second = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.5, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
            CheekySaves(t => t.Replace("NrIntensity=0.5", "NrIntensity=0.42"));
            var delays = 0;
            Require(f.Service.RecheckLiveAsync(second.Rechecks, _ => { delays++; return Task.CompletedTask; }).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Rewritten]) && delays == 2
                && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5" && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"] == "0.0123", "written once more");
            // Dropped, and the file now holds a byte that is not UTF-8: it stays byte for byte, the value counts as lost.
            var ansi = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.55, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
            var readable = File.ReadAllText(ini).Replace("NrIntensity=0.55", "NrIntensity=0.5");
            byte[] ansiBytes = [.. Encoding.UTF8.GetBytes(readable), (byte)';', 0xE9, (byte)'\n'];
            File.WriteAllBytes(ini, ansiBytes);
            Require(f.Service.RecheckLiveAsync(ansi.Rechecks, _ => Task.CompletedTask).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Lost]) && File.ReadAllBytes(ini).SequenceEqual(ansiBytes), "a file in a code page is not rewritten");
            File.WriteAllText(ini, readable, new UTF8Encoding(false));
            // Dropped again after the rewrite: left to the next launch, never a loop; the record follows the file.
            var third = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.6, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
            var rounds = 0;
            var lost = f.Service.RecheckLiveAsync(third.Rechecks, _ => { if (rounds++ < 2) CheekySaves(t => t.Replace("NrIntensity=0.6", "NrIntensity=0.5")); return Task.CompletedTask; }).GetAwaiter().GetResult();
            Require(lost.SequenceEqual([LiveRecheckOutcome.Lost]) && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5" && LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256 == Hashing.FileSha256(ini), string.Join(",", lost));
            Require(LiveEntry(f, LiveSettings.NeuralFile).IniValues!["CheekyFoveatedDLSS.NrIntensity"] == "0.5" && LiveEntry(f, LiveSettings.NeuralFile).IniValues!["CheekyFoveatedDLSS.NrStyle"] == "2",
                "the record's owned values follow the file for the lost key only, so it no longer counts as in effect");
            // An older check after a newer write never puts its values back.
            Require(f.Service.RecheckLive(first.Rechecks![0]) == LiveRecheckOutcome.Superseded && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5", "superseded");
            // A value changed in Cheeky's own overlay (an owned value that is not DCS Control's any more): the file waits.
            CheekySaves(t => t.Replace("NrIntensity=0.5", "NrIntensity=0.9"));
            var overlay = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.7 }, inventory));
            Require(overlay.Written.Count == 0 && overlay.Waiting.Contains("neuralIntensity") && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.9", overlay.Message);
            CheekySaves(t => t.Replace("NrIntensity=0.9", "NrIntensity=0.6"));
            // Start-only keys (the focus size here) wait, with the whole file.
            var size = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.7, FoveaWidth = draft.FoveaWidth - 0.05 }, inventory));
            Require(!size.Written.Contains(ini) && size.Waiting.Contains("neuralIntensity") && size.Waiting.Contains("foveaWidth"), size.Message);
            // Launch DCS afterwards applies the draft over Cheeky's saves; then nothing is left; Back to stock DCS is complete.
            var edited = draft with { NeuralIntensity = 0.7 };
            Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Applied && f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged);
            CheekySaves(t => t + "EyeCalibrationLearnedPitch=0.2\n");
            Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged, "Cheeky's own save is not an edit");
            // A setting changed live and then set back live: the owned values are the applied profile's again, so the next
            // Launch DCS writes nothing (Cheeky's own keys and formatting stay), whatever the file's bytes.
            var away = WhileDcsRuns(f, () => f.Service.ApplyLive(edited with { NeuralIntensity = 0.3 }, inventory));
            var backLive = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
            Require(away.Written.SequenceEqual([ini]) && backLive.Written.SequenceEqual([ini]), away.Message + " / " + backLive.Message);
            var afterLive = f.Service.SyncApplied(edited, inventory);
            Require(afterLive.Kind == LaunchSyncKind.Unchanged && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.EyeCalibrationLearnedPitch"] == "0.2", afterLive.Kind + ": " + afterLive.Message);
            Require(f.Service.RestoreOriginals().Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" });
        });
    }
}
