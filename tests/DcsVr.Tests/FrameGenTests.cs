using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Frame generation (OFXR): its settings and keys, the headset panel, frame limits and pacing.</summary>
static class FrameGenTests
{
    internal static (ControlService Service, string Options, string Autoexec, ApplyPlan Plan) PacingFixture(string name, VrProfile profile, bool missingCap = false, bool legacyCap = false)
    {
        var prefix = "pacing/" + name; var state = Path.Combine(root, prefix + "/state");
        var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture");
        var options = Make(prefix + "/options.lua", missingCap ? "options={graphics={Upscaling=\"DLSS\"},VR={enable=false}}" : Lua.Replace("maxFPS=89", "maxFPS=89, sync=true"));
        var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
        Make("pacing-provider/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "Never load this fixture");
        var autoexec = Path.Combine(root, prefix + "/autoexec.cfg"); if (legacyCap) AtomicFile.WriteText(autoexec, "-- legacy cap\nmax_fps = 35;");
        var service = new ControlService(root, state);
        var plan = new DeploymentPlanner(new(Path.Combine(root, "pacing-provider"), null, null)).Build(profile,
            new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, SteamVrRuntime = runtime }, service.ManagedRoot);
        return (service, options, autoexec, plan);
    }

    public static void Register()
    {
        Test("Optical flow checks only with NVIDIA frame generation (their fold is hidden otherwise)", () =>
        {
            var bad = new VrProfile { NvidiaFlowScale = 60, FlowPreset = (NvidiaFlowPreset)9 };
            bool Flow(VrProfile p) => ProfileValidation.Validate(p).Any(i => i.Code is "flow-scale" or "flow-preset");
            Require(Flow(bad with { FrameGen = FrameGeneration.Nvidia }), "NVIDIA: checked");
            Require(!Flow(bad with { FrameGen = FrameGeneration.FidelityFx }), "FidelityFX: not checked");
            Require(!Flow(bad with { FrameGen = FrameGeneration.Off }), "Off: not checked");
        });
        Test("The headset panel's corner is written for OFXR, upper right unless chosen (also for a profile saved without it)", () =>
        {
            Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia }).Contains("panel_position=upper_right"), "the default is where the panel always was");
            foreach (var (corner, name) in new[] { (PanelPosition.UpperLeft, "upper_left"), (PanelPosition.LowerRight, "lower_right"), (PanelPosition.LowerLeft, "lower_left") })
                Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, HeadsetPanelPosition = corner }).Contains("panel_position=" + name), corner.ToString());
            // The FPS counter keeps its own key: off does not move or hide the panel.
            var counterOff = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, ShowOverlay = false, HeadsetPanelPosition = PanelPosition.LowerLeft });
            Require(counterOff.Contains("\nposition=off") && counterOff.Contains("panel_position=lower_left"));
            var saved = JsonData.Serialize(new VrProfile { HeadsetPanelPosition = PanelPosition.LowerRight });
            Require(saved.Contains("\"headsetPanelPosition\": \"LowerRight\"") || saved.Contains("\"headsetPanelPosition\":\"LowerRight\""), "saved by name");
            Require(JsonData.Deserialize<VrProfile>(saved).HeadsetPanelPosition == PanelPosition.LowerRight && JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1}").HeadsetPanelPosition == PanelPosition.UpperRight);
        });
        Test("OFXR toggle configuration", () => { var ini = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.FidelityFx, ShowOverlay = false }); Require(ini.Contains("backend=fidelityfx")); Require(ini.Contains("position=off")); });
        Test("Panel color correction is written only with a color mode and only when set", () =>
        {
            var fix = new VrProfile { ColorMode = ColorMode.Fix };
            Require(!ConfigurationWriters.DcsQvCull(fix).Contains("PanelGamut"), "off: not written");
            Require(ConfigurationWriters.DcsQvCull(fix with { PanelGamut = 2 }).Contains("\nMode=1\nPanelGamut=2\n"), "half with Fix");
            Require(!ConfigurationWriters.DcsQvCull(new VrProfile { PanelGamut = 1 }).Contains("PanelGamut"), "no color mode: nothing to correct");
            Require(ProfileValidation.Validate(fix with { PanelGamut = 3 }).Any(i => i.Severity == IssueSeverity.Error), "out of range");
        });
        Test("Helmet symbols: migration, export, headset choices and byte-identical Off", () =>
        {
            var service = new ControlService(root, Path.Combine(root, "helmet/state"));
            var file = Make("helmet/flight.json", """{"schemaVersion":1,"id":"old","name":"Old","frameGen":"Nvidia"}""");
            var old = service.LoadProfile(file, imported: true);
            Require(old.FrameGenHelmetSymbols == HelmetSymbols.Best && JsonData.ProfileNode(old)["frameGenHelmetSymbols"]!.GetValue<string>() == "Best");
            Require(ProfilePresets.All.All(p => p.FrameGenHelmetSymbols == HelmetSymbols.Best));
            Require(ProfileValidation.Validate(old with { FrameGenHelmetSymbols = (HelmetSymbols)99 }).Any(i => i.Code == "framegen-helmet-symbols"));
            static string Hash(string ini) => Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(ini)));
            foreach (var choice in Enum.GetValues<HelmetSymbols>())
            {
                var saved = old with { FrameGenHelmetSymbols = choice };
                service.SaveProfile(saved, file);
                var plan = PacingFixture("helmet-" + choice, saved).Plan;
                var json = Encoding.UTF8.GetString(plan.Files.Single(x => x.Path.EndsWith("profile.json")).Content);
                // 0.7.7 refuses a key it does not know: the applied profile and an export name the choice only when it is not the default.
                Require(json == File.ReadAllText(file) && json.Contains("frameGenHelmetSymbols") == (choice != HelmetSymbols.Best) &&
                    JsonData.Deserialize<VrProfile>(json) == saved, "Export and reproducible profile keep the choice, and 0.7.7 opens them with Best");
                Require(!plan.LaunchEnvironment.ContainsKey("DCSVR_HELMET_HOTKEY"));
                Require(service.LoadProfile(file, keepDeveloper: false, imported: true, current: old with { FrameGenHelmetSymbols = HelmetSymbols.Off }).FrameGenHelmetSymbols == choice);
                Require(JsonData.Deserialize<VrProfile>($"{{\"frameGenHelmetSymbols\":\"{choice}\"}}").FrameGenHelmetSymbols == choice);
                foreach (var method in new[] { FrameGeneration.Nvidia, FrameGeneration.FidelityFx })
                foreach (var hud in new[] { false, true })
                {
                    var p = new VrProfile { FrameGen = method, FrameGenHelmetSymbols = choice, FrameGenHudSymbology = hud, FrameGenLowMemory = false };
                    var text = ConfigurationWriters.Ofxr(p);
                    var ini = IniFile.Parse(text);
                    var engineText = WithoutEvenLights(ConfigurationWriters.DcsQvCull(p));
                    var engine = IniFile.Parse(engineText);
                    Require(engine["Perception.SymbologyExport"] == "1");
                    Require(engine.GetValueOrDefault("Perception.SymbologyHelmetOnly") == (hud ? null : "1"));
                    Require(ini["ofxr.hud_symbology"] == "1");
                    Require(ini.GetValueOrDefault("ofxr.hud_helmet_whole") == (choice == HelmetSymbols.Off ? null : choice == HelmetSymbols.Best ? "1" : "0"));
                    Require(ini.GetValueOrDefault("ofxr.hud_helmet_pair_relative") == (choice == HelmetSymbols.Off ? null : "1"));
                    if (choice != HelmetSymbols.Off) continue;
                    // UTF-8 bytes from the unmodified 9c0dced3 writers, before the profile setting (and without the keys 0.8 added).
                    foreach (var added in new[] { "release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", method == FrameGeneration.Nvidia ? "flow_input_fill=1" : "flow_input_srgb=1",
                        "; A still HUD in front of a moving world stays still in the generated frames (NVIDIA path only).\nhud_fix=0" })
                    {
                        Require(text.Contains("\n" + added));
                        text = text.Replace("\n" + added, "");
                    }
                    text = text.Replace("\n; FidelityFX scales its flow input by this too, and its page has no such setting: always 50.", "");
                    Require(Hash(text) == (method == FrameGeneration.Nvidia
                        ? "710FBA9518556B29C3486D95BAC36D5E78E9941CF56222F9D2C6D5B929E23AAB"
                        : "42238739A53B5A05C36820EA50BCC2439207F2F633C6252983D1FCBF01108C3D"));
                    // 0.7.7 chooses one or three ShadowRecorderHelpers according to the CPU count.
                    var expectedEngine = (Environment.ProcessorCount <= 8, hud) switch
                    {
                        (true, true) => "CAA1A3358336BE3199F5A95F818EB2286C71A0A1624E54A0C93A5E085B554DDE",
                        (true, false) => "2F9FCFE65CF325C29830C9974FAB2D578669FDA763AF718DC87FBE04C0E246FD",
                        (false, true) => "FD9EA7B16466D02A8A218B7CAF9972E4293361FE715DCD4E0C4D09A3293E891A",
                        (false, false) => "BA74F8770FFB85DF83F8E88A3F465D7E317BCADACBBF79728B6E01B101AAAEE3"
                    };
                    Require(Hash(engineText) == expectedEngine, "Off must keep the original engine INI bytes");
                }
            }
            foreach (var p in new[] { new VrProfile(), old with { Desktop = true }, old with { FrameGenHelmetSymbologyOff = true } })
                Require(!ConfigurationWriters.Ofxr(p).Contains("hud_helmet_"));
        });
        Test("OFXR per-frame records only on request, with a larger log", () =>
        {
            var off = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia });
            var on = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, DiagnosticFrameRecords = true });
            Require(!off.Contains("frame_records") && off.Contains("max_file_mb=256\n"), "off: unchanged");
            Require(on.Contains("flush_each_event=0\nframe_records=1\n") && on.Contains("max_file_mb=1024\n"), "on");
            Require(off.Contains("\npipelined_deep_hold=1\nasync_arm=0\n") && ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenDeepPipeline = false }).Contains("\npipelined_deep_hold=0\n"), "the deep hold follows the smoothness buffer; async arm off");
            // GitHub #64: with frame generation the symbology layer runs for the helmet's symbols even with Sharp HUD off.
            Require(off.Contains("\nhud_symbology=1\n") && ConfigurationWriters.Ofxr(new VrProfile()).Contains("\nhud_symbology=0\n")
                && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, Desktop = true }).Contains("\nhud_symbology=0\n"), "symbology layer: the helmet's with frame generation in VR, none without");
            var hud = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true, DepthBoost = true, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
            Require(hud.UsesHudSymbology && ConfigurationWriters.Ofxr(hud).Contains("\nhud_symbology=1\n"), "HUD symbology on with the dual camera");
            // 0.7: without Depth boost too (the module hooks the overlay render point on its own), with the engine on or off.
            foreach (var p in new[] { hud with { DepthBoost = false }, hud with { Gaze = GazeMode.Fixed }, hud with { DepthBoost = false, EngineOptimizations = true }, new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true } })
            {
                var ini = ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
                Require(p.UsesHudSymbology && p.UsesEngineModule && ConfigurationWriters.Ofxr(p).Contains("\nhud_symbology=1\n") && ini.Contains("\nSymbologyExport=1\n") && ini.Contains("\nCockpitMaskExport=1\n")
                    && ini.Contains("\nCockpitTrueIpd=" + (p.UsesDepthBoost ? 1 : 0) + "\n"), "Sharp HUD without Depth boost: the export and the mask, the dual camera only with Depth boost");
            }
            Require(!ProfileValidation.Validate(hud with { DepthBoost = false }).Any(i => i.Code == "hud-symbology-needs"), "no Depth boost warning any more");
            Require(!(hud with { FrameGen = FrameGeneration.Off }).UsesHudSymbology && !(hud with { Desktop = true }).UsesHudSymbology, "only with frame generation in VR");
            // GitHub #64 R2 #1: the helmet layer's profile-file switch (the live A/B): off writes the pre-#64 files, and is only
            // written to the profile when set.
            var helmetOff = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenHelmetSymbologyOff = true };
            var helmetOffIni = ConfigurationWriters.DcsQvCull(helmetOff).ReplaceLineEndings("\n");
            Require(!helmetOff.UsesHelmetSymbology && !helmetOff.UsesSymbologyLayer && helmetOffIni.Contains("\nSymbologyExport=0\n") && !helmetOffIni.Contains("SymbologyHelmetOnly")
                && ConfigurationWriters.Ofxr(helmetOff).Contains("\nhud_symbology=0\n") && !JsonData.Serialize(new VrProfile()).Contains("frameGenHelmetSymbologyOff")
                && JsonData.Serialize(helmetOff).Contains("frameGenHelmetSymbologyOff"), "the helmet layer off: as before #64; the key in the profile only when set");
            Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenPipelinedDeepHold = true, FrameGenAsyncArm = true }).Contains("\npipelined_deep_hold=1\nasync_arm=1\n"));
            Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia }).Contains("\nparallel_eye_synthesis=0") && ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenParallelEyes = true }).Contains("\nparallel_eye_synthesis=1")
                && ConfigurationWriters.Ofxr(new() { FrameGenParallelEyes = true }).Contains("\nparallel_eye_synthesis=0") && !new VrProfile().FrameGenParallelEyes, "Both eyes at once: off by default, 1 only with frame generation");
            // OFXR 0104: the generated-frame quality options, each its own key, off by default, 1 only with NVIDIA frame generation.
            (string Key, Func<VrProfile, VrProfile> On)[] quality = [
                ("dcs_motion_sky_occlusion", p => p with { FrameGenSkyOcclusion = true }), ("nvidia_edge_choice", p => p with { FrameGenEdgeChoice = true }),
                ("dcs_motion_mask_band", p => p with { FrameGenMaskBand = true }), ("dcs_motion_hud_guard", p => p with { FrameGenHudGuard = true })];
            var nvidia = new VrProfile { FrameGen = FrameGeneration.Nvidia };
            foreach (var (key, turnOn) in quality)
            {
                Require(ConfigurationWriters.Ofxr(nvidia).Contains("\n" + key + "=0\n") && ConfigurationWriters.Ofxr(turnOn(nvidia)).Contains("\n" + key + "=1\n")
                    && ConfigurationWriters.Ofxr(turnOn(nvidia with { FrameGen = FrameGeneration.FidelityFx })).Contains("\n" + key + "=0\n"), key + ": off by default, 1 only with NVIDIA frame generation");
            }
            // Off, they are not in the profile file; on, they are (0.7.0 refuses keys it does not know: the test below checks a whole default profile).
            var qualitySaved = JsonData.Serialize(nvidia);
            Require(!qualitySaved.Contains("frameGenSkyOcclusion") && !qualitySaved.Contains("frameGenEdgeChoice") && !qualitySaved.Contains("frameGenMaskBand") && !qualitySaved.Contains("frameGenHudGuard"), qualitySaved);
            // They round-trip with developer options; since 0.7.4 (the page shows them to developers only) a pilot profile loads
            // them off (VrProfile.ForPilots), with or without the edge repair.
            var qualityOn = JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { DeveloperOptions = true, FrameGenSkyOcclusion = true, FrameGenEdgeChoice = true, FrameGenMaskBand = true, FrameGenHudGuard = true, FrameGenCover = true }));
            Require(qualityOn is { FrameGenSkyOcclusion: true, FrameGenEdgeChoice: true, FrameGenMaskBand: true, FrameGenHudGuard: true, FrameGenCover: true }, "the quality options round-trip when on, with developer options");
            var qualityAll = nvidia with { FrameGenSkyOcclusion = true, FrameGenEdgeChoice = true, FrameGenMaskBand = true, FrameGenHudGuard = true, FrameGenCover = true };
            foreach (var pilot in new[] { qualityAll, qualityAll with { EngineOptimizations = true, DlssImprovements = true } })
            {
                var loadedPilot = JsonData.Deserialize<VrProfile>(JsonData.Serialize(pilot));
                Require(loadedPilot is { FrameGenSkyOcclusion: false, FrameGenEdgeChoice: false, FrameGenMaskBand: false, FrameGenHudGuard: false, FrameGenCover: false }
                    && quality.All(q => ConfigurationWriters.Ofxr(loadedPilot).Contains("\n" + q.Key + "=0\n")) && ConfigurationWriters.Ofxr(loadedPilot).Contains("\ndcs_motion_cover=0\n"),
                    "a pilot profile loads them off and OFXR gets 0");
            }
            // OFXR 0128: the focus view's own MVs, off by default, 1 only with NVIDIA frame generation, in the profile only when on.
            Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion_focus=0\n") && ConfigurationWriters.Ofxr(nvidia with { FrameGenFocusMotion = true }).Contains("\ndcs_motion_focus=1\n")
                && ConfigurationWriters.Ofxr(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenFocusMotion = true }).Contains("\ndcs_motion_focus=0\n") && !new VrProfile().FrameGenFocusMotion
                && !qualitySaved.Contains("frameGenFocusMotion") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { FrameGenFocusMotion = true }))!.FrameGenFocusMotion, "dcs_motion_focus: off by default, 1 only with NVIDIA frame generation");
            // ... and the consumer turns on the engine's focus-view export it reads (motion contract revision 4), NVIDIA only.
            Require(!ConfigurationWriters.DcsQvCull(nvidia).Contains("CockpitMotionFocus=1") && ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true }).Contains("\nCockpitMotionFocus=1")
                && !ConfigurationWriters.DcsQvCull(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenFocusMotion = true }).Contains("CockpitMotionFocus=1")
                && !ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true }).Contains("CockpitMotionDepth=1"), "dcs_motion_focus brings the engine's CockpitMotionFocus, not the depth plane");
            // ... with the proven flag (gate P1 passed live), or OFXR refuses the focus views it pays for.
            Require(IniFile.Parse(ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true })).TryGetValue("Dev.CockpitMotionFocusAssumeJitterFree", out var proven) && proven == "1"
                && !ConfigurationWriters.DcsQvCull(nvidia).Contains("CockpitMotionFocusAssumeJitterFree") && !ConfigurationWriters.DcsQvCull(nvidia with { FgFocusMotionVectors = true }).Contains("CockpitMotionFocusAssumeJitterFree"),
                "the proven flag comes only with OFXR's focus-motion consumer");
            // The proven flag and the focus views' export agree on one condition (review L15): every frame generation, headset or
            // desktop, consumer and research option on or off: the flag only with the consumer, and never without the export.
            foreach (var gen in Enum.GetValues<FrameGeneration>())
                foreach (var desktop in new[] { false, true })
                    foreach (var consumer in new[] { false, true })
                        foreach (var research in new[] { false, true })
                        {
                            var p = nvidia with { FrameGen = gen, Desktop = desktop, FrameGenFocusMotion = consumer, FgFocusMotionVectors = research };
                            var engineIni = ConfigurationWriters.DcsQvCull(p);
                            var flag = engineIni.Contains("\nCockpitMotionFocusAssumeJitterFree=1");
                            Require(flag == (gen == FrameGeneration.Nvidia && !desktop && consumer) && flag == ConfigurationWriters.FocusMotionConsumer(p)
                                && (!flag || engineIni.Contains("\nCockpitMotionFocus=1")), $"focus-motion flag vs export: {gen} desktop={desktop} consumer={consumer} research={research}");
                        }
            // OFXR 0130: the aircraft cover, off by default, 1 only with NVIDIA frame generation, in the profile only when on.
            Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion_cover=0\n") && ConfigurationWriters.Ofxr(nvidia with { FrameGenCover = true }).Contains("\ndcs_motion_cover=1\n")
                && ConfigurationWriters.Ofxr(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenCover = true }).Contains("\ndcs_motion_cover=0\n") && !new VrProfile().FrameGenCover
                && !qualitySaved.Contains("frameGenCover") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { DeveloperOptions = true, FrameGenCover = true }))!.FrameGenCover, "dcs_motion_cover: off by default, 1 only with NVIDIA frame generation");
            // The occlusion fill of the 0.7.1 development builds (OFXR dcs_motion_occlusion_fill) is gone: never written.
            Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion=1\n") && !ConfigurationWriters.Ofxr(nvidia).Contains("occlusion_fill"), "no occlusion fill key");
            // Live mode compares settings one by one: the profile node has those saved only when set, at their defaults.
            var node = JsonData.ProfileNode(nvidia);
            Require(node["frameGenSkyOcclusion"]?.GetValue<bool>() == false && node["developerOptions"]?.GetValue<bool>() == false
                && JsonData.Serialize(JsonData.Deserialize<VrProfile>(node.ToJsonString())) == JsonData.Serialize(nvidia), "every setting in the node, the profile the same");
            Require(ControlService.ChangedSettings(nvidia with { FrameGenEdgeChoice = true, FrameGenHudGuard = true }, nvidia).Order().SequenceEqual(new[] { "frameGenEdgeChoice", "frameGenHudGuard" })
                && ControlService.ChangedSettings(nvidia, nvidia with { FrameGenSkyOcclusion = true }).SequenceEqual(["frameGenSkyOcclusion"]) && ControlService.ChangedSettings(nvidia, nvidia).Count == 0, "set and back off: a change each way");
        });
        Test("Triple frame generation writes the fork's triple_frame_gen and paces DCS at a third of the refresh", () =>
        {
            var triple = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 3, FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90 };
            Require(ConfigurationWriters.Ofxr(triple).Contains("triple_frame_gen=1") && ConfigurationWriters.Ofxr(triple with { FrameGenFactor = 2 }).Contains("triple_frame_gen=0"));
            Require(FramePacing.Multiplier(triple) == 3 && FramePacing.RequestedCap(triple) == 30 && FramePacing.Multiplier(triple with { FrameGen = FrameGeneration.Off }) == 1);
            Require(ProfileValidation.Validate(triple with { FrameGenFactor = 4 }).Any(i => i.Code == "framegen-factor"));
            var auto = triple with { FrameGenFactor = VrProfile.FrameGenAuto };
            Require(new VrProfile().FrameGenFactor == VrProfile.FrameGenAuto && ConfigurationWriters.Ofxr(auto).Contains("adaptive_frame_gen=1") && ConfigurationWriters.Ofxr(auto).Contains("triple_frame_gen=0") && ConfigurationWriters.Ofxr(triple).Contains("adaptive_frame_gen=0"));
            // Moving-edge solving (level 1) only where it measured better: Medium preset, one-way flow (the defaults).
            Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("nvidia_occlusion_aware=1")
                && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, FlowPreset = NvidiaFlowPreset.Fast }).Contains("nvidia_occlusion_aware=0")
                && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, BidirectionalFlow = true }).Contains("nvidia_occlusion_aware=0"));
            Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("cockpit_mask=1") && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("cockpit_depth=1"), "The cockpit mask and depth consumers are on with Framegen");
            Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("dcs_motion=1") && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.FidelityFx }).Contains("dcs_motion=0"), "DCS motion vectors on the NVIDIA path only");
            // Auto with frame generation only when needed (the default) asks DCS for the full refresh rate; without it, half.
            Require(FramePacing.Multiplier(auto) == 2 && FramePacing.RequestedCap(auto) == 90 && FramePacing.RequestedCap(auto with { FrameGenAdaptiveCadence = false }) == 45 && ProfileValidation.Validate(auto).All(i => i.Code != "framegen-factor"));
            Require(ConfigurationWriters.QuadViews(new VrProfile { QuadTurbo = true }).Contains("turbo_mode=1") && ConfigurationWriters.QuadViews(new VrProfile()).Contains("turbo_mode=0"));
            // Turbo and frame generation both pace the frames: with frame generation on, Turbo is written off and the choice is kept.
            foreach (var generator in new[] { FrameGeneration.Nvidia, FrameGeneration.FidelityFx })
            { var both = new VrProfile { QuadTurbo = true, FrameGen = generator }; Require(ConfigurationWriters.QuadViews(both).Contains("turbo_mode=0") && both.QuadTurbo && !both.UsesQuadTurbo, "Turbo is off with " + generator); }
            {
                var tracked = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia });
                Require(tracked.Contains("dcsvr_saccade_widening=1") && tracked.Contains("dcsvr_saccade_lead_ms=85") && tracked.Contains("dcsvr_gaze_deadzone=0.5") && tracked.Contains("dcsvr_saccade_max_extend=0.5"));
                var fixedGaze = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.Fixed });
                bool Line(string text, string line) => text.ReplaceLineEndings("\n").Split('\n').Any(l => l.Trim() == line);
                // With frame generation: the tail and the ease too, the lead the frame generation latency (55 / 85 ms), no hold, up to 0.5.
                Require(Line(tracked, "dcsvr_saccade_tail=1") && Line(tracked, "dcsvr_saccade_hold_ms=0") && Line(tracked, "dcsvr_lost_ease_ms=150"), "frame generation: the tail and the ease");
                var twoX = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 });
                Require(Line(twoX, "dcsvr_saccade_lead_ms=55") && Line(twoX, "dcsvr_saccade_hold_ms=0") && Line(twoX, "dcsvr_saccade_max_extend=0.5") && Line(twoX, "dcsvr_saccade_tail=1"));
                // Frame generation with the tail off: the values flown with it before the tail.
                var fgNoTail = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, QuadSaccadeTail = false, QuadLostGazeEase = false });
                Require(Line(fgNoTail, "dcsvr_saccade_tail=0") && Line(fgNoTail, "dcsvr_saccade_lead_ms=55") && Line(fgNoTail, "dcsvr_saccade_hold_ms=40") && Line(fgNoTail, "dcsvr_saccade_max_extend=0.35") && Line(fgNoTail, "dcsvr_lost_ease_ms=0"), "frame generation, tail off: the flown values");
                // Eye-tracked without frame generation: the tail with a 40 ms lead, no hold, up to 0.5, and the lost-gaze ease.
                var noFrameGen = ConfigurationWriters.QuadViews(new VrProfile());
                Require(Line(noFrameGen, "dcsvr_saccade_tail=1") && Line(noFrameGen, "dcsvr_saccade_end_speed=50") && Line(noFrameGen, "dcsvr_saccade_lead_ms=40") &&
                        Line(noFrameGen, "dcsvr_saccade_hold_ms=0") && Line(noFrameGen, "dcsvr_saccade_max_extend=0.5") && Line(noFrameGen, "dcsvr_lost_ease_ms=150"), "eye tracked without frame generation: the tail and the ease");
                // Each switch off: the keys of the filter before them.
                var noTail = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeTail = false });
                Require(Line(noTail, "dcsvr_saccade_tail=0") && Line(noTail, "dcsvr_saccade_lead_ms=25") && Line(noTail, "dcsvr_saccade_hold_ms=40") && Line(noTail, "dcsvr_saccade_max_extend=0.35"), "Stay ahead until your eyes land, off: the lead as before");
                var noLead = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeLead = false });
                Require(Line(noLead, "dcsvr_saccade_tail=0") && Line(noLead, "dcsvr_saccade_lead_ms=25"), "the tail follows Focus ahead of fast eye movements");
                Require(Line(ConfigurationWriters.QuadViews(new VrProfile { QuadLostGazeEase = false }), "dcsvr_lost_ease_ms=0"), "Slide back when tracking is lost, off: the jump");
                // A fixed focus is untouched: no gaze filter keys on, no edge match.
                Require(Line(fixedGaze, "dcsvr_saccade_widening=0") && Line(fixedGaze, "dcsvr_gaze_deadzone=0") && Line(fixedGaze, "dcsvr_saccade_tail=0") && Line(fixedGaze, "dcsvr_lost_ease_ms=0") &&
                        Line(fixedGaze, "dcsvr_saccade_lead_ms=25") && Line(fixedGaze, "dcsvr_saccade_hold_ms=40") && Line(fixedGaze, "dcsvr_saccade_max_extend=0.35") && Line(fixedGaze, "dcsvr_edge_match=0"), "a fixed focus has no gaze to filter");
                Require(new VrProfile() is { QuadSaccadeTail: true, QuadLostGazeEase: true, QuadEdgeMatch: false }, "the tail and the ease on by default, edge match off");
                // Computed values stay out of the draft comparison (a changed frame generation must not read as two more changes).
                var changed = ControlService.ChangedSettings(new VrProfile { FrameGen = FrameGeneration.Nvidia }, new VrProfile());
                Require(!changed.Contains("quadSaccadeHoldMs") && !changed.Contains("quadSaccadeMaxExtend") && !changed.Contains("quadSaccadeLeadMs"), string.Join(",", changed));
                var off = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeLead = false, QuadGazeStabilize = false });
                Require(Line(off, "dcsvr_saccade_widening=0") && Line(off, "dcsvr_gaze_deadzone=0") && Line(tracked, "dcsvr_gaze_deadzone=0.5"));
            }
            Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("focus_view_shape=2") && ConfigurationWriters.QuadViews(new VrProfile { QuadRoundFocus = false }).Contains("focus_view_shape=8"));
            Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("dcsvr_periphery_sharpen=0.3") && ConfigurationWriters.QuadViews(new VrProfile { QuadPeripheryContrast = 0 }).Split('\n').Any(l => l.Trim() == "dcsvr_periphery_sharpen=0"));
            Require(ProfileValidation.Validate(new VrProfile { QuadPeripheryContrast = 1.5 }).Any(i => i.Code == "quad-periphery-contrast"));
            Require(ConfigurationWriters.QuadViews(new VrProfile()).Split('\n').Any(l => l.Trim() == "dcsvr_shared_sharpening=1"), "one sharpened picture for both eyes (Quad Views 0046) in every profile");
            Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("dcsvr_sharpen_taper=1") && ConfigurationWriters.QuadViews(new VrProfile { QuadSharpenTaper = false }).Contains("dcsvr_sharpen_taper=0"));
            Require(ConfigurationWriters.QuadViews(new VrProfile()).Split('\n').Any(l => l.Trim() == "dcsvr_edge_match=0") && ConfigurationWriters.QuadViews(new VrProfile { QuadEdgeMatch = true }).Contains("dcsvr_edge_match=0.6"), "edge match off by default, 0.6 when on");
            // Soft focus edge is part of Hide the focus edge (Fine-tune): off with it, whatever its own switch says.
            Require(ConfigurationWriters.QuadViews(new VrProfile { QuadEdgeMatch = true, QuadHideFocusEdge = false }).Split('\n').Any(l => l.Trim() == "dcsvr_edge_match=0"), "edge match off while Hide the focus edge is off");
            // Quad Views 0035-0037 (focus edge when the eyes jump): off by default, written as set, live.
            static bool QLine(string text, string line) => text.Split('\n').Any(l => l.Trim() == line);
            var jumpOff = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked, QuadHideFocusEdge = false, QuadBandMatchColor = true, QuadEdgeMatch = true });
            Require(QLine(jumpOff, "dcsvr_edge_match=0") && QLine(jumpOff, "dcsvr_temporal_saccade_reset=1") && QLine(jumpOff, "dcsvr_gaze_glide_ms=0") && QLine(jumpOff, "dcsvr_focus_fade_in=0")
                && QLine(jumpOff, "dcsvr_band_match=0") && QLine(jumpOff, "dcsvr_band_match_color=0"), "Hide the focus edge off: Quad Views as before, whatever the parts say");
            var jumpDefault = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked });
            Require(new VrProfile().QuadHideFocusEdge && QLine(jumpDefault, "dcsvr_temporal_saccade_reset=0") && QLine(jumpDefault, "dcsvr_gaze_glide_ms=40") && QLine(jumpDefault, "dcsvr_focus_fade_in=2")
                && QLine(jumpDefault, "dcsvr_band_match=1") && QLine(jumpDefault, "dcsvr_band_match_color=0"), "Hide the focus edge on by default with the flown values (glide 40 ms, fade-in 2, history kept, band match 1)");
            var jumpOn = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked, QuadGazeGlideMs = 40, QuadFocusFadeIn = 2, QuadKeepHistoryOnSaccade = true, QuadBandMatch = .5, QuadBandMatchColor = true });
            Require(QLine(jumpOn, "dcsvr_temporal_saccade_reset=0") && QLine(jumpOn, "dcsvr_gaze_glide_ms=40") && QLine(jumpOn, "dcsvr_focus_fade_in=2")
                && QLine(jumpOn, "dcsvr_band_match=0.5") && QLine(jumpOn, "dcsvr_band_match_color=1"), "eye-jump options written as set");
            Require(QLine(ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.Fixed, QuadGazeGlideMs = 40 }), "dcsvr_gaze_glide_ms=0")
                && QLine(ConfigurationWriters.QuadViews(new VrProfile { QuadBandMatchColor = true, QuadBandMatch = 0 }), "dcsvr_band_match_color=0"), "no glide with a fixed focus; colour only with band match");
            Require(new[] { "dcsvr_temporal_saccade_reset", "dcsvr_gaze_glide_ms", "dcsvr_focus_fade_in", "dcsvr_band_match", "dcsvr_band_match_color" }
                .All(k => LiveSettings.IsLiveKey("settings.cfg", "exe:DCS." + k, "1", null)) && !LiveSettings.IsLiveKey("settings.cfg", "exe:DCS.dcsvr_band_match", "1", null, current07: false),
                "eye-jump keys apply live with a 0.7 Quad Views");
            Require(new[] { "quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor" }.All(n => LiveSettings.Find(n) is not null && LiveSettings.Live07.Contains(n)),
                "eye-jump settings are live fields (0.7 components)");
            Require(ProfileValidation.Validate(new VrProfile { QuadGazeGlideMs = 500 }).Any(e => e.Code == "quad-gaze-glide") && ProfileValidation.Validate(new VrProfile { QuadBandMatch = 2 }).Any(e => e.Code == "quad-band-match"), "eye-jump ranges validated");
            {
                // Periphery stability: off by default; on only with the bundled Quad Views in a VR flight; strength 0..1 -> 0..80 ms.
                bool Line(string text, string line) => text.ReplaceLineEndings("\n").Split('\n').Any(l => l.Trim() == line);
                var bundled = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
                Require(!new VrProfile().PeripheryStability && new VrProfile().PeripheryStabilityStrength == .5);
                Require(Line(ConfigurationWriters.QuadViews(bundled), "dcsvr_temporal=0") && Line(ConfigurationWriters.QuadViews(bundled), "dcsvr_temporal_tau_ms=40"));
                var on = bundled with { PeripheryStability = true };
                var onText = ConfigurationWriters.QuadViews(on);
                Require(on.UsesPeripheryStability && Line(onText, "dcsvr_temporal=1") && Line(onText, "dcsvr_temporal_ramp_deg=8") && Line(onText, "dcsvr_temporal_clip=1") && Line(onText, "dcsvr_temporal_debug=0"));
                Require(Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = 1 }), "dcsvr_temporal_tau_ms=80") && Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = 0 }), "dcsvr_temporal_tau_ms=0") && Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = .3 }), "dcsvr_temporal_tau_ms=24"));
                Require(Line(ConfigurationWriters.QuadViews(on with { Gaze = GazeMode.Fixed }), "dcsvr_temporal=1"), "a fixed focus is stabilised around its centre");
                foreach (var off in new[] { on with { QuadViews = QuadProvider.PimaxNative }, on with { QuadViews = QuadProvider.None }, on with { Desktop = true } })
                    Require(!off.UsesPeripheryStability && Line(ConfigurationWriters.QuadViews(off), "dcsvr_temporal=0"));
                Require(ProfileValidation.Validate(on with { PeripheryStabilityStrength = 1.5 }).Any(i => i.Code == "periphery-stability-strength" && i.Severity == IssueSeverity.Error));
                Require(ProfileValidation.Validate(on with { PeripheryStabilityStrength = double.NaN }).Any(i => i.Code == "periphery-stability-strength"));
                Require(!ProfileValidation.Validate(on).Any(i => i.Code.StartsWith("periphery-stability")));
                Require(ProfileValidation.Validate(on with { QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code == "periphery-stability-provider" && i.Severity == IssueSeverity.Warning));
                Require(!ProfileValidation.Validate(on with { Desktop = true }).Any(i => i.Code == "periphery-stability-provider"), "Optimizations only keeps the VR setting for later without a warning");
                Require(!ProfileValidation.Validate(on with { PeripheryStability = false, QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code.StartsWith("periphery-stability")));
            }
        });
        Test("The smoothness buffer writes OFXR's deep_pipeline in 2x, 3x and Auto, on unless the profile turns it off", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 };
            Require(p.FrameGenDeepPipeline && ConfigurationWriters.Ofxr(p).Contains("deep_pipeline=1"));
            var shallow = p with { FrameGenDeepPipeline = false };
            Require(ConfigurationWriters.Ofxr(shallow).Contains("deep_pipeline=0") && !ConfigurationWriters.Ofxr(shallow).Contains("deep_pipeline=1"));
            // OFXR fork patch 0007 applies deep_pipeline to 3x too, so the setting is written as chosen for every multiplier.
            foreach (var factor in new[] { 3, VrProfile.FrameGenAuto })
                Require(ConfigurationWriters.Ofxr(p with { FrameGenFactor = factor }).Contains("deep_pipeline=1") && ConfigurationWriters.Ofxr(shallow with { FrameGenFactor = factor }).Contains("deep_pipeline=0"), factor.ToString());
            // Profiles saved before the option existed keep the deeper pipeline they always had.
            Require(JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").FrameGenDeepPipeline);
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(shallow)) == shallow);
            // Any combination is valid: the fork runs 3X shallow whatever the setting says.
            Require(ProfileValidation.Validate(shallow with { FrameGenFactor = 3 }).Select(i => i.Code).SequenceEqual(ProfileValidation.Validate(p with { FrameGenFactor = 3 }).Select(i => i.Code)));
        });
        Test("The diagnostic overlay key reaches OFXR only with framegen and never clashes with the DLSS 5 key", () =>
        {
            Require(new VrProfile().DiagnosticOverlayKey == "Alt+Shift+F12" && NeuralHotkeys.Environment("Alt+Shift+F12") == "123:6");
            Require(NeuralHotkeys.Environment(null, NeuralHotkeys.DiagnosticDefault) == "123:6");
            Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "Alt+Shift+F12" }).Any(i => i.Code == "hotkey-conflict"));
            Require(ProfileValidation.Validate(new VrProfile { DiagnosticOverlayKey = "Scroll" }).Any(i => i.Code == "diagnostic-hotkey"));
            Require(ProfileValidation.Validate(new VrProfile()).All(i => i.Code is not ("hotkey-conflict" or "diagnostic-hotkey")));
        });
        Test("HUD fix: off by default, NVIDIA in the headset only, with Sharp HUD and Foveated frame generation too; its live switch", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia };
            string Ini(VrProfile x) => ConfigurationWriters.Ofxr(x).ReplaceLineEndings("\n");
            Require(!p.FrameGenHudFix && !p.UsesHudFix && Ini(p).Contains("\nhud_fix=0\n"), "off by default");
            var foveated = p with { FrameGenFoveated = true, QuadViews = QuadProvider.QuadViewsFoveated }; Require(foveated.UsesFoveatedFrameGen, "the foveated fixture");
            foreach (var with in new[] { p, p with { FrameGenHudSymbology = true }, foveated, foveated with { FrameGenHudSymbology = true } })
            {
                var on = with with { FrameGenHudFix = true };
                Require(on.UsesHudFix && Ini(on).Replace("\nhud_fix=1\n", "\nhud_fix=0\n") == Ini(with) && Ini(on) != Ini(with), "one key of the file, nothing else");
                Require(ConfigurationWriters.DcsQvCull(on) == ConfigurationWriters.DcsQvCull(with), "the engine module is not involved: Helmet symbols stay as chosen");
            }
            foreach (var not in new[] { p with { FrameGen = FrameGeneration.FidelityFx }, p with { FrameGen = FrameGeneration.Off }, p with { Desktop = true } })
                Require(!(not with { FrameGenHudFix = true }).UsesHudFix && Ini(not with { FrameGenHudFix = true }).Contains("\nhud_fix=0\n"), JsonData.Serialize(not));
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(p with { FrameGenHudFix = true })).FrameGenHudFix);
            Require(LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.hud_fix", "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.hud_fix", "1", null, hudFix: false) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.hud_fix", "1", null, nvidiaFlow: false));
            // The names the layer and the app agree on.
            string Layer(string file) => File.ReadAllText(Path.Combine(workspace, "native/ofxr/source", file));
            Require(Layer("src/common/embedded_control.cpp") is var control && control.Contains(LiveSettings.HudFixMarker) && control.Contains("hud_fix_teller.tell(") && Layer("include/xrfg/hud_fix_report.hpp").Contains("event(1282")
                && Layer("include/xrfg/implicit_layer.hpp").Contains("L\"hud_fix\""), "the layer's names");
        });
        Test("Joystick buttons (GitHub #71): joy:VVVV:PPPP:B for the headset panel and frame generation keys only", () =>
        {
            Require(NeuralHotkeys.TryParseJoystick("joy:044F:0402:5", out var b) && b == new JoystickButton(0x44F, 0x402, 5) && b.Code == "joy:044F:0402:5");
            Require(NeuralHotkeys.TryParseJoystick(" JOY:044f:b10a:32 ", out var b32) && b32.Code == "joy:044F:B10A:32" && NeuralHotkeys.Label("joy:044F:0402:5") == "Joystick button 5");
            foreach (var bad in new[] { "joy:44F:0402:5", "joy:044F:0402:0", "joy:044F:0402:33", "joy:044F-0402:5", "joy:044F:0402:", "joy:044F:0402:5x", "123:6", "Off", "" })
                Require(!NeuralHotkeys.TryParseJoystick(bad, out _), bad);
            // Keyboard values parse as before; a joystick value is not a keyboard key, so the keyboard-only parsers pass "0:0".
            Require(!NeuralHotkeys.TryParse("joy:044F:0402:5", out _) && NeuralHotkeys.Environment("joy:044F:0402:5") == "0:0");
            Require(NeuralHotkeys.EnvironmentWithJoystick("joy:044f:0402:5", "Off") == "joy:044F:0402:5" && NeuralHotkeys.EnvironmentWithJoystick("123:6", "Off") == "123:6" && NeuralHotkeys.EnvironmentWithJoystick(null, NeuralHotkeys.DiagnosticDefault) == "123:6");
            Require(NeuralHotkeys.Same("joy:044F:0402:5", "JOY:044f:0402:5") && !NeuralHotkeys.Same("joy:044F:0402:5", "joy:044F:0402:6") && !NeuralHotkeys.Same("joy:044F:0402:5", "123:6"));
            Require(NeuralHotkeys.Bound("joy:044F:0402:5", "Off") && !NeuralHotkeys.Bound("Off", "Off") && !NeuralHotkeys.Bound(null, "Off") && NeuralHotkeys.Bound(null, NeuralHotkeys.DiagnosticDefault));
            var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia };
            Require(ProfileValidation.Validate(fg with { DiagnosticOverlayKey = "joy:044F:0402:5" }).All(i => !i.Code.Contains("hotkey")), "the panel key takes a button");
            Require(ProfileValidation.Validate(fg with { FrameGenModeKey = "joy:044F:0402:6" }).All(i => !i.Code.Contains("hotkey")), "the frame generation key takes a button");
            Require(ProfileValidation.Validate(fg with { DiagnosticOverlayKey = "joy:044F:0402:5", FrameGenModeKey = "joy:044f:0402:5" }).Any(i => i.Code == "hotkey-conflict"), "one button, two keys");
            Require(ProfileValidation.Validate(fg with { FrameGenModeKey = "123:6" }).Any(i => i.Code == "hotkey-conflict"), "the panel's default key");
            Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, NeuralToggleKey = "joy:044F:0402:5" }).Count(i => i.Code == "neural-hotkey") == 1, "DLSS 5's key stays keyboard only");
            Require(ProfileValidation.Validate(new VrProfile { EngineOptimizations = true, EngineToggleKey = "joy:044F:0402:5" }).Any(i => i.Code == "engine-hotkey"));
            // A panel shown without frame generation counts a button as a key.
            Require(new VrProfile { HeadsetPanel = true, DiagnosticOverlayKey = "joy:044F:0402:5" }.UsesHeadsetPanel);
        });
        Test("Frame generation key and Native (GitHub #68): profile, OFXR keys, environment and DCS's frame limit", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, HeadsetRefreshHz = 90, FpsLimit = FpsLimitMode.MatchRefresh };
            Require(p.FrameGenModeKey == "Off" && !p.UsesFrameGenModeKey && !p.StartsNative, "off by default");
            var ini = ConfigurationWriters.Ofxr(p).ReplaceLineEndings("\n");
            Require(ini.Contains("native_frame_gen=0\n") && ini.Contains("adaptive_frame_gen=1\n"));
            // Native: generation set up as Auto (so it can resume), paused; DCS renders the full refresh rate.
            var native = p with { FrameGenFactor = VrProfile.FrameGenNative };
            ini = ConfigurationWriters.Ofxr(native).ReplaceLineEndings("\n");
            Require(ini.Contains("native_frame_gen=1\n") && ini.Contains("adaptive_frame_gen=1\n") && ini.Contains("triple_frame_gen=0\n") && ini.Contains("adaptive_cadence=1\n"), "Native's keys");
            Require(ConfigurationWriters.Ofxr(native with { FrameGenAdaptiveCadence = false }).Contains("adaptive_cadence=0"), "Only when needed as chosen");
            Require(ProfileValidation.Validate(native).All(i => i.Code != "framegen-factor"));
            Require(native.StartsNative && !native.UsesAdaptiveCadence && FramePacing.CapDivider(native) == 1 && FramePacing.Multiplier(native) == 1 && FramePacing.RequestedCap(native) == 90);
            Require(FramePacing.EffectiveLimit(native with { FpsLimit = FpsLimitMode.Preserve }) == FpsLimitMode.MatchRefresh, "Keep becomes Match refresh for Native");
            Require(!(native with { Desktop = true }).StartsNative && !(native with { FrameGen = FrameGeneration.Off }).StartsNative);
            // The key: read at launch through DCSVR_FG_HOTKEY; Match refresh then writes the full refresh rate, the mode's needs unchanged.
            var keyed = p with { FrameGenFactor = 2, FrameGenModeKey = "120:6" };
            Require(keyed.UsesFrameGenModeKey && FramePacing.CapDivider(keyed) == 2 && FramePacing.WrittenCapDivider(keyed) == 1 && FramePacing.RequestedCap(keyed) == 90 && FramePacing.RequestedCap(keyed with { FrameGenModeKey = "Off" }) == 45);
            Require(FramePacing.Describe(keyed).RequiredRenderedFps == 45, "what DCS must render still follows the mode");
            Require(!(keyed with { FrameGen = FrameGeneration.Off }).UsesFrameGenModeKey && !(keyed with { Desktop = true }).UsesFrameGenModeKey);
            // A custom limit below the refresh rate holds Native from the key: a warning says so.
            Require(FramePacing.Checks(keyed with { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45 }, new()).Any(c => c.Id == "fg-key-cap"));
            Require(FramePacing.Checks(keyed, new()).All(c => c.Id != "fg-key-cap"));
            Require(ProfileValidation.Validate(keyed with { EngineOptimizations = true, FrameGenModeKey = "120:3" }).Any(i => i.Code == "fg-mode-hotkey"), "the engine module's keys stay reserved");
            Require(ProfileValidation.Validate(keyed with { FrameGenModeKey = "75:0" }).Any(i => i.Code == "fg-mode-hotkey" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(keyed with { FrameGen = FrameGeneration.Off, FrameGenModeKey = "123:6", HeadsetPanel = true }).All(i => i.Code != "hotkey-conflict"), "unused: no clash");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(keyed with { FrameGenModeKey = "joy:044F:0402:3" })).FrameGenModeKey == "joy:044F:0402:3");
            // Live: native_frame_gen is a mode key; Native in or out only with an OFXR that has it.
            Require(LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.native_frame_gen", "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.native_frame_gen", "1", null, fgMode: false));
            Require(LiveSettings.FgNativeMarker == "OFXR_FgModeV1" && !LiveSettings.FgNativeInstalled(null) && LiveSettings.FgModeSwitchable(native));
        });
        Test("Recorded hotkeys: any key with modifiers as virtual-key:modifiers, legacy labels still work", () =>
        {
            Require(NeuralHotkeys.TryParse("123:5", out var k) && k == new Hotkey(0x7B, 5) && NeuralHotkeys.Label(k) == "Ctrl+Shift+F12" && NeuralHotkeys.Environment("123:5") == "123:5");
            Require(NeuralHotkeys.Same("Ctrl+Shift+F12", "123:5") && !NeuralHotkeys.Same("Ctrl+Shift+F12", "123:7"));
            Require(NeuralHotkeys.Label("101:2") == "Alt+Num 5" && NeuralHotkeys.Label("75:3") == "Ctrl+Alt+K" && NeuralHotkeys.Label("Off") == "Off" && NeuralHotkeys.Environment("0:0") == "0:0");
            foreach (var bad in new[] { "255:1", "12:8", "0:4", "a:1", "1:", ":1", "Scroll" }) Require(!NeuralHotkeys.TryParse(bad, out _) && NeuralHotkeys.Environment(bad) == "0:0", bad);
            // A modifier is needed unless the key works alone; modifier keys alone and Windows' own combinations are refused.
            Require(NeuralHotkeys.Problem(new(0x4B, 0)) is { } letter && letter.Contains("needs Ctrl, Alt or Shift"));
            Require(NeuralHotkeys.Problem(new(0x7B, 0)) is null && NeuralHotkeys.Problem(new(0x13, 0)) is null && NeuralHotkeys.Problem(new(0x91, 0)) is null);
            Require(NeuralHotkeys.Problem(new(0x11, 1)) is not null && NeuralHotkeys.Problem(new(0x73, 2)) is { } altF4 && altF4.Contains("Windows"));
            Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "75:0" }).Any(i => i.Code == "neural-hotkey" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "75:7" }).All(i => i.Severity != IssueSeverity.Error || !i.Code.Contains("hotkey")));
            // A DCS default binding is a warning, only while the key is in use; the shipped defaults are free in DCS.
            Require(NeuralHotkeys.IsDcsDefault(new(0x70, 0)) && NeuralHotkeys.IsDcsDefault(new(0x4C, 1)) && !NeuralHotkeys.IsDcsDefault(new(0x7B, 5)) && !NeuralHotkeys.IsDcsDefault(new(0x7B, 6)));
            Require(NeuralHotkeys.All.Values.All(v => !NeuralHotkeys.IsDcsDefault(new(v.VirtualKey, v.Modifiers))), "earlier menu choices are free in DCS");
            // DCS binds physical keys (US names); the warning follows the keyboard layout. On AZERTY the key in DCS's "Z" place
            // types W, "A" types Q, and "M" sits where US has ";": Ctrl+W there is DCS's Ctrl+Z, not Ctrl+W.
            var azerty = new Dictionary<int, int> { [0x10] = 'A', [0x11] = 'Z', [0x1E] = 'Q', [0x2C] = 'W', [0x27] = 'M', [0x32] = 0xBC };
            var us = NeuralHotkeys.DcsDefaultsForLayout(scan => scan switch { 0x10 => 'Q', 0x11 => 'W', 0x1E => 'A', 0x2C => 'Z', 0x27 => 0xBA, 0x32 => 'M', _ => scan + 0x1000 });
            var fr = NeuralHotkeys.DcsDefaultsForLayout(scan => azerty.TryGetValue(scan, out var vk) ? vk : scan + 0x1000);
            Require(NeuralHotkeys.DcsDefaults.Contains("90:1") && NeuralHotkeys.DcsDefaults.Contains("87:1"), "DCS binds Ctrl+Z and Ctrl+W (US)");
            Require(us.Contains("90:1") && fr.Contains("87:1") && NeuralHotkeys.IsDcsDefault(new('W', 1), fr), "DCS's Ctrl+Z is Ctrl+W on AZERTY");
            Require(NeuralHotkeys.DcsDefaults.Contains("77:2") && fr.Contains("188:2") && !fr.Contains("77:2"), "DCS's Alt+M is Alt+, on AZERTY");
            // Layout-independent keys (F-keys, navigation, numpad) stay as they are; unmapped keys are dropped.
            Require(fr.Contains("112:0") && fr.Contains("33:1") && fr.Contains("96:0") && fr.All(c => int.Parse(c.Split(':')[0]) < 0xFF));
            Require(NeuralHotkeys.DcsDefaultsForCurrentLayout().Contains("112:0"), "The current layout's list keeps F1");
            // The punctuation keys are named as the pilot's keyboard prints them (Italian here; the top bit marks a dead key).
            var italian = NeuralHotkeys.LayoutNames(vk => vk switch { 0xBA => 'è', 0xBB => '+', 0xC0 => 'ò', 0xDC => '\\', 0xDD => 0x80000000 | '^', 0xE2 => '<', _ => 0 });
            Require(italian[0xBA] == "È" && italian[0xC0] == "Ò" && italian[0xDD] == "^" && italian[0xE2] == "<" && italian[0xDC] == "\\" && !italian.ContainsKey(0xDF) && italian.Count == 6, string.Join(" ", italian));
            Require(NeuralHotkeys.LayoutNames(vk => vk == 0xE2 ? '\\' : 0u)[0xE2] == "\\ (102nd key)", "the key beside left Shift keeps its name where it prints the same as another");
            Require(NeuralHotkeys.LayoutNames().TryGetValue(0xBC, out var comma) && NeuralHotkeys.Label(new Hotkey(0xBC, 3)) == "Ctrl+Alt+" + comma && NeuralHotkeys.Label(new Hotkey(0x7B, 5)) == "Ctrl+Shift+F12", "this PC's layout");
            var dcsKey = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, NeuralToggleKey = "112:0" };
            Require(ProfileValidation.Validate(dcsKey).Any(i => i.Code == "neural-hotkey-dcs" && i.Severity == IssueSeverity.Warning && i.Message.StartsWith("F1 ")));
            Require(ProfileValidation.Validate(dcsKey with { NeuralRendering = false }).All(i => i.Code != "neural-hotkey-dcs"));
            // The same key in either spelling clashes; DeploymentPlanner passes recorded keys through unchanged.
            Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "123:6" }).Any(i => i.Code == "hotkey-conflict"));
            Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "Off", DiagnosticOverlayKey = "Off" }).All(i => i.Code != "hotkey-conflict"));
        });
        Test("Two in-flight keys that AltGr works at once are a warning: the same key, one with Alt and one with Ctrl and Alt", () =>
        {
            Require(NeuralHotkeys.AltGrWorksBoth(new(75, 2), new(75, 3)) && NeuralHotkeys.AltGrWorksBoth(new(75, 7), new(75, 6)), "with and without Shift, in either order");
            foreach (var (a, b) in new[] { ("75:2", "75:2"), ("75:2", "76:3"), ("75:2", "75:7"), ("75:0", "75:1"), ("75:4", "75:5"), ("75:1", "75:3"), ("0:0", "0:0") })
                Require(NeuralHotkeys.TryParse(a, out var x) && NeuralHotkeys.TryParse(b, out var y) && !NeuralHotkeys.AltGrWorksBoth(x, y), a + " and " + b);
            string[] Warnings(VrProfile p) => [.. ProfileValidation.Validate(p).Where(i => i.Code == "hotkey-conflict" && i.Severity == IssueSeverity.Warning).Select(i => i.Message)];
            var two = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "75:7", DiagnosticOverlayKey = "75:6" };
            Require(Warnings(two).SequenceEqual(["The DLSS 5 toggle (Ctrl+Alt+Shift+K) and the headset panel (Alt+Shift+K) both react to AltGr+Shift+K. Choose another key for one of them."]), string.Join("; ", Warnings(two)));
            // One of the menu's labels in earlier versions against the headset panel's default key, without the engine module, whose keys are its own.
            Require(Warnings(two with { EngineOptimizations = false, NeuralToggleKey = "Ctrl+Alt+Shift+F12", DiagnosticOverlayKey = NeuralHotkeys.DiagnosticDefault }).Single().Contains("AltGr+Shift+F12"), "a label of an earlier version");
            Require(Warnings(two with { NeuralRendering = false }).Length == 0 && Warnings(two with { DiagnosticOverlayKey = "joy:044F:0402:5" }).Length == 0 && Warnings(two with { NeuralToggleKey = "Off" }).Length == 0, "only two keys in use");
            // Each in-flight key is compared with each other one, and its message starts with the key that Checks then opens (conflictInfo in live.js).
            var all = two with { EngineOptimizations = true, PupilShift = true, DepthBoost = true, FarDepth = true, BinauralAudio = true, NeuralToggleKey = "Off", DiagnosticOverlayKey = "Off" };
            var keys = new (string Name, Func<VrProfile, string, VrProfile> Set)[]
            {
                ("DLSS 5 toggle", (p, k) => p with { NeuralToggleKey = k }), ("Engine Optimizations switch", (p, k) => p with { EngineToggleKey = k }), ("Pupil shift switch", (p, k) => p with { PupilShiftToggleKey = k }),
                ("Depth boost switch", (p, k) => p with { DepthBoostToggleKey = k }), ("Far depth switch", (p, k) => p with { FarDepthToggleKey = k }), ("color mode key", (p, k) => p with { ColorModeKey = k }),
                ("3D audio switch", (p, k) => p with { AudioToggleKey = k }), ("frame generation key", (p, k) => p with { FrameGenModeKey = k }), ("headset panel", (p, k) => p with { DiagnosticOverlayKey = k }),
            };
            Require(Warnings(all).Length == 0, "the defaults: " + string.Join("; ", Warnings(all)));
            for (var i = 0; i < keys.Length; i++)
                for (var j = i + 1; j < keys.Length; j++)
                    Require(Warnings(keys[j].Set(keys[i].Set(all, "75:7"), "75:6")) is [var message] && message.StartsWith($"The {keys[i].Name} (Ctrl+Alt+Shift+K) and the {keys[j].Name} (Alt+Shift+K) ", StringComparison.Ordinal), keys[i].Name + " and " + keys[j].Name);
        });
        Test("OFXR's lead at a fixed 2X (leader_lead_fixed, patch 0133) is written 0 by default, as 0.7.2 behaved, and 1 only from the profile file", () =>
        {
            // Review of the 0.7.3 candidate, layers finding 1: off until a flight shows a gain; no control in the app.
            foreach (var factor in new[] { 2, 3, VrProfile.FrameGenAuto })
                Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = factor }).Contains("\nleader_lead_fixed=0\n"), "off at " + factor);
            Require(!new VrProfile().FrameGenLeaderLeadFixed && JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").FrameGenLeaderLeadFixed == false);
            var on = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenLeaderLeadFixed = true });
            Require(on.Contains("\nleader_lead_fixed=1\n") && on.IndexOf("leader_lead_fixed=1", StringComparison.Ordinal) < on.IndexOf("[diagnostics]", StringComparison.Ordinal), "in the [ofxr] section");
            Require(!JsonData.Serialize(new VrProfile()).Contains("leaderLeadFixed", StringComparison.OrdinalIgnoreCase), "not in a profile file unless set");
        });
        Test("OFXR's sharp composition (sharp_composition, patch 0141) is written 0 by default and 1 only with foveated frame generation, from the profile file", () =>
        {
            var fov = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, FrameGenFoveated = true };
            Require(fov.UsesFoveatedFrameGen && !new VrProfile().FrameGenSharpComposition && JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").FrameGenSharpComposition == false);
            Require(ConfigurationWriters.Ofxr(fov).Contains("\nsharp_composition=0\n") && ConfigurationWriters.Ofxr(new VrProfile()).Contains("\nsharp_composition=0\n"), "off by default");
            var on = ConfigurationWriters.Ofxr(fov with { FrameGenSharpComposition = true });
            Require(on.Contains("\nsharp_composition=1\n") && on.IndexOf("sharp_composition=1", StringComparison.Ordinal) < on.IndexOf("[diagnostics]", StringComparison.Ordinal), "in the [ofxr] section");
            // A composed swapchain stays bilinear: not foveated, not NVIDIA, or frame generation off.
            foreach (var composed in new[] { fov with { FrameGenFoveated = false }, fov with { FrameGen = FrameGeneration.FidelityFx }, fov with { FrameGen = FrameGeneration.Off }, fov with { QuadViews = QuadProvider.PimaxNative } })
                Require(ConfigurationWriters.Ofxr(composed with { FrameGenSharpComposition = true }).Contains("\nsharp_composition=0\n"), "0 without foveated frame generation");
            Require(!JsonData.Serialize(fov).Contains("sharpComposition", StringComparison.OrdinalIgnoreCase) && JsonData.Serialize(fov with { FrameGenSharpComposition = true }).Contains("frameGenSharpComposition", StringComparison.Ordinal), "in a profile file only when set");
        });
        Test("The OFXR VRAM counter is off by default and written as diag_vram", () =>
        {
            Require(!new VrProfile().DiagnosticVram && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("\ndiag_vram=0"));
            var on = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, DiagnosticVram = true });
            Require(on.Contains("diag_vram=1") && on.IndexOf("diag_vram=1", StringComparison.Ordinal) < on.IndexOf("[diagnostics]", StringComparison.Ordinal), "in the [ofxr] section");
            Require(JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").DiagnosticVram == false);
        });
        Test("Low-memory frame generation: on by default, saved only when turned off, waits for DCS's next start, and the advice for a card short of memory names it where the foveated kind cannot run", () =>
        {
            var off = JsonData.Serialize(new VrProfile { FrameGenLowMemory = false });
            Require(new VrProfile().FrameGenLowMemory && off.Contains("\"frameGenLowMemory\"") && !JsonData.Deserialize<VrProfile>(off).FrameGenLowMemory && !JsonData.Serialize(new VrProfile()).Contains("LowMemory", StringComparison.OrdinalIgnoreCase), off);
            Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.composed_ring_textures", null, "1") && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.composed_ring_textures", "1", null), "read once per session");
            const long Gb = 1024L * 1024 * 1024; var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None, Runtime = RuntimeKind.Pimax }; var quest = fg with { Runtime = RuntimeKind.VirtualDesktop };
            Require(VramAdvice.IsShortForFrameGen(fg, 24 * Gb) && !VramAdvice.IsShortForFrameGen(fg, 32 * Gb) && VramAdvice.IsShortForFrameGen(quest, 16 * Gb) && !VramAdvice.IsShortForFrameGen(quest, 24 * Gb) && !VramAdvice.IsShortForFrameGen(fg, null), "where memory is short");
            Require(fg.UsesLowMemoryFrameGen && !(fg with { FrameGen = FrameGeneration.Off }).UsesLowMemoryFrameGen && ConfigurationWriters.Ofxr(fg).Contains("composed_ring_textures=1"), "on");
            Require(!(fg with { FrameGenLowMemory = false }).UsesLowMemoryFrameGen && !ConfigurationWriters.Ofxr(fg with { FrameGenLowMemory = false }).Contains("composed_ring_textures=1"), "turned off by the pilot");
            fg = fg with { FrameGenLowMemory = false };
            Require(VramAdvice.Lighter(fg).Contains("Low-memory frame generation") && !VramAdvice.Lighter(fg with { FrameGenLowMemory = true }).Contains("Low-memory")
                && !VramAdvice.Lighter(fg with { QuadViews = QuadProvider.QuadViewsFoveated }).Contains("Low-memory"), VramAdvice.Lighter(fg));
        });
        Test("Frame generation Fine-tune: developer-only since 0.7.4, a pilot profile loads them off; OFXR gets 0 while Canopy frame and aircraft trails runs", () =>
        {
            var fine = new VrProfile { FrameGen = FrameGeneration.Nvidia, EngineOptimizations = true, FrameGenSkyOcclusion = true, FrameGenCover = true, FrameGenHudGuard = true, FrameGenEdgeChoice = true, FrameGenMaskBand = true };
            string[] keys = ["dcs_motion_sky_occlusion", "nvidia_edge_choice", "dcs_motion_mask_band", "dcs_motion_hud_guard", "dcs_motion_cover"];
            bool AllOn(VrProfile p) => p.FrameGenSkyOcclusion && p.FrameGenCover && p.FrameGenHudGuard && p.FrameGenEdgeChoice && p.FrameGenMaskBand;
            bool AllOff(VrProfile p) => !p.FrameGenSkyOcclusion && !p.FrameGenCover && !p.FrameGenHudGuard && !p.FrameGenEdgeChoice && !p.FrameGenMaskBand;
            VrProfile Load(VrProfile p) => JsonData.Deserialize<VrProfile>(JsonData.Serialize(p));
            string Ini(VrProfile p) => ConfigurationWriters.Ofxr(p.ForLaunch()).ReplaceLineEndings("\n");
            bool Written(VrProfile p, int value) => keys.All(k => Ini(p).Contains($"\n{k}={value}\n"));
            var repair = fine with { DlssImprovements = true };
            Require(repair.UsesDlssEdgeRepair, "the edge repair runs");
            // A pilot profile (no developer options) loads them off, with or without the edge repair: OFXR gets 0.
            foreach (var p in new[] { fine, repair, fine with { DlssImprovements = true, DlssEdgeRepair = false }, fine with { DlssImprovements = true, EngineOptimizations = false } })
                Require(AllOff(p.ForPilots()) && AllOff(Load(p)) && Written(Load(p), 0) && Load(p).FrameGen == FrameGeneration.Nvidia, "a pilot profile loads them off, written 0");
            // The writer's rule is unchanged (VrProfile.UsesFrameGenFineTune): written as set while the edge repair does not run.
            Require(Written(fine, 1) && Written(fine with { DlssImprovements = true, DlssEdgeRepair = false }, 1) && Written(repair, 0)
                && (fine with { DlssImprovements = true, EngineOptimizations = false }).UsesDlssEdgeRepair && Written(fine with { DlssImprovements = true, EngineOptimizations = false }, 0),
                "OFXR gets them as set only while the edge repair does not run (also without Engine Optimizations)");
            var back = repair with { DlssEdgeRepair = false };
            Require(AllOn(back) && Written(back, 1), "the writer's rule: the edge repair off, written as set");
            // A developer profile is unchanged: written as chosen with the edge repair too.
            var dev = repair with { DeveloperOptions = true };
            Require(AllOn(Load(dev)) && dev.UsesFrameGenFineTune && Written(dev, 1) && Written(Load(dev), 1), "a developer keeps them, written as chosen");
            Require(Written(repair with { FrameGen = FrameGeneration.FidelityFx }, 0) && Written(fine with { FrameGen = FrameGeneration.FidelityFx }, 0), "NVIDIA only, as before");
            // Live mode's table of the keys writes what Ofxr writes.
            foreach (var p in new[] { fine, repair, dev, back, fine with { FrameGenCover = false } })
                Require(ConfigurationWriters.FineTuneValues(p, p.UsesFrameGenFineTune).All(kv => IniFile.Parse(Ini(p))[kv.Key] == kv.Value)
                    && ConfigurationWriters.FineTuneKeys.Select(k => k.Key[(k.Key.IndexOf('.') + 1)..]).Order().SequenceEqual(keys.Order()), "FineTuneKeys matches Ofxr");
        });
        foreach (var route in new[] { RuntimeKind.Pimax, RuntimeKind.SboysSteamVr })
        foreach (var mode in Enum.GetValues<FpsLimitMode>())
            Test($"{route} framegen {mode} cap applies and restores without quality changes", () =>
            {
                var p = new VrProfile { Id = "fps-" + route + "-" + mode, Runtime = route, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia,
                    FpsLimit = mode, HeadsetRefreshHz = 90, RenderedFpsCap = 47.5, DisableDcsVSync = mode != FpsLimitMode.Preserve, NeuralIntensity = .423456789 };
                var f = PacingFixture(route + "-" + mode, p); var original = File.ReadAllText(f.Options);
                var changes = f.Plan.Files.Single(file => file.Path == f.Options).LuaChanges!;
                // The profile uses frame generation only when needed (the default), so Keep writes the refresh rate too.
                Require(changes.Any(c => c.Path == "graphics.maxFPS"));
                var journal = f.Service.Apply(f.Plan); var lua = new LuaOptions(File.ReadAllText(f.Options));
                // Match refresh with Auto and frame generation only when needed (the defaults) is the full refresh rate.
                var expected = mode == FpsLimitMode.Preserve ? 90 : mode == FpsLimitMode.RuntimeHeadroom ? 300 : mode == FpsLimitMode.MatchRefresh ? 90 : 47.5;
                Require(FramePacing.PositiveNumber(lua.Get("graphics", "maxFPS")) == expected);
                Require(lua.Get("graphics", "sync") == (mode == FpsLimitMode.Preserve ? "true" : "false"));
                Require(f.Service.PrepareLaunchApplied().FileName.EndsWith("DCS.exe"));
                var saved = f.Plan.Files.Single(file => file.Path.EndsWith("profile.json")); Require(JsonData.Deserialize<VrProfile>(Encoding.UTF8.GetString(saved.Content)) == p);
                Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == original);
            });
        Test("Legacy profiles default to preserving all FPS controls", () =>
        {
            var p = JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}");
            Require(p.FpsLimit == FpsLimitMode.Preserve && !p.DisableDcsVSync);
        });
        Test("Disabling framegen removes the half-refresh cap", () =>
        {
            var p = new VrProfile { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90 };
            Require(FramePacing.RequestedCap(p) == 90 && FramePacing.RequestedCap(p with { FrameGen = FrameGeneration.FidelityFx, FrameGenFactor = 2 }) == 45);
            var f = PacingFixture("fg-off", p); var journal = f.Service.Apply(f.Plan); Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "90"); Require(f.Service.RestoreOriginals().Complete);
        });
        Test("Fractional refresh preserves half-rate precision", () => Require(FramePacing.RequestedCap(new() { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 89.5, FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 }) == 44.75));
        Test("FPS settings reject nonfinite rates and unrecognized modes", () =>
        {
            foreach (var p in new[] { new VrProfile { HeadsetRefreshHz = double.NaN }, new() { HeadsetRefreshHz = 49 }, new() { RenderedFpsCap = double.PositiveInfinity }, new() { RenderedFpsCap = 29 }, new() { FpsLimit = (FpsLimitMode)90 } })
                Require(ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error));
        });
        Test("FPS ceiling distinguishes fresh frames from the selected refresh", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 30, HeadsetRefreshHz = 90 };
            var plan = FramePacing.Describe(p); Require(plan.RequiredRenderedFps == 45 && plan.ConfiguredOutputCeiling == 60);
            Require(FramePacing.Checks(p, new()).Any(c => c.Id == "fps-under-target" && c.State == CheckState.Warning));
            Require(FramePacing.Describe(p with { RenderedFpsCap = 300 }).ConfiguredOutputCeiling == 90);
        });
        Test("Frame generation only when needed: default with Auto, adaptive_cadence and a full-refresh Match refresh", () =>
        {
            bool Cadence(VrProfile p, int on) => ConfigurationWriters.Ofxr(p).ReplaceLineEndings("\n").Split('\n').Contains("adaptive_cadence=" + on);
            var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia, HeadsetRefreshHz = 90 };
            Require(fg.FrameGenAdaptiveCadence && fg.FrameGenFactor == VrProfile.FrameGenAuto && fg.UsesAdaptiveCadence && Cadence(fg, 1), "default FG Nvidia Auto writes adaptive_cadence=1");
            Require(!(fg with { FrameGenFactor = 3 }).UsesAdaptiveCadence && Cadence(fg with { FrameGenFactor = 3 }, 0) && Cadence(fg with { FrameGenFactor = 2 }, 0), "a pinned 2× or 3× writes 0");
            Require(Cadence(fg with { FrameGenAdaptiveCadence = false }, 0), "the toggle off writes 0");
            // Stop generating (issue #17, OFXR 0070): cadence_preference 0 steady (the default), 1 balanced, 2 prefer refresh rate;
            // 0 whenever Only when needed is not in use, so the layer keeps its old rule there.
            bool Preference(VrProfile p, int value) => ConfigurationWriters.Ofxr(p).ReplaceLineEndings("\n").Split('\n').Contains("cadence_preference=" + value);
            Require(fg.FrameGenPassThrough == PassThroughPreference.Balanced && Preference(fg with { FrameGenPassThrough = PassThroughPreference.Steady }, 0) && Preference(fg with { FrameGenPassThrough = PassThroughPreference.Balanced }, 1)
                && Preference(fg with { FrameGenPassThrough = PassThroughPreference.PreferRefresh }, 2), "Stop generating writes cadence_preference");
            Require(Preference(fg with { FrameGenAdaptiveCadence = false }, 0) && Preference(fg with { FrameGenFactor = 2, FrameGenPassThrough = PassThroughPreference.PreferRefresh }, 0)
                && Preference(new VrProfile(), 0) && Preference(fg with { FrameGenPassThrough = (PassThroughPreference)9 }, 0), "cadence_preference is 0 without Only when needed or with an unknown value");
            // No cadence_one_wait key: the trial (fork patch 0074, flown 2026-11-11) put DCS behind the presenter and was removed.
            Require(!ConfigurationWriters.Ofxr(fg).Contains("cadence_one_wait", StringComparison.Ordinal), "The removed trial key is not written");
            Require(ProfileValidation.Validate(fg with { FrameGenPassThrough = (PassThroughPreference)9 }).Any(i => i.Code == "framegen-pass-through" && i.Severity == IssueSeverity.Error)
                && ProfileValidation.Validate(fg).All(i => i.Code != "framegen-pass-through"), "An unknown Stop generating value is an error");
            Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FrameGenPassThrough == PassThroughPreference.Balanced
                && JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"x\",\"name\":\"X\",\"frameGenPassThrough\":\"Balanced\"}").FrameGenPassThrough == PassThroughPreference.Balanced, "A profile saved before the option gets Steady; Balanced is kept");
            Require(VrProfile.PassThroughShare(PassThroughPreference.Steady) == 0.80 && VrProfile.PassThroughShare(PassThroughPreference.Balanced) == 1.10 && VrProfile.PassThroughShare(PassThroughPreference.PreferRefresh) == 1.25
                && FramegenShare.PassThroughLimitMs(90, PassThroughPreference.Balanced) == 12.2 && FramegenShare.PassThroughLimitMs(90, PassThroughPreference.PreferRefresh) == 13.9, "The estimate's limit per preference");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=2", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Preference: PassThroughPreference.PreferRefresh, PassThroughShare: 1.25, Cadence: true }
                && LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Preference: PassThroughPreference.Steady, PassThroughShare: 0.80 }, "The flight's preference comes from OFXR's cadence record");
            Require(!(fg with { Desktop = true }).UsesAdaptiveCadence && Cadence(fg with { Desktop = true }, 0) && Cadence(new VrProfile(), 0), "Desktop and frame generation off write 0");
            var match = fg with { FpsLimit = FpsLimitMode.MatchRefresh };
            Require(FramePacing.CapDivider(match) == 1 && FramePacing.RequestedCap(match) == 90 && FramePacing.RequestedCap(match with { FrameGenAdaptiveCadence = false }) == 45, "Match refresh = refresh with cadence, refresh/2 without");
            var plan = FramePacing.Describe(match);
            Require(plan.RequiredRenderedFps == 90 && plan.ConfiguredOutputCeiling == 90 && plan.CapDescription.StartsWith("The full refresh rate; generated frames only", StringComparison.Ordinal) && plan.Note.StartsWith("Calculated, not measured", StringComparison.Ordinal));
            Require(FramePacing.Checks(match, new()).All(c => c.Id is not ("adaptive-cadence-cap" or "fps-under-target")), "Match refresh needs no frame limit check");
            // Keep with frame generation only when needed sets the refresh rate (DCS's own 45 would keep frames always generated);
            // without it, Keep leaves DCS's own limit.
            var preserve = fg with { FpsLimit = FpsLimitMode.Preserve };
            var inventory = new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["graphics.maxFPS"] = "45" } };
            var checks = FramePacing.Checks(preserve, inventory);
            Require(FramePacing.EffectiveLimit(preserve) == FpsLimitMode.MatchRefresh && FramePacing.RequestedCap(preserve) == 90 && FramePacing.Describe(preserve, inventory).DcsCap == 90
                && checks.All(c => c.Id is not ("adaptive-cadence-cap" or "fps-under-target")), "Keep with cadence writes the refresh rate, no check");
            var keepNoCadence = preserve with { FrameGenAdaptiveCadence = false };
            Require(FramePacing.RequestedCap(keepNoCadence) is null && FramePacing.Describe(keepNoCadence, inventory).DcsCap == 45, "Keep without cadence keeps DCS's own limit");
            Require(FramePacing.Checks(keepNoCadence, inventory).All(c => c.Id != "adaptive-cadence-cap"), "no cadence check without cadence");
            Require(FramePacing.Checks(fg with { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, new()).Any(c => c.Id == "adaptive-cadence-cap"), "a custom limit below the refresh rate too");
            // An old profile.json without the field loads with the new default; an explicit false stays false.
            Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FrameGenAdaptiveCadence
                && !JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"x\",\"name\":\"X\",\"frameGenAdaptiveCadence\":false}").FrameGenAdaptiveCadence);
        });
        Test("Preflight flags legacy caps and desktop VSync", () =>
        {
            var checks = FramePacing.Checks(new() { FrameGen = FrameGeneration.Nvidia },
                new() { AutoexecPath = "autoexec.cfg", AutoexecMaxFps = "35", DcsSettings = new Dictionary<string, string> { ["graphics.sync"] = "true" }, LimiterProcesses = ["RTSS"] });
            foreach (var id in new[] { "autoexec-pacing", "dcs-vsync" }) Require(checks.Single(c => c.Id == id).State == CheckState.Warning);
            Require(checks.Single(c => c.Id == "external-limiters").Detail.Contains("Running: RTSS"));
        });
        Test("Autoexec inspection reads plain caps and never executes commands", () =>
        {
            Require(FramePacing.ReadAutoexec("-- comment\nmax_fps=35;") == ("35", false));
            Require(FramePacing.ReadAutoexec("-- max_fps=35\n") == (null, false));
            Require(FramePacing.ReadAutoexec("os.execute('never execute'); max_fps=35") == (null, true));
            Require(FramePacing.ReadAutoexec("max_fps = calculate_rate()") == (null, true));
            Require(FramePacing.ReadAutoexec("HUD_MFD_after_DLSS = true") == (null, false));
            // The HUD advice line next to a frame cap, also in its dotted form: both read, the cap still found.
            Require(FramePacing.ReadAutoexec("max_fps = 90\nHUD_MFD_after_DLSS = true") == ("90", false) && FramePacing.ReadAutoexec("options.graphics.HUD_MFD_after_DLSS = true\nmax_fps=72") == ("72", false));
            Require(FramePacing.ReadAutoexec("--[[\nmax_fps = 30\n--]]\n") == (null, false) && FramePacing.ReadAutoexec("--[==[ max_fps = 30 ]==] max_fps = 45") == ("45", false), "block comments");
            Require(FramePacing.ReadAutoexec("name = \"a--b\"\nmax_fps = 60") == ("60", false), "-- inside a string is no comment");
            Require(FramePacing.Checks(new(), new() { AutoexecPath = "autoexec.cfg" }).Single(c => c.Id == "autoexec-pacing").State == CheckState.Pass);
        });
        Test("FPS cap insertion restores absent cap and VSync fields", () =>
        {
            var f = PacingFixture("missing-fields", new() { FpsLimit = FpsLimitMode.Custom, DisableDcsVSync = true }, missingCap: true); var before = File.ReadAllText(f.Options);
            var journal = f.Service.Apply(f.Plan); Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "45"); Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == before);
        });
        Test("Saved launch rejects owned FPS edits; Back to stock DCS keeps the pilot's new cap and the rest", () =>
        {
            var f = PacingFixture("edited-cap", new() { FpsLimit = FpsLimitMode.Custom }); f.Service.Apply(f.Plan);
            AtomicFile.WriteText(f.Options, new LuaOptions(File.ReadAllText(f.Options)).Set(["graphics", "maxFPS"], 61).Replace("-- preserve comment", "-- user"));
            Throws<IOException>(() => f.Service.PrepareLaunchApplied()); Require(f.Service.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "61" && File.ReadAllText(f.Options).Contains("-- user"));
        });
        foreach (var exists in new[] { false, true })
            Test("Saved launch rejects " + (exists ? "edited" : "new") + " legacy pacing file", () =>
            {
                var f = PacingFixture("autoexec-" + exists, new(), legacyCap: exists); var journal = f.Service.Apply(f.Plan);
                if (exists) Require(File.ReadAllText(f.Autoexec) == "-- legacy cap\nmax_fps = 35;");
                AtomicFile.WriteText(f.Autoexec, "max_fps=20;"); Throws<IOException>(() => f.Service.PrepareLaunchApplied());
                Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Autoexec) == "max_fps=20;");
            });
        Test("The in-headset panel without frame generation loads OFXR only to draw it: no generation, no D3D11 bridge", () =>
        {
            var panelOnly = new VrProfile { FrameGen = FrameGeneration.Off, HeadsetPanel = true };
            Require(panelOnly.UsesHeadsetPanel && !new VrProfile { FrameGen = FrameGeneration.Off }.UsesHeadsetPanel && new VrProfile { FrameGen = FrameGeneration.Nvidia }.UsesHeadsetPanel, "who gets the panel");
            Require(!(panelOnly with { Desktop = true }).UsesHeadsetPanel, "never on a monitor");
            var ini = ConfigurationWriters.Ofxr(panelOnly with { ShowOverlay = true }).ReplaceLineEndings("\n");
            Require(ini.Contains("enabled=0\n") && ini.Contains("d3d11_bridge=0\n") && ini.Contains("position=off"), "pass-through OFXR: " + ini);
            var generating = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).ReplaceLineEndings("\n");
            Require(generating.Contains("enabled=1\n") && generating.Contains("d3d11_bridge=1\n"), "frame generation unchanged");
            Require(ProfileValidation.Validate(panelOnly with { DiagnosticOverlayKey = "Ctrl+Alt+F11" }).Any(i => i.Code.StartsWith("diagnostic-hotkey", StringComparison.Ordinal)), "the panel key is checked without frame generation too");
            Require(ini.Contains("logging_enabled=0\n") && ini.Contains("visibility_mask=0\n"), "no flight log, no visibility mask for the panel alone");
            Require(generating.Contains("logging_enabled=1\n") && generating.Contains("visibility_mask=1\n"), "frame generation keeps them");
            Require(!(panelOnly with { DiagnosticOverlayKey = "0:0", DiagnosticOverlayAtStart = false }).UsesHeadsetPanel && (panelOnly with { DiagnosticOverlayKey = "0:0", DiagnosticOverlayAtStart = true }).UsesHeadsetPanel, "a panel that can never show loads nothing");
            Require(ProfileValidation.Validate(panelOnly with { NeuralRendering = true, NeuralRuntimePath = "x.dll", NeuralToggleKey = NeuralHotkeys.DiagnosticDefault }).Any(i => i.Code == "hotkey-conflict"), "DLSS 5 and the panel cannot share a key without frame generation either");
        });
    }
}
