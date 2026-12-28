using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The focus area: Pimax Play's values and presets, conversions, offsets and the profile's own values.</summary>
static class FocusAreaTests
{
    public static void Register()
    {
        Test("Software coverage cap is explicit and does not change profile values", () =>
        {
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = 1, FoveaHeight = 1 };
            Require(ProfileValidation.Validate(p).Any(i => i.Code == "quad-coverage-cap")); Require(p.FoveaWidth == 1 && p.FoveaHeight == 1);
        });
        Test("Profiles without quality fields get the default quality values", () =>
        {
            var p = JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}");
            Require(p.QuadFocusScale == 1.125 && p.PeripheralScale == .19 && p.FoveaWidth == .57 && p.FoveaHeight == .34 && p.QuadSharpening == .7 && p.QuadEdgeBlend == .2 && p.FlowPreset == NvidiaFlowPreset.Medium && !p.BidirectionalFlow);
        });
        Test("Custom quality controls target supported provider fields", () =>
        {
            var p = new VrProfile { QuadFocusScale = 1.25, QuadSharpening = .45, QuadEdgeBlend = .15, FlowPreset = NvidiaFlowPreset.Slow, BidirectionalFlow = true, NvidiaFlowScale = 100 };
            var quad = ConfigurationWriters.QuadViews(p); var flow = ConfigurationWriters.Ofxr(p);
            Require(quad.Contains("focus_multiplier=1.25") && quad.Contains("sharpen_focus_view=0.45") && quad.Contains("smoothen_focus_view_edges=0.15") && quad.Contains("focus_view_shape=2"));
            Require(flow.Contains("nvidia_preset=slow") && flow.Contains("nvidia_bidirectional=1") && flow.Contains("nvidia_input_scale=100"));
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(p)) == p);
        });
        Test("The headset's picture is as fine as a focus above 100 %, wherever it is composed (GitHub #94)", () =>
        {
            var vd = new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true, QuadFocusScale = 1.55 };
            Require(ConfigurationWriters.QuadViews(vd).Contains("stereo_output_multiplier=1.55\n") && ConfigurationWriters.Ofxr(vd).Contains("\nfoveated_single_layer_scale=155"), "the focus area's");
            Require(!ConfigurationWriters.Ofxr(vd with { FrameGenFoveated = false }).Contains("foveated_single_layer_scale"), "Quad Views composes it itself");
            foreach (var same in new[] { vd with { QuadFocusScale = 1 }, vd with { QuadFocusScale = .8 } })
                Require(ConfigurationWriters.QuadViews(same).Contains("stereo_output_multiplier=1\n") && !ConfigurationWriters.Ofxr(same).Contains("foveated_single_layer_scale"), "never below the headset's own size");
            foreach (var other in new[] { vd with { MetaLink = true }, vd with { Runtime = RuntimeKind.Pimax }, vd with { Runtime = RuntimeKind.SboysSteamVr }, vd with { Runtime = RuntimeKind.SboysSteamVr, SteamVrHeadset = true } })
                Require(ConfigurationWriters.QuadViews(other).Contains("stereo_output_multiplier=1.55\n") && ConfigurationWriters.Ofxr(other).Contains("\nfoveated_single_layer_scale=155"), "every headset: " + other.Runtime);
            Require(ConfigurationWriters.Ofxr(vd with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = .8 }).Contains("\nfoveated_single_layer_scale=80"), "a smaller one of the pilot's own");
        });
        Test("Picture for the headset: Recommended saves memory only where normal frame generation needs a lot of it", () =>
        {
            const long Gb = 1024L * 1024 * 1024; var normal = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = false, FrameGenLowMemory = false, QuadFocusScale = 1.25, FoveaSource = FoveaSource.Profile };
            var quest = normal with { Runtime = RuntimeKind.VirtualDesktop };
            foreach (var (name, p, card, want) in new (string, VrProfile, long?, double)[]
            {
                ("Pimax, normal", normal, 32 * Gb, 1), ("Pimax, 24 GB, low-memory", normal with { FrameGenLowMemory = true }, 24 * Gb, 1), ("Pimax, low-memory", normal with { FrameGenLowMemory = true }, 32 * Gb, 1.25), ("Pimax, foveated", normal with { FrameGenFoveated = true }, 32 * Gb, 1.25),
                ("Pimax, none", normal with { FrameGen = FrameGeneration.Off }, 16 * Gb, 1.25), ("Quest, normal", quest, 24 * Gb, 1.25), ("Quest, 16 GB", quest, 16 * Gb, 1), ("Quest, card unknown", quest, null, 1.25),
                ("as the focus area", normal with { HeadsetPicture = HeadsetPictureSize.FocusArea }, 16 * Gb, 1.25), ("own", normal with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = 1.1 }, 32 * Gb, 1.1),
                ("own, above the focus area", normal with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = 2 }, 32 * Gb, 1.25), ("own, below 100 %", normal with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = .7 }, 32 * Gb, .7),
            })
                Require(Math.Abs(HeadsetPicture.Scale(p, card) - want) < 1e-9, $"{name}: {HeadsetPicture.Scale(p, card)}");
            Require(!JsonData.Serialize(new VrProfile()).Contains("headsetPicture", StringComparison.OrdinalIgnoreCase) && JsonData.Deserialize<VrProfile>(JsonData.Serialize(normal with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = .9 })) is { HeadsetPicture: HeadsetPictureSize.Custom, HeadsetPictureScale: .9 }, "saved only when changed");
            Require(ProfileValidation.Validate(normal with { HeadsetPictureScale = .5 }).Any(i => i.Code == "headset-picture-scale") && ProfileValidation.Validate(normal with { HeadsetPicture = (HeadsetPictureSize)9 }).Any(i => i.Code == "headset-picture"), "refused");
        });
        Test("Picture for the headset: the estimated video memory agrees with what the flights measured", () =>
        {
            const long Card = 32L * 1024 * 1024 * 1024; (int, int)? pimax = (5424, 5356);
            var normal = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = false, FrameGenLowMemory = false, QuadFocusScale = 1.25, FoveaWidth = .3, FoveaHeight = .3, PeripheralScale = .2, FoveaSource = FoveaSource.Profile };
            HeadsetPictureEstimate Of(VrProfile p) => HeadsetPicture.Estimate(p, pimax, Card)!;
            var all = Of(normal with { HeadsetPicture = HeadsetPictureSize.FocusArea }); var held = Of(normal);
            Require(all is { Width: 6780, Height: 6695 } && Math.Abs(all.Gigabytes - 10.7) < .5 && held is { Width: 5424, Scale: 1 } && all.GigabytesAt100 == held.Gigabytes, $"125%: 10.7 GB seen, {all.Gigabytes} estimated");
            Require(Math.Abs(held.Gigabytes - Of(normal with { FrameGenLowMemory = true }).GigabytesAt100 - 4.2) < .3, "Low-memory: 4.2 GB less (round 20261224-0607)");
            Require(Math.Abs(held.Gigabytes - Of(normal with { FrameGenFoveated = true }).GigabytesAt100 - 5.5) < .5, "foveated: 5.5 GB less (rounds 20261222-0850 and 20261224-0607)");
            Require(HeadsetPicture.Estimate(normal, null, Card) is null && HeadsetPicture.Estimate(normal with { QuadViews = QuadProvider.None }, pimax, Card) is null && HeadsetPicture.Estimate(normal with { Desktop = true }, pimax, Card) is null, "nothing to say");
        });
        Test("Invalid quality controls cannot be deployed", () =>
        {
            var invalid = new[] { new VrProfile { QuadFocusScale = double.NaN }, new VrProfile { QuadFocusScale = 2.01 }, new VrProfile { QuadSharpening = -1 },
                new VrProfile { QuadEdgeBlend = .51 }, new VrProfile { FrameGen = FrameGeneration.Nvidia, FlowPreset = (NvidiaFlowPreset)99 } };
            foreach (var p in invalid) Require(ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error));
        });
        Test("In Quick mode the focus is the percentage Pimax Play shows", () =>
        {
            // Quick 33 %: the runtime stores 0.33 per side; the focus is 0.33 × 0.33 of the view (Pimax's own runtime renders 0.67).
            var quick = PimaxFovea.Read(Make("pimax-quick/global.json", PimaxJson(0, .33, .33, .33, .33)))!;
            Require(quick.Mode == "Quick" && Math.Abs(quick.Converted.Width - .33) < 1e-9 && Math.Abs(quick.Converted.Height - .33) < 1e-9 && quick.Converted.FocusScale == 1.125 && !quick.Converted.Asymmetric && !quick.Converted.Clamped);
            // The user's Pimax Play 2026-10 page: Quick 25 %, Center 120 %, Peripheral 15 % → 0.25 × 0.25 at 1.2, periphery 0.15 (0.1486 clamped).
            var user = PimaxFovea.Read(Make("pimax-user/global.json", PimaxJson(0, .25, .25, .25, .25, gaze: .28, periphery: .1414)))!;
            Require(user.Play.CenterResolution == 120 && user.Play.PeripheralResolution == 15 && user.Converted.Width == .25 && user.Converted.Height == .25 && Math.Abs(user.Converted.FocusScale - 1.2) < 1e-9 && user.Converted.PeripheralScale == .15, user.Play.Short);
            Require(PimaxPlayUnits.FocusPixels(5424, .25, 1.2) == 1628 && PimaxPlayUnits.FocusPixels(5356, .25, 1.2) == 1606);
            // Without saved per-side values the Quick sliders are used; the stale runtime_*_fov_scale pair (0.26/0.37) never is.
            var sliders = PimaxFovea.Read(Make("pimax-sliders/global.json", "{\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1919,\"runtime_quadviews_horizontal_fov_scale\":0.26,\"runtime_quadviews_vertical_fov_scale\":0.37,\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":0.33,\"piplay_quadviews_quick_vertical_gaze_fov_scale\":0.33}"))!;
            // Without a transition key Pimax Play shows Linear, so the transition is on.
            Require(sliders.FromQuickSliders && Math.Abs(sliders.Converted.Width - .33) < 1e-9 && sliders.Converted.Transition && sliders.Play.TransitionMode == "Linear" && sliders.Mismatch is null);
            // A focus larger than the bundled provider's 90 % cap is capped and reported in Pimax Play's units.
            var wide = PimaxFovea.Read(Make("pimax-wide/global.json", PimaxJson(0, .95, .95, .95, .95)))!;
            Require(wide.Converted.Clamped && wide.Converted.Width == .9 && Math.Abs(wide.Converted.Height - .9) < 1e-9 && Math.Abs(wide.Converted.RequestedWidth - .95) < 1e-9);
            Require(PimaxFovea.CapNote(wide) is { } cap && cap.Contains("Horizontal FOV is 95% and Vertical FOV is 95%") && cap.Contains("so it renders 90%") && PimaxFovea.Notes(wide).Contains(cap) && PimaxFovea.CapNote(quick) is null);
            Require(PimaxFovea.Read(Path.Combine(root, "pimax-missing.json")) is null && PimaxFovea.Read(Make("pimax-bad/global.json", "{\"runtime_quadviews_gaze_resolution_scale\":\"x\"}")) is null);
        });
        Test("A Pimax Quad View preset is not read as Custom values (issue 19, Pimax EVO 2.0)", () =>
        {
            // Pimax EVO 2.0 on a preset (Quality, level 2) rewrites the Custom page's runtime_* values at start-up (Fine 33/10 · 33/33,
            // Center 175%): read as Custom they gave a 0.43 × 0.67 focus at 1.75× (5166×7586 per eye at 6812×6502), ~90% of stereo.
            string Evo(int? level) => PimaxJson(0, .6666667, .2, .6666667, .6666667, gaze: .5, periphery: .09, transition: 0).TrimEnd('}')
                + (level is { } l ? ",\"runtime_quadviews_rendering_level\":" + l : "") + "}";
            var quality = PimaxFovea.Read(Make("pimax-preset/global.json", Evo(2)))!;
            Require(quality.Preset && !quality.Unreadable && quality.Measured == PimaxPresets.Quality && quality.PresetName == "Quality" && quality.Short == "preset Quality" && quality.Mismatch is null);
            // A known preset is rendered as measured on Pimax's own Quad Views (PimaxPresets), not with the Custom page's saved values and
            // no longer with the profile's own (until 0.6.6: "built into Pimax and saved nowhere").
            Require(PimaxFovea.Summary(quality) == "Pimax · Quad View preset Quality: focus 33% × 33% of the view with eye tracking, 46% × 45% of the view fixed, center 1.225×, periphery 0.32×." && PimaxFovea.Notes(quality).Count == 2
                && PimaxFovea.Notes(quality)[1] == "Pimax's Quad View preset is Quality. Bundled Quad Views gives it the same focus size: with eye tracking a focus 33% × 33% of the view, with a fixed focus 46% × 45% of the view, at 1.225× and the periphery at 0.32×.", string.Join(" / ", PimaxFovea.Notes(quality)));
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .57, FoveaHeight = .34, QuadFocusScale = 1, PeripheralScale = .19, QuadVerticalOffset = -.1 };
            var path = Make("pimax-preset/global.json", Evo(2));
            var resolved = PimaxFovea.Resolve(p, path);
            Require(resolved.Applies && resolved.Pimax is { Preset: true } && resolved.Profile == p with { FoveaWidth = PimaxPresets.Quality.TrackedWidth, FoveaHeight = PimaxPresets.Quality.TrackedHeight, QuadFocusScale = 1.225, PeripheralScale = .32, QuadVerticalOffset = 0 }, "an eye-tracked profile: the preset's eye-tracked focus, the profile's edge blending, no offset");
            var still = PimaxFovea.Resolve(p with { Gaze = GazeMode.Fixed }, path).Profile;
            Require(still.FoveaWidth == PimaxPresets.FocusWidth && still.FoveaHeight == PimaxPresets.FocusHeight && still.QuadFocusScale == 1.225 && ConfigurationWriters.QuadViews(still).Contains("horizontal_fixed_section=0.457313503") && ConfigurationWriters.QuadViews(still).Contains("force_no_eye_tracking=1"), "a fixed focus: the size measured without eye tracking");
            var quad = ConfigurationWriters.QuadViews(resolved.Profile);
            Require(quad.Contains("horizontal_focus_section=0.334632264") && quad.Contains("vertical_focus_section=0.332672793") && quad.Contains("horizontal_fixed_section=0.334632264") && quad.Contains("focus_multiplier=1.225") && quad.Contains("peripheral_multiplier=0.32") && !quad.Contains("_offset"), quad);
            // Values written before (the profile's own, by 0.6.6) are reported as changed, with a message that names the preset.
            var stale = new AppliedFovea("preset 2", .57, .34, 1, .19, .2);
            Require(!PimaxFovea.SameFovea(resolved.Profile, stale) && PimaxFovea.ChangedSinceApply(p, stale, path) == "Pimax uses its Quad View preset Quality. Launch DCS updates the focus area to it (33% × 33% of the view)."
                && PimaxFovea.WillUpdate(quality) == "Pimax uses its Quad View preset Quality: focus will be updated to 33% × 33% of the view at launch." && PimaxFovea.Updated(quality, GazeMode.Fixed) == "Pimax uses its Quad View preset Quality: focus updated to 46% × 45% of the view.");
            Require(PimaxFovea.ChangedSinceApply(p, AppliedFovea.From(resolved.Profile, quality.Stamp), path) is null, "applied with the preset: nothing to update");
            // Custom (5), the older Custom (4) and files without the key (older Pimax Play) still follow the saved values.
            foreach (var level in new int?[] { 5, 4, null })
            {
                var custom = PimaxFovea.Read(Make("pimax-custom/global.json", Evo(level)))!;
                Require(!custom.Preset && Math.Abs(custom.Converted.Width - .4333333) < 1e-6 && Math.Abs(custom.Converted.Height - .6666667) < 1e-6 && custom.Converted.FocusScale == 1.75);
                // So large a focus at 1.75× is about as heavy as stereo; the notes say so.
                Require(PimaxFovea.Notes(custom).Any(n => n.Contains("% of the pixels of normal stereo rendering")), string.Join(" / ", PimaxFovea.Notes(custom)));
            }
            Require(PimaxFovea.Read(Make("pimax-off/global.json", Evo(-1)))!.PresetName == "Off" && PimaxFovea.Read(Make("pimax-perf/global.json", Evo(0)))!.PresetName == "Performance");
            // The preset is part of the stamp, so switching presets is seen as a change.
            Require(quality.Stamp != PimaxFovea.Read(Make("pimax-extreme/global.json", Evo(3)))!.Stamp);
            // With a preset the stamp is the level alone: EVO rewriting the Custom values at start-up is no change.
            var rewritten = PimaxFovea.Read(Make("pimax-preset-rewritten/global.json", PimaxJson(0, .25, .25, .25, .25, gaze: .28, periphery: .1414).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":2}"))!;
            Require(rewritten.Preset && rewritten.Stamp == quality.Stamp && quality.Stamp == "preset 2", "preset stamp ignores the Custom values");
            Require(PimaxFovea.Read(Make("pimax-custom-a/global.json", Evo(5)))!.Stamp != PimaxFovea.Read(Make("pimax-custom-b/global.json", PimaxJson(0, .25, .25, .25, .25).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":5}"))!.Stamp, "Custom: the values count");
            // Quad View Off (level -1) is not a preset: a plain note for bundled Quad Views, a warning for Pimax native.
            var off = PimaxFovea.Read(Make("pimax-off/global.json", Evo(-1)))!;
            Require(off.QuadViewsOff && off.Short == "Quad View Off" && PimaxFovea.Summary(off) == "Pimax · Quad View is Off." && !PimaxFovea.PresetNote(off).Contains("preset", StringComparison.OrdinalIgnoreCase)
                && PimaxFovea.PresetNote(off).Contains("own focus values") && !quality.QuadViewsOff && PimaxFovea.NativeOffWarning.Contains("no focus area"), "Quad View Off");
            Require(PimaxFovea.ChangedSinceApply(p, stale, Make("pimax-off/global.json", Evo(-1))) is { } offChanged && offChanged.Contains("Off in Pimax") && !offChanged.Contains("preset"), "Off: its own message");
            // Setup detection takes the preset's values and names it; Quad View Off and a level this version does not know keep the profile's own.
            var sources = new DetectionSources { PimaxPlaySettings = path, SteamVrServerLog = Path.Combine(root, "none/vrserver.txt"), SteamVrSettings = Path.Combine(root, "none/steamvr.vrsettings"), NeuralRuntimeFolders = [], ProcessRunning = _ => false };
            var detected = SetupDetection.Detect(p, new InventorySnapshot(), sources);
            Require(detected.Profile.FoveaSource == FoveaSource.PimaxPlay && detected.Profile.FoveaWidth == PimaxPresets.Quality.TrackedWidth && detected.Profile.QuadFocusScale == 1.225 && detected.Notes.Any(n => n.Contains("preset is Quality")), string.Join(" / ", detected.Notes));
            // Audit 2026-12-13: a profile whose focus is Set here keeps its own values (Pimax Play is named in a note).
            var tuned = p with { FoveaSource = FoveaSource.Profile, FoveaWidth = .61, FoveaHeight = .66, QuadFocusScale = 1.1 };
            var keptDetected = SetupDetection.Detect(tuned, new InventorySnapshot(), sources);
            Require(keptDetected.Profile is { FoveaSource: FoveaSource.Profile, FoveaWidth: .61, FoveaHeight: .66, QuadFocusScale: 1.1 }
                && keptDetected.Notes.Any(n => n.Contains("keeps the focus area set here")), "Set here kept: " + string.Join(" / ", keptDetected.Notes));
            Require(SetupDetection.Detect(p, new InventorySnapshot(), sources).Profile.FoveaSource == FoveaSource.PimaxPlay, "a Pimax Play profile still follows it");
            Require(OpenXrRuntimeNames.Name(@"C:\Program Files\PimaxXR\pimax-openxr.json") == "PimaxXR" && OpenXrRuntimeNames.Other(@"C:\Program Files\PimaxXR\pimax-openxr.json") is null, "PimaxXR named");
            var unknown = PimaxFovea.Read(Make("pimax-level6/global.json", Evo(6)))!;
            Require(unknown.Unreadable && unknown.Measured is null && PimaxFovea.Resolve(p, unknown.Path).Profile == p && PimaxFovea.PresetNote(unknown).Contains("has no values for") && off.Unreadable && PimaxFovea.Resolve(p, off.Path).Profile == p
                && PimaxFovea.WillUpdate(off) == "Quad View is Off in Pimax: focus will be updated to this profile's own values at launch." && PimaxFovea.WillUpdate(unknown).Contains("which cannot be read"), "Off and unknown levels: the profile's own values");
            var offDetected = SetupDetection.Detect(p, new InventorySnapshot(), new DetectionSources { PimaxPlaySettings = off.Path, SteamVrServerLog = sources.SteamVrServerLog, SteamVrSettings = sources.SteamVrSettings, NeuralRuntimeFolders = [], ProcessRunning = _ => false });
            Require(offDetected.Profile.FoveaWidth == .57 && offDetected.Profile.QuadFocusScale == 1, "Off: detection keeps the profile's own focus values");
        });
        Test("A Pimax preset saved alone is read, not 'settings not found' (GitHub #63)", () =>
        {
            // tests/DcsVr.Tests/fixtures/pimax-preset-only: a reporter's real global.json (Crystal Light, preset Quality): the level and
            // no Custom value at all (no gaze/periphery scale, no fine_fov).
            var fixture = Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/pimax-preset-only/global.json");
            var read = PimaxFovea.Read(fixture);
            Require(read is { Preset: true, Unreadable: false, Level: 2, Mismatch: null } && read.Measured == PimaxPresets.Quality && read.Converted == PimaxPresets.Convert(PimaxPresets.Quality) && read.Stamp == "preset 2", "preset only: the preset's conversion");
            // The Custom page shows Pimax Play's defaults; only the preset's two notes, nothing about the missing values.
            Require(read!.Play.Mode == "Quick" && read.Play.HorizontalFov == 33 && read.Play.VerticalFov == 33 && read.Play.CenterResolution == 113 && read.Play.PeripheralResolution == 20 && read.Play.VerticalOffset == -10
                && PimaxFovea.Notes(read).Count == 2 && PimaxFovea.Summary(read).StartsWith("Pimax · Quad View preset Quality", StringComparison.Ordinal), read.Play.Short);
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .57, FoveaHeight = .34, QuadFocusScale = 1, PeripheralScale = .19 };
            var resolved = PimaxFovea.Resolve(p, fixture);
            Require(resolved.Pimax is not null && resolved.Profile.FoveaWidth == PimaxPresets.Quality.TrackedWidth && resolved.Profile.QuadFocusScale == 1.225 && resolved.Profile.PeripheralScale == .32
                && PimaxFovea.Resolve(p with { Gaze = GazeMode.Fixed }, fixture).Profile.FoveaWidth == PimaxPresets.FocusWidth, "the preset reaches the profile");
            // Every known preset, Quad View Off and an unknown level read the same way from a level alone.
            foreach (var level in new[] { 0, 1, 2, 3 })
                Require(PimaxFovea.Read(Make($"pimax-level-only/{level}.json", $"{{\"runtime_quadviews_rendering_level\":{level}}}")) is { } only && only.Measured == PimaxPresets.Find(level), "level " + level);
            Require(PimaxFovea.Read(Make("pimax-level-only/off.json", "{\"runtime_quadviews_rendering_level\":-1}")) is { QuadViewsOff: true } offOnly && PimaxFovea.Resolve(p, offOnly.Path).Profile == p, "Off alone: the profile's own values");
            Require(PimaxFovea.Read(Make("pimax-level-only/6.json", "{\"runtime_quadviews_rendering_level\":6}")) is { Unreadable: true }, "an unknown level alone");
            // Custom (5 and 4) and no level still need the saved values: without them there is nothing to read.
            foreach (var json in new[] { "{\"runtime_quadviews_rendering_level\":5}", "{\"runtime_quadviews_rendering_level\":4}", "{\"piplay_quadviews_fine_type\":0}" })
                Require(PimaxFovea.Read(Make("pimax-level-only/custom.json", json)) is null, json);
        });
        Test("Pimax's Quad View presets: the fixed focus as measured, the eye-tracked one derived from the runtime's log by the fitted rule (2026-11-17, Crystal Super, 5424 x 5356)", () =>
        {
            // artifacts/issues/fovea-presets. The rule: a "focus fov" number is a half field of view in radians, and the focus share of
            // the view is the number over half the view's angle on that axis. It reproduces the measured rectangle of "non-foveated
            // focus fov = 0.41" (observer tangents, both eyes) and, through it, every side's tangent within 0.0001.
            double shareH = PimaxPresets.Share(PimaxPresets.FixedHalfFov, PimaxPresets.ViewHalfAngleH), shareV = PimaxPresets.Share(PimaxPresets.FixedHalfFov, PimaxPresets.ViewHalfAngleV);
            Require(Math.Abs(shareH - PimaxPresets.FocusWidth) < 5e-5 && Math.Abs(shareV - PimaxPresets.FocusHeight) < 5e-5 && Math.Abs(PimaxPresets.FocusWidth - .4573) < 5e-5 && Math.Abs(PimaxPresets.FocusHeight - .4546) < 5e-5, $"{shareH} x {shareV}");
            const double centre = (-0.6277 + 0.5438) / 2, viewHalfH = (1.5293 + 1.0324) / 2, viewHalfV = 1.2648;
            foreach (var (side, measuredTan, predictedTan) in new[] { ("left", -0.6277, centre - shareH * viewHalfH), ("right", 0.5438, centre + shareH * viewHalfH), ("up", 0.5750, shareV * viewHalfV), ("down", -0.5750, -shareV * viewHalfV),
                ("right eye, left", -0.5438, -centre - shareH * viewHalfH), ("right eye, right", 0.6277, -centre + shareH * viewHalfH) })
                Require(Math.Abs(measuredTan - predictedTan) < 1e-4, $"{side}: measured {measuredTan}, the rule gives {predictedTan}");
            // The candidates that do not fit: a share of each side's own tangent, and a plain share of the half width (Custom's rule: 0.70 measured as 70.00 %).
            Require(Math.Abs(.41 * 1.0324 - 0.5438) > .1 && Math.Abs(.41 * viewHalfH - (0.6277 + 0.5438) / 2) > .05);
            (PimaxPreset Preset, double Focus, double Periphery, int PeripheryW, int PeripheryH, int FocusW, int FocusH, double TrackedW, double TrackedH)[] table =
            [
                (PimaxPresets.Performance, 1.0, .30, 1628, 1606, 2480, 2436, .2677, .2994), (PimaxPresets.Balanced, 1.1, .32, 1736, 1714, 2728, 2678, .3123, .3216),
                (PimaxPresets.Quality, 1.225, .32, 1736, 1714, 3038, 2984, .3346, .3327), (PimaxPresets.Extreme, 1.35, .32, 1736, 1714, 3348, 3288, .3904, .3327),
            ];
            foreach (var m in table)
            {
                // The Custom page's saved values (here Quick 30 at 120 %) are not in use with a preset.
                var read = PimaxFovea.Read(Make("pimax-presets/" + m.Preset.Name + ".json", PimaxJson(0, .30, .30, .30, .30, gaze: .28, periphery: .1919).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":" + m.Preset.Level + "}"))!;
                var c = read.Converted;
                Require(read.Measured == m.Preset && c.Preset == m.Preset.Name && c.FocusScale == m.Focus && c.PeripheralScale == m.Periphery && !c.Clamped && !c.Asymmetric && c.Transition && read.Mismatch is null && read.Stamp == "preset " + m.Preset.Level, m.Preset.Name);
                // Fixed focus (no eye tracking): measured, and the runtime's recommended sizes within two pixels.
                var still = PimaxFovea.Resolve(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, QuadEdgeBlend = .15 }, read.Path).Profile;
                Require(c.FixedWidth == PimaxPresets.FocusWidth && c.FixedHeight == PimaxPresets.FocusHeight && still.FoveaWidth == c.FixedWidth && still.FoveaHeight == c.FixedHeight && still.QuadFocusScale == m.Focus && still.PeripheralScale == m.Periphery && still.QuadEdgeBlend == .15
                    && PimaxFovea.FocusShort(c, GazeMode.Fixed) == "46% × 45% of the view" && !ProfileValidation.Validate(still).Any(i => i.Severity == IssueSeverity.Error), m.Preset.Name + " fixed");
                int fw = PimaxPlayUnits.FocusPixels(5424, still.FoveaWidth, still.QuadFocusScale), fh = PimaxPlayUnits.FocusPixels(5356, still.FoveaHeight, still.QuadFocusScale), pw = PimaxPlayUnits.FocusPixels(5424, 1, still.PeripheralScale), ph = PimaxPlayUnits.FocusPixels(5356, 1, still.PeripheralScale);
                Require(Math.Abs(fw - m.FocusW) <= 2 && Math.Abs(fh - m.FocusH) <= 2 && Math.Abs(pw - m.PeripheryW) <= 2 && Math.Abs(ph - m.PeripheryH) <= 2, $"{m.Preset.Name}: focus {fw} x {fh}, periphery {pw} x {ph}");
                // Eye tracked: derived from the runtime's "foveated focus fov" by the rule; the same densities.
                var tracked = PimaxFovea.Resolve(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, QuadEdgeBlend = .15 }, read.Path).Profile;
                Require(Math.Abs(c.Width - m.TrackedW) < 5e-5 && Math.Abs(c.Height - m.TrackedH) < 5e-5 && c.Width == m.Preset.TrackedHalfFovH / PimaxPresets.ViewHalfAngleH && c.Height == m.Preset.TrackedHalfFovV / PimaxPresets.ViewHalfAngleV
                    && tracked.FoveaWidth == c.Width && tracked.FoveaHeight == c.Height && tracked.QuadFocusScale == m.Focus && tracked.PeripheralScale == m.Periphery && c.NativeWidth == c.Width && c.NativeHeight == c.Height
                    && c.Width < c.FixedWidth && c.Height < c.FixedHeight && !ProfileValidation.Validate(tracked).Any(i => i.Severity == IssueSeverity.Error), $"{m.Preset.Name} eye tracked: {c.Width} x {c.Height}");
            }
            Require(PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Performance)) == "27% × 30% of the view" && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Balanced)) == "31% × 32% of the view"
                && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Quality)) == "33% × 33% of the view" && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Extreme)) == "39% × 33% of the view");
            // Custom keeps the number Pimax Play shows (30 is 30 % of the view, as up to 0.6.6); Pimax's own Quad Views renders 100 minus it
            // (its log, same folder: "fine fov left eye: L=0.700000 ...", focus 4556 x 4500 at 1.2).
            var custom = PimaxFovea.Read(Make("pimax-presets/custom30.json", PimaxJson(0, .30, .30, .30, .30, gaze: .28, periphery: .1919).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":5}"))!;
            Require(custom.Measured is null && !custom.Unreadable && custom.Converted.Preset is null && custom.Converted.FixedWidth == 0 && custom.Converted.For(GazeMode.Fixed) == custom.Converted.For(GazeMode.EyeTracked) && Math.Abs(custom.Converted.Width - .30) < 1e-9 && Math.Abs(custom.Converted.Height - .30) < 1e-9 && Math.Abs(custom.Converted.NativeWidth - .70) < 1e-9 && Math.Abs(custom.Converted.NativeHeight - .70) < 1e-9);
            Require(PimaxPlayUnits.FocusPixels(5424, custom.Converted.NativeWidth, custom.Converted.FocusScale) == 4556 && PimaxPlayUnits.FocusPixels(5356, custom.Converted.NativeHeight, custom.Converted.FocusScale) == 4500 && custom.Stamp.StartsWith("real|0.3|0.3|1.2|", StringComparison.Ordinal), custom.Stamp);
            Require(PimaxFovea.WillUpdate(custom) == "Pimax Play changed: focus will be updated to " + custom.Play.Short + " at launch." && PimaxFovea.Updated(custom) == "Pimax Play changed: focus updated to " + custom.Play.Short + ".", PimaxFovea.WillUpdate(custom));
            // Fine 40/15 · 34/34 (GitHub #23) leaves 45 % x 32 %, as Pimax's runtime logs it with eye tracking on (2440 x 1714 at 1.0).
            var fine = PimaxFovea.Convert(new(.80, .30, .68, .68), new(.30, .80, .68, .68), .2, .1515, true, fine: true);
            Require(fine.FromEdges && !custom.Converted.FromEdges && Math.Abs(fine.Width - .45) < 1e-9 && Math.Abs(fine.Height - .32) < 1e-9 && Math.Abs(fine.NativeWidth - .45) < 1e-9 && Math.Abs(fine.NativeHeight - .32) < 1e-9 && fine.Asymmetric
                && PimaxPlayUnits.FocusPixels(5424, fine.NativeWidth, fine.FocusScale) == 2440 && PimaxPlayUnits.FocusPixels(5356, fine.NativeHeight, fine.FocusScale) == 1714);
        });
        Test("In Fine mode the focus is what the sliders leave of the view (GitHub #85)", () =>
        {
            string Fine(double left, double right, double top, double bottom, double gaze = .2, int type = 1) => PimaxJson(type, left, right, top, bottom, gaze: gaze, periphery: .0909).TrimEnd('}')
                + FormattableString.Invariant($",\"piplay_quadviews_fine_fov_top_to_center\":{top},\"piplay_quadviews_fine_fov_bottom_to_center\":{bottom},\"piplay_quadviews_fine_fov_left_left_to_center\":{left},\"piplay_quadviews_fine_fov_left_right_to_center\":{right},\"piplay_quadviews_fine_fov_right_left_to_center\":{right},\"piplay_quadviews_fine_fov_right_right_to_center\":{left}}}");
            // Top 41, bottom 38, left 38, right 32: 30 % x 21 % of the view, not 70 % x 79 %.
            var path = Make("pimax-fine/85.json", Fine(.76, .64, .82, .76)); var reported = PimaxFovea.Read(path)!; var c = reported.Converted;
            Require(reported.Play.Short == "Fine 38/32 · 41/38 · 100% · 10%" && reported.Mismatch is null && c.FromEdges && !c.Clamped && c.Asymmetric && Math.Abs(c.Width - .30) < 1e-9 && Math.Abs(c.Height - .21) < 1e-9
                && Math.Abs(c.NativeWidth - c.Width) < 1e-9 && Math.Abs(c.NativeHeight - c.Height) < 1e-9 && PimaxFovea.CapNote(reported) is null && PimaxFovea.SizeNote(reported).Contains("leave 57%"), $"{reported.Play.Short}: {c.Width} x {c.Height}");
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.PimaxPlay };
            var cfg = ConfigurationWriters.QuadViews(PimaxFovea.Resolve(p, path).Profile);
            Require(cfg.Contains("horizontal_focus_section=0.3") && cfg.Contains("vertical_focus_section=0.21"), cfg);
            // Quick selected while the runtime still holds these Fine numbers: Quick's own sliders, not 70 % x 79 % of the view.
            Require(PimaxFovea.Read(Make("pimax-fine/quick.json", Fine(.76, .64, .82, .76, type: 0)))! is { Converted: { FromEdges: false } q } && Math.Abs(q.Width - .33) < 1e-9 && Math.Abs(q.Height - .33) < 1e-9, "Quick's own sliders");
            // Every slider value of Pimax Play and EVO, in both modes: one step never makes the focus jump, and the densities stay in bundled Quad Views' range.
            double last = 0;
            for (var v = 10; v <= 100; v++)
            {
                var s = PimaxFovea.Read(Make("pimax-fine/sweep.json", PimaxJson(0, v / 100d, v / 100d, v / 100d, v / 100d, gaze: (v - 10) / 90d, periphery: (v - 10) / 90d)))!.Converted;
                Require(Math.Abs(s.Width - Math.Min(v / 100d, .9)) < 1e-9 && s.FocusScale is >= .5 and <= 2 && s.PeripheralScale is >= .15 and <= 1 && !double.IsNaN(s.FocusScale), "Quick " + v);
            }
            for (var v = 5; v <= 50; v++)
            {
                var stored = v >= 50 ? .99 : v / 50d; var s = PimaxFovea.Read(Make("pimax-fine/sweep.json", Fine(stored, stored, stored, stored)))!;
                Require(s.Mismatch is null && s.Converted.Width is >= .1 and <= .9 && Math.Abs(s.Converted.Width - Math.Clamp(1 - stored, .1, .9)) < 1e-9 && (v == 5 || last - s.Converted.Width is >= -1e-9 and <= .02 + 1e-9), "Fine " + v);
                last = s.Converted.Width;
            }
            // Fine without per-side values falls back to the Quick sliders, which are sizes.
            Require(PimaxFovea.Read(Make("pimax-fine/sliders.json", "{\"piplay_quadviews_fine_type\":1,\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1919,\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":0.25,\"piplay_quadviews_quick_vertical_gaze_fov_scale\":0.25}"))!.Converted is { FromEdges: false, Width: .25, Height: .25 }, "Quick sliders stand in");
            // 50/50 (stored 0.99) leaves 1 %: the smallest focus the provider renders, never an empty one, and the page says so.
            var closed = PimaxFovea.Read(Make("pimax-fine/closed.json", Fine(.99, .99, .99, .99)))!;
            Require(closed.Converted is { Width: .1, Height: .1, Clamped: true } && PimaxFovea.CapNote(closed) == "Pimax Play's sliders leave a focus 1% × 1% of the view. Bundled Quad Views renders 10% to 90% per axis, so it renders 10% × 10% of the view."
                && !ProfileValidation.Validate(PimaxFovea.Resolve(p, closed.Path).Profile).Any(i => i.Severity == IssueSeverity.Error), PimaxFovea.CapNote(closed) ?? "no note");
            // 5/5, the lowest Pimax Play sets, is exactly the cap (as float32 too); less is capped.
            var open = PimaxFovea.Read(Make("pimax-fine/open.json", Fine(.10000000149011612, .10000000149011612, .1, .1)))!;
            Require(!open.Converted.Clamped && Math.Abs(open.Converted.Width - .9) < 1e-6 && open.Converted.Height == .9, "5/5");
            Require(PimaxFovea.Convert(new(.02, .02, .5, .5), new(.02, .02, .5, .5), .2, .15, true, fine: true) is { Width: .9, Height: .5, Clamped: true }, "below 5");
            // Applied with the sum of the sliders (up to 0.8.1): the correction is announced as ours, not as a change in Pimax Play.
            var now = PimaxFovea.Resolve(p, path).Profile; var old = AppliedFovea.From(now with { FoveaWidth = .70, FoveaHeight = .79 }, "0.7|0.79");
            Require(PimaxFovea.WillUpdate(reported, written: old) == "Pimax Play's Fine mode is now read at its real size: focus will be updated to 30% × 21% of the view at launch."
                && PimaxFovea.Updated(reported, written: old) == "Pimax Play's Fine mode is now read at its real size: focus updated to 30% × 21% of the view."
                && PimaxFovea.ChangedSinceApply(p, old, path) == "Pimax Play's Fine mode is now read at its real size. Launch DCS updates the focus area to it (30% × 21% of the view).", PimaxFovea.WillUpdate(reported, written: old));
            Require(PimaxFovea.ChangedSinceApply(p, AppliedFovea.From(now, reported.Stamp), path) is null && PimaxFovea.WillUpdate(reported, written: old with { FoveaWidth = .6 }).StartsWith("Pimax Play changed", StringComparison.Ordinal), "once, and a real change keeps its own message");
        });
        Test("The focus sits where Pimax Play's Fine sliders and Vertical Offset put it", () =>
        {
            string Fine(PimaxEyeFov l, PimaxEyeFov r, double? vertical = null, int type = 1) => FormattableString.Invariant($"{{\"piplay_quadviews_fine_type\":{type},\"runtime_quadviews_fine_fov_left_left\":{l.Left},\"runtime_quadviews_fine_fov_left_right\":{l.Right},\"runtime_quadviews_fine_fov_left_up\":{l.Up},\"runtime_quadviews_fine_fov_left_down\":{l.Down},")
                + FormattableString.Invariant($"\"runtime_quadviews_fine_fov_right_left\":{r.Left},\"runtime_quadviews_fine_fov_right_right\":{r.Right},\"runtime_quadviews_fine_fov_right_up\":{r.Up},\"runtime_quadviews_fine_fov_right_down\":{r.Down},")
                + "\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1919,\"runtime_quadviews_focus_transition_type\":1" + (vertical is { } v ? FormattableString.Invariant($",\"runtime_quadviews_vertical_focus_offset\":{v}") : "") + "}";
            PimaxEyeFov Mirror(PimaxEyeFov e) => new(e.Right, e.Left, e.Up, e.Down);
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.PimaxPlay, Gaze = GazeMode.EyeTracked, QuadVerticalOffset = .3, QuadHorizontalOffset = .2 }; var still = p with { Gaze = GazeMode.Fixed };
            string Offsets(VrProfile profile, string path) => string.Join(" ", ConfigurationWriters.QuadViews(PimaxFovea.Resolve(profile, path).Profile).Split('\n').Where(x => x.Contains("_offset=", StringComparison.Ordinal)));
            // 33/10 across, as Pimax starts with: each edge 1 - its stored value from the point looked at, so the middle is 0.23 toward the nose of Pimax's centre, which lies 0.058 outward of ours.
            PimaxEyeFov start = new(.66, .20, .66, .66); var path = Make("pimax-place/start.json", Fine(start, Mirror(start)));
            var c = PimaxFovea.Read(path)!.Converted;
            Require(c is { SideOffset: -.172, RightSideOffset: null, VerticalOffset: 0 } && Math.Abs(c.Width - .57) < 1e-9 && PimaxFovea.Place(c) == "8.6% toward the nose from the point you look at" && PimaxFovea.Place(c, GazeMode.Fixed) == "8.6% toward the nose from the middle of the view", $"{c.SideOffset} {PimaxFovea.Place(c)}");
            Require(Offsets(p, path) == "horizontal_fixed_offset=-0.172 horizontal_focus_offset=-0.172" && Offsets(still, path) == "horizontal_fixed_offset=-0.172", Offsets(p, path));
            // As Pimax saves it (float32) the place is the same number.
            PimaxEyeFov saved = new(0.6600000262260437, 0.2000000029802322, 0.6600000262260437, 0.6600000262260437);
            Require(PimaxFovea.Convert(saved, Mirror(saved), .25, .19, true, fine: true) is { SideOffset: -.172, RightSideOffset: null, VerticalOffset: 0 }, "float32");
            // Top 41, bottom 38 lowers it by 0.03; Vertical Offset -10 (stored -0.05) comes on top, in Fine mode too.
            PimaxEyeFov reported = new(.76, .64, .82, .76); path = Make("pimax-place/85.json", Fine(reported, Mirror(reported), -.05)); var read = PimaxFovea.Read(path)!;
            Require(read.Converted is { SideOffset: -.002, RightSideOffset: null, VerticalOffset: -.08 } && PimaxFovea.Place(read.Converted) == "0.1% toward the nose and 4% below the point you look at", PimaxFovea.Place(read.Converted) ?? "centred");
            Require(Offsets(p, path) == "vertical_fixed_offset=-0.08 vertical_focus_offset=-0.08 horizontal_fixed_offset=-0.002 horizontal_focus_offset=-0.002" && PimaxFovea.Notes(read).Any(n => n.StartsWith("Vertical Offset -10 from Pimax Play's Quick page also counts", StringComparison.Ordinal)), Offsets(p, path));
            // Two eyes that do not mirror each other: the right eye has its own.
            PimaxEyeFov left = new(.66, .20, .66, .66), right = new(.40, .40, .66, .66); path = Make("pimax-place/two.json", Fine(left, right)); read = PimaxFovea.Read(path)!;
            Require(read.Converted is { SideOffset: -.172, RightSideOffset: .058 } && Offsets(p, path) == "horizontal_fixed_offset=-0.172 horizontal_focus_offset=-0.172 dcsvr_right_horizontal_offset=0.058" && Offsets(still, path) == "horizontal_fixed_offset=-0.172 dcsvr_right_horizontal_offset=0.058"
                && PimaxFovea.Place(read.Converted) == "8.6% toward the nose in the left eye and 2.9% outward in the right eye", Offsets(p, path) + " / " + PimaxFovea.Place(read.Converted));
            path = Make("pimax-place/right.json", Fine(right, new(.20, .66, .70, .62))); read = PimaxFovea.Read(path)!;
            Require(Offsets(p, path) == "vertical_fixed_offset=-0.02 vertical_focus_offset=-0.02 horizontal_fixed_offset=0.058 horizontal_focus_offset=0.058 dcsvr_right_horizontal_offset=-0.172", "one eye placed: both as Pimax shows them: " + Offsets(p, path));
            // Equal sides were never placed: centred where the eyes look, not on Pimax's own centre.
            PimaxEyeFov even = new(.66, .66, .66, .66); Require(Offsets(p, Make("pimax-place/even.json", Fine(even, Mirror(even)))) == "", "equal sides");
            // The distance between the two centres: the eye's place in metres taken for halves of the view (Pimax, and the bundled layer
            // up to 0.8.1), and a point 1 m ahead. A Crystal Super's view, tangents 1.5293 and 1.0324; eyes 60 to 72 mm apart.
            foreach (var apart in new[] { .060, .0655, .072 })
                Require(Math.Abs(apart / 2 + apart / 2 / ((1.5293 + 1.0324) / 2) - PimaxFovea.PimaxCentreOutward) < .0062, "centres, eyes " + apart);
            // Quick: the size is a percentage around the point looked at, moved by Vertical Offset alone. Equal numbers write nothing: the file of 0.8.1.
            PimaxEyeFov quick = new(.3, .3, .3, .3); path = Make("pimax-place/quick.json", Fine(quick, quick, 0, 0));
            Require(Offsets(p, path) == "" && PimaxFovea.Place(PimaxFovea.Read(path)!.Converted) is null, Offsets(p, path));
            // Never further than the layer takes, and every place the sliders can give stays a valid profile.
            for (var a = 5; a <= 50; a += 5) for (var b = 5; b <= 50; b += 5) foreach (var v in new[] { -.5, 0, .5 })
            {
                PimaxEyeFov side = new(PimaxPlayUnits.FineStored(a), PimaxPlayUnits.FineStored(b), PimaxPlayUnits.FineStored(b), PimaxPlayUnits.FineStored(a)); var s = PimaxFovea.Convert(side, Mirror(side), .25, .19, true, fine: true, vertical: v);
                Require(Math.Abs(s.SideOffset) <= .5 && Math.Abs(s.VerticalOffset) <= .5 && s.RightSideOffset is null && Math.Abs(s.SideOffset - (a == b ? 0 : Math.Clamp((side.Right - side.Left) / 2 + PimaxFovea.PimaxCentreOutward, -.5, .5))) < 1e-6, $"{a}/{b} {v}: {s.SideOffset} {s.VerticalOffset}");
            }
            // A place that leaves the point looked at in the fading edge is said; Pimax's own starting values are not one.
            PimaxEyeFov extreme = new(.96, .10, .66, .66); path = Make("pimax-place/far.json", Fine(extreme, Mirror(extreme))); var far = PimaxFovea.Resolve(p, path);
            Require(PimaxFovea.PlaceWarning(far.Profile, far.Pimax!) == "Pimax Play moves the focus so far that the point you look at is no longer in full detail. In Pimax Play, set the → Center sliders of opposite sides closer to each other.", PimaxFovea.PlaceWarning(far.Profile, far.Pimax!) ?? "none");
            var usual = PimaxFovea.Resolve(p, Make("pimax-place/start.json", Fine(start, Mirror(start)))); Require(PimaxFovea.PlaceWarning(usual.Profile, usual.Pimax!) is null, "33/10 stays sharp");
            // Applied by 0.8.1, which centred it: said as this app's change, once; a slider moved later is a change in Pimax Play.
            path = usual.Pimax!.Path; var centred = new AppliedFovea("real|0.57|0.34|1.125|0.198062|1", usual.Profile.FoveaWidth, usual.Profile.FoveaHeight, usual.Profile.QuadFocusScale, usual.Profile.PeripheralScale, usual.Profile.QuadEdgeBlend);
            Require(PimaxFovea.ChangedSinceApply(p, centred, path) == "Pimax Play's focus position is now followed. Launch DCS moves the focus area: 8.6% toward the nose from the point you look at."
                && PimaxFovea.WillUpdate(usual.Pimax, written: centred) == "Pimax Play's focus position is now followed: from the next launch the focus sits 8.6% toward the nose from the point you look at."
                && PimaxFovea.Updated(usual.Pimax, GazeMode.Fixed, centred) == "Pimax Play's focus position is now followed: the focus now sits 8.6% toward the nose from the middle of the view.", PimaxFovea.WillUpdate(usual.Pimax, written: centred));
            var written = AppliedFovea.From(usual.Profile, usual.Pimax.Stamp);
            Require(written.Placed && PimaxFovea.ChangedSinceApply(p, written, path) is null && JsonData.Deserialize<AppliedFovea>(JsonData.Serialize(written)) == written && !JsonData.Serialize(centred).Contains("quadGaze", StringComparison.Ordinal), JsonData.Serialize(written));
            Require(PimaxFovea.Read(Make("pimax-place/moved.json", Fine(new(.70, .16, .66, .66), new(.16, .70, .66, .66))))! is { } moved && moved.Stamp != usual.Pimax.Stamp && PimaxFovea.WillUpdate(moved, written: written).StartsWith("Pimax Play changed", StringComparison.Ordinal), "a change of the place alone is seen");
            // The place is never one of the profile's own values: not saved, and not kept when the pilot turns to Set here.
            Require(!JsonData.Serialize(usual.Profile).Contains("SideOffset", StringComparison.OrdinalIgnoreCase) && Offsets(usual.Profile with { FoveaSource = FoveaSource.Profile, QuadGazeSideOffset = 0, QuadHorizontalOffset = 0 }, path) == "", "not saved");
        });
        Test("Profiles saved up to 0.8.1 keep the focus Pimax Play's Fine mode gave them where its real size is larger, once (GitHub #85)", () =>
        {
            var previous = PimaxFovea.SettingsPath; var folder = Path.GetFullPath(Path.Combine(root, "fine-kept")); if (Directory.Exists(folder)) Directory.Delete(folder, true);
            var before = new DateTime(2026, 12, 20, 0, 0, 0, DateTimeKind.Utc);
            var follows = new VrProfile { Name = "Follows", QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .5, FoveaHeight = .5, QuadEdgeBlend = .15, QuadVerticalOffset = -.2 };
            var own = follows with { Name = "Own", FoveaSource = FoveaSource.Profile }; var native = follows with { Name = "Native", QuadViews = QuadProvider.PimaxNative };
            string State(string name)
            {
                var state = Path.Combine(folder, name); Directory.CreateDirectory(Path.Combine(state, "presets"));
                new DraftStore(state).Save(follows, null, null);
                foreach (var p in new[] { follows, own, native }) File.WriteAllText(Path.Combine(state, "presets", p.Name + ".json"), JsonData.Serialize(p));
                return state;
            }
            VrProfile Preset(string state, string name) => JsonData.Deserialize<VrProfile>(File.ReadAllText(Path.Combine(state, "presets", name + ".json")));
            try
            {
                PimaxFovea.SettingsPath = Make("fine-kept-pimax/fine.json", PimaxJson(1, .30, .30, .25, .25, gaze: .28).TrimEnd('}') + ",\"runtime_quadviews_vertical_focus_offset\":-0.05}");
                var state = State("grows"); var log = new List<string>();
                Require(ProfileMigrations.Run(state, log.Add).Contains(ProfileMigrations.PimaxFineKept), "runs");
                var kept = Preset(state, "Follows");
                Require(kept is { FoveaSource: FoveaSource.Profile, FoveaWidth: .30, FoveaHeight: .25, QuadEdgeBlend: .15, QuadVerticalOffset: 0 } && Math.Abs(kept.QuadFocusScale - 1.2) < 1e-9 && Math.Abs(kept.PeripheralScale - .198062) < 1e-9
                    && new DraftStore(state).Load()!.Profile == kept && kept == PimaxFovea.KeepShown(follows) && PimaxFovea.ShowsKept(kept), "the draft and the preset: focus, density, periphery, blending and no offset, as flown: " + JsonData.Serialize(kept));
                Require(Preset(state, "Own") == own && Preset(state, "Native") == native && log.Any(l => l.Contains("draft.json") && l.Contains("Follows.json") && !l.Contains("Own.json")), "own values and Pimax native stay: " + string.Join(" | ", log));
                // An earlier version reads it: no key it did not write itself.
                var keys = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(follows))!.AsObject().Select(k => k.Key).ToHashSet();
                Require(System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(state, "presets", "Follows.json")))!.AsObject().All(k => keys.Contains(k.Key)), "only keys of the earlier format");
                // Once: From Pimax Play chosen again stays, at the real size.
                File.WriteAllText(Path.Combine(state, "presets", "Follows.json"), JsonData.Serialize(follows));
                Require(!ProfileMigrations.Run(state).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows && PimaxFovea.Resolve(follows).Profile is { FoveaWidth: .70, FoveaHeight: .75, QuadVerticalOffset: -.05 }, "never again");
                // Imports: a file from before the change is kept, a later one follows Pimax Play.
                var text = JsonData.Serialize(follows);
                Require(JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(text, before)) == kept && ProfileMigrations.ForImport(text, new DateTime(2027, 2, 1, 0, 0, 0, DateTimeKind.Utc)) == text, "exported profiles, by their date");
                Require(ProfileMigrations.Status(follows, kept) == "Your focus area keeps its size and is now under Set here. For Pimax Play's real size, choose From Pimax Play." && ProfileMigrations.Status(own, own) is null, "one line");
                // A real size that is no larger is followed, and Quick mode is read as before: neither is kept.
                PimaxFovea.SettingsPath = Make("fine-kept-pimax/smaller.json", PimaxJson(1, .66, .20, .66, .66)); state = State("smaller");
                Require(ProfileMigrations.Run(state).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows, "Fine 33/10 · 33/33: 43% × 66% becomes 57% × 33%, a smaller area");
                PimaxFovea.SettingsPath = Make("fine-kept-pimax/quick.json", PimaxJson(0, .30, .30, .30, .30)); state = State("quick");
                Require(ProfileMigrations.Run(state).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows
                    && PimaxFovea.Resolve(follows).Profile is { FoveaWidth: .30, FoveaHeight: .30 } && PimaxFovea.KeepShown(follows) is null, "Quick 30 stays 30% and keeps following Pimax Play");
                PimaxFovea.SettingsPath = Make("fine-kept-pimax/preset.json", PimaxJson(0, .30, .30, .30, .30).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":2}"); state = State("preset");
                Require(ProfileMigrations.Run(state).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows, "a Pimax preset");
                // No Pimax Play file: nothing flew its values, done. Flown before and missing (or locked) now: tried again.
                PimaxFovea.SettingsPath = Path.Combine(folder, "none.json"); state = State("missing");
                Require(ProfileMigrations.Run(state).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows, "no Pimax Play");
                state = State("waiting");
                Require(!ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows, "flown, but missing now");
                File.WriteAllText(PimaxFovea.SettingsPath, PimaxJson(1, .30, .30, .25, .25, gaze: .28));
                using (new FileStream(PimaxFovea.SettingsPath, FileMode.Open, FileAccess.Read, FileShare.None))
                    Require(!ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept), "locked");
                Require(ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == kept, "back: kept then");
                // Held open by Pimax Play, which lets others read: read, not taken for a file without values.
                state = State("open");
                using (new FileStream(PimaxFovea.SettingsPath, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite))
                    Require(PimaxFovea.Read() is not null && ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == kept, "open in Pimax Play: kept");
                // Caught half written: tried again. A preset edited meanwhile keeps the flown size too, with the edit.
                state = State("half"); var whole = File.ReadAllText(PimaxFovea.SettingsPath); File.WriteAllText(PimaxFovea.SettingsPath, whole[..(whole.Length / 2)]);
                Require(!ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == follows, "half written: waits");
                File.WriteAllText(PimaxFovea.SettingsPath, whole); File.WriteAllText(Path.Combine(state, "presets", "Follows.json"), JsonData.Serialize(follows with { QuadSharpening = .4 }));
                Require(ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && new DraftStore(state).Load()!.Profile == kept && Preset(state, "Follows") == kept with { QuadSharpening = .4 }, "whole again: kept, the edit too");
                // Whole again at the next look: kept at the first start, before anything can be launched.
                state = State("moment"); File.WriteAllText(PimaxFovea.SettingsPath, whole[..(whole.Length / 2)]);
                Require(DcsVr.Tests.Meanwhile.AtFirst(e => e is System.Text.Json.JsonException, () => File.WriteAllText(PimaxFovea.SettingsPath, whole),
                    () => Require(ProfileMigrations.Run(state, flownPimax: true).Contains(ProfileMigrations.PimaxFineKept) && Preset(state, "Follows") == kept, "whole a moment later: kept at once")), "it was half written at the first look");
                // A key only the new version writes: an import from it, whatever its date (a PC clock that is behind).
                var newer = JsonData.Serialize(follows with { EvenLightsStars = false });
                Require(ProfileMigrations.ForImport(newer, before) == newer && ProfileMigrations.ForImport(JsonData.Serialize(follows with { QuadHeadPitchGain = .3 }), before).Contains("\"PimaxPlay\""), "written by the new version");
            }
            finally { PimaxFovea.SettingsPath = previous; if (Directory.Exists(folder)) Directory.Delete(folder, true); }
        });
        Test("The focus area follows Pimax Play only for bundled Quad Views with Pimax Play as the source, and is never written to Pimax", () =>
        {
            var path = Make("pimax-resolve/global.json", PimaxJson(1, .66, .20, .66, .66, transition: -1)); var before = File.ReadAllText(path);
            var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .5, FoveaHeight = .5, QuadEdgeBlend = .25 };
            var resolved = PimaxFovea.Resolve(p, path);
            Require(resolved.Applies && Math.Abs(resolved.Profile.FoveaWidth - .57) < 1e-9 && Math.Abs(resolved.Profile.FoveaHeight - .34) < 1e-9 && resolved.Profile.QuadFocusScale == 1.125 && resolved.Profile.QuadEdgeBlend == 0, "Pimax transition off means no edge blending");
            var quad = ConfigurationWriters.QuadViews(resolved.Profile);
            Require(quad.Contains("horizontal_focus_section=0.57") && quad.Contains("vertical_focus_section=0.34") && quad.Contains("focus_multiplier=1.125") && quad.Contains("peripheral_multiplier=0.198062"), quad);
            Require(PimaxFovea.Resolve(p with { FoveaSource = FoveaSource.Profile }, path).Profile == p with { FoveaSource = FoveaSource.Profile });
            Require(PimaxFovea.Resolve(p with { QuadViews = QuadProvider.PimaxNative }, path) is { Applies: false } native && native.Profile.FoveaWidth == .5);
            Require(PimaxFovea.Resolve(p with { QuadViewsLayerDirectory = "alternative" }, path).Profile.FoveaWidth == .5);
            var missing = PimaxFovea.Resolve(p, Path.Combine(root, "pimax-none.json"));
            Require(missing.Applies && missing.Pimax is null && missing.Profile == p && missing.Notes.Single().Contains("This profile's own focus values are used"));
            Require(File.ReadAllText(path) == before);
            // Launch reports Pimax values changed after Apply, and nothing when they are unchanged.
            // Profiles applied by earlier versions saved the converted values themselves; newer ones save the draft plus pimax-fovea.json.
            var written = AppliedFovea.From(resolved.Profile, resolved.Pimax!.Stamp);
            Require(PimaxFovea.ChangedSinceApply(resolved.Profile, path: path) is null && PimaxFovea.ChangedSinceApply(p, written, path) is null);
            File.WriteAllText(path, PimaxJson(0, .33, .33, .33, .33, transition: -1));
            Require(PimaxFovea.ChangedSinceApply(resolved.Profile, path: path) is { } changed && changed.Contains("Pimax Play now: Quick 33% × 33% · 113% · 20%"));
            Require(PimaxFovea.ChangedSinceApply(p, written, path) is { } changedDraft && changedDraft.Contains("Pimax Play now: Quick 33% × 33%"));
            Require(PimaxFovea.ChangedSinceApply(p with { FoveaSource = FoveaSource.Profile }, path: path) is null);
        });
        Test("Pimax Play's values are shown with Pimax Play's own conversion and rounding", () =>
        {
            // The rules of Pimax Play's Quad View page (pimaxui quadviewFov store), on the float32 values Pimax stores.
            Require(PimaxPlayUnits.CenterResolution(.25) == 113 && PimaxPlayUnits.CenterResolution(.28) == 120 && PimaxPlayUnits.CenterResolution(0) == 50 && PimaxPlayUnits.CenterResolution(1) == 300);
            // Pimax's runtime log with Pimax Play 2026-10: gaze 0.28 → m_focusPixelDensity 1.2, periphery 0.1414 → m_peripheralPixelDensity 0.148572.
            Require(Math.Abs(PimaxPlayUnits.FocusDensity(.28) - 1.2) < 1e-9 && Math.Abs(PimaxPlayUnits.PeripheryDensity(.1414) - .148572) < 1e-9 && PimaxPlayUnits.PeripheralResolution(.1414) == 15);
            Require(PimaxPlayUnits.PeripheralResolution(.1918999999761581) == 20 && PimaxPlayUnits.PeripheralResolution(.1919) == 20 && PimaxPlayUnits.PeripheralResolution(0) == 1 && PimaxPlayUnits.PeripheralResolution(.0909) == 10);
            Require(PimaxPlayUnits.QuickFov(.3300000131130219) == 33 && PimaxPlayUnits.QuickFov(null) == 33 && PimaxPlayUnits.QuickFov(0) == 33 && PimaxPlayUnits.QuickFov(.01) == 5);
            Require(PimaxPlayUnits.FineFov(.6600000262260437) == 33 && PimaxPlayUnits.FineFov(.2000000029802322, inner: true) == 10 && PimaxPlayUnits.FineFov(.99) == 50 && PimaxPlayUnits.FineFov(.5799999833106995) == 29 && PimaxPlayUnits.FineFov(null, inner: true) == 10);
            Require(PimaxPlayUnits.VerticalOffset(0) == 0 && PimaxPlayUnits.VerticalOffset(null) == -10 && PimaxPlayUnits.VerticalOffset(-.05) == -10 && PimaxPlayUnits.VerticalOffset(.5) == 100);
            Require(PimaxPlayUnits.TransitionRange(.05000000074505806) == 5 && PimaxPlayUnits.TransitionRange(null) == 5 && PimaxPlayUnits.Alpha(.5) == 50 && PimaxPlayUnits.Alpha(null) == 50);
            Require(PimaxPlayUnits.TransitionMode(-1) == "Off" && PimaxPlayUnits.TransitionMode(0) == "Linear" && PimaxPlayUnits.TransitionMode(1) == "Alpha" && PimaxPlayUnits.TransitionMode(null) == "Linear" && PimaxPlayUnits.TransitionCurve(2) == "Sqrt" && PimaxPlayUnits.TransitionCurve(9) == "Linear");
            // Pimax's runtime rounds the focus to an even pixel count: its logged 4088×4038 (Quick 33 %) and 3478×2048 (Fine 33/10 · 33/33).
            Require(PimaxPlayUnits.FocusPixels(5424, .67, 1.125) == 4088 && PimaxPlayUnits.FocusPixels(5356, .67, 1.125) == 4038 && PimaxPlayUnits.FocusPixels(5424, .57, 1.125) == 3478 && PimaxPlayUnits.FocusPixels(5356, .34, 1.125) == 2048);
            // The user's global.json in Fine and in Quick mode: Pimax Play's labels, order and values.
            const string F33 = "0.6600000262260437", F10 = "0.2000000029802322", Q33 = "0.3300000131130219";
            string Saved(int type, string ll, string lr, string rl, string rr, string ud, double? offset = 0) =>
                "{\"piplay_quadviews_fine_type\":" + type + $",\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":{Q33},\"piplay_quadviews_quick_vertical_gaze_fov_scale\":{Q33},"
                + $"\"piplay_quadviews_fine_fov_top_to_center\":{F33},\"piplay_quadviews_fine_fov_bottom_to_center\":{F33},\"piplay_quadviews_fine_fov_left_left_to_center\":{F33},\"piplay_quadviews_fine_fov_left_right_to_center\":{F10},\"piplay_quadviews_fine_fov_right_left_to_center\":{F10},\"piplay_quadviews_fine_fov_right_right_to_center\":{F33},"
                + $"\"runtime_quadviews_fine_fov_left_left\":{ll},\"runtime_quadviews_fine_fov_left_right\":{lr},\"runtime_quadviews_fine_fov_left_up\":{ud},\"runtime_quadviews_fine_fov_left_down\":{ud},"
                + $"\"runtime_quadviews_fine_fov_right_left\":{rl},\"runtime_quadviews_fine_fov_right_right\":{rr},\"runtime_quadviews_fine_fov_right_up\":{ud},\"runtime_quadviews_fine_fov_right_down\":{ud},"
                + "\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1918999999761581,\"runtime_quadviews_focus_transition_type\":1,\"runtime_quadviews_focus_blend_mode\":0,"
                + "\"runtime_quadviews_focus_blend_area\":0.05000000074505806,\"runtime_quadviews_focus_transition_opacity_percent\":0.5" + (offset is { } o ? FormattableString.Invariant($",\"runtime_quadviews_vertical_focus_offset\":{o}") : "") + "}";
            string Shows(PimaxQuadViewsSettings s) => string.Join(", ", s.Play.Controls.Select(c => c.Label + " " + c.Value));
            var fine = PimaxFovea.Read(Make("pimax-play-fine/global.json", Saved(1, F33, F10, F10, F33, F33)))!;
            Require(Shows(fine) == "Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%, Bottom → Center 33%, L-Eye Left → Center 33%, L-Eye Right → Center 10%, R-Eye Left → Center 10%, R-Eye Right → Center 33%, Transition Mode Alpha, Transition Range 5%, Alpha 50%", Shows(fine));
            Require(fine.Play.Short == "Fine 33/10 · 33/33 · 113% · 20%" && fine.Mismatch is null && Math.Abs(fine.Converted.Width - .57) < 1e-6 && Math.Abs(fine.Converted.Height - .34) < 1e-6 && fine.Converted.Transition);
            Require(PimaxFovea.Summary(fine).StartsWith("Pimax Play · Fine: Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%"));
            var quick = PimaxFovea.Read(Make("pimax-play-quick/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33)))!;
            Require(Shows(quick) == "Center Resolution 113%, Peripheral Resolution 20%, Horizontal FOV 33%, Vertical FOV 33%, Vertical Offset 0, Transition Mode Alpha", Shows(quick));
            Require(quick.Play.Short == "Quick 33% × 33% · 113% · 20%" && quick.Mismatch is null && Math.Abs(quick.Converted.Width - .33) < 1e-6);
            Require(PimaxFovea.Read(Make("pimax-play-offset/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33, offset: null)))!.Play.VerticalOffset == -10, "A missing offset shows Pimax Play's default");
            // Without the key Pimax's service has 0, so the focus stays centred; a saved one is named in the short form too.
            var defaultOffset = PimaxFovea.Read(Make("pimax-play-offset/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33, offset: null)))!;
            Require(defaultOffset.Converted.VerticalOffset == 0 && defaultOffset.Short == quick.Short && PimaxFovea.Notes(defaultOffset)[0] == PimaxFovea.Summary(defaultOffset) && PimaxFovea.Summary(defaultOffset).Contains("Vertical Offset -10,"), PimaxFovea.Summary(defaultOffset));
            Require(PimaxFovea.Read(Make("pimax-play-offset/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33, offset: -.05)))!.Short == "Quick 33% × 33% · 113% · 20% · offset -10", "the offset in the short form");
            // Fine mode selected while the runtime still holds the Quick values (or the reverse): both are shown, the runtime's are used.
            var stale = PimaxFovea.Read(Make("pimax-play-stale/global.json", Saved(1, Q33, Q33, Q33, Q33, Q33)))!;
            Require(stale.Mismatch is { } m && m == "Pimax Play is on Fine, but its runtime still holds the Quick numbers. Bundled Quad Views uses the Fine sliders shown here. Save the Quad View page in Pimax Play once more to bring them in line."
                && Math.Abs(stale.Converted.Width - .57) < 1e-6 && Math.Abs(stale.Converted.Height - .34) < 1e-6 && stale.Stamp == fine.Stamp, stale.Mismatch ?? "no mismatch");
            // The reverse: Quick again, with Fine's numbers left over (43% × 66%, up to 90% with sliders near the center).
            var back = PimaxFovea.Read(Make("pimax-play-stale-back/global.json", Saved(0, F33, F10, F10, F33, F33)))!;
            Require(back.Mismatch is { } b && b.Contains("is on Quick, but its runtime still holds the Fine numbers") && Math.Abs(back.Converted.Width - .33) < 1e-6 && Math.Abs(back.Converted.Height - .33) < 1e-6 && back.Stamp == quick.Stamp, back.Mismatch ?? "no mismatch");
            // Numbers of neither mode: the runtime's, as before. A file caught while Pimax Play saves is read again for a launch.
            var other = PimaxFovea.Read(Make("pimax-play-stale-other/global.json", Saved(1, "0.7", "0.5", "0.5", "0.7", Q33)))!;
            Require(other.Mismatch is { } o && o.Contains("runtime renders with its own values") && Math.Abs(other.Converted.Width - .4) < 1e-6, other.Mismatch ?? "no mismatch");
            { var before = PimaxFovea.SettingsPath; var saving = Make("pimax-play-saving/global.json", Saved(0, "0.3", "0.3", "0.3", "0.3", Q33)); PimaxFovea.SettingsPath = saving;
              try
              {
                  var rest = new Thread(() => { Thread.Sleep(250); File.WriteAllText(saving, Saved(0, Q33, Q33, Q33, Q33, Q33)); }) { Priority = ThreadPriority.Highest }; rest.Start();
                  Require(PimaxFovea.ResolveSettled(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }) is { Pimax.Mismatch: null } settled && Math.Abs(settled.Profile.FoveaWidth - .33) < 1e-6, "the launch waits for the rest"); rest.Join();
                  File.WriteAllText(saving, Saved(0, "0.3", "0.3", "0.3", "0.3", Q33)); File.SetLastWriteTimeUtc(saving, DateTime.UtcNow.AddMinutes(-1)); var quickest = long.MaxValue;
                  // A wait is 200 ms at least, every time; a busy PC is slow only now and then.
                  for (var i = 0; i < 50 && quickest >= 200; i++)
                  {
                      var watch = System.Diagnostics.Stopwatch.StartNew();
                      Require(PimaxFovea.ResolveSettled(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }) is { Pimax.Mismatch: not null }, "an older file is taken as it is");
                      quickest = Math.Min(quickest, watch.ElapsedMilliseconds);
                  }
                  Require(quickest < 200, "an older file is not waited for");
              }
              finally { PimaxFovea.SettingsPath = before; } }
            // Off is saved two ways: the level −1, or the switch alone with the level kept.
            PimaxQuadViewsSettings Off(string keys) => PimaxFovea.Read(Make("pimax-play-off/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33).TrimEnd('}') + keys + "}"))!;
            Require(Off(",\"runtime_enable_openxr_quadviews_fr\":0,\"runtime_quadviews_rendering_level\":5") is { NativeOff: true, QuadViewsOff: false, Preset: false } kept && Math.Abs(kept.Converted.Width - .33) < 1e-6
                && Off(",\"runtime_enable_openxr_quadviews_fr\":0,\"runtime_quadviews_rendering_level\":-1") is { NativeOff: true, QuadViewsOff: true }
                && Off(",\"runtime_enable_openxr_quadviews_fr\":1,\"runtime_quadviews_rendering_level\":5") is { NativeOff: false } && quick is { NativeOff: false, Enabled: null }, "Off, both ways");
            var quickStale = PimaxFovea.Read(Make("pimax-play-stale-quick/global.json", Saved(0, "0.3", "0.3", "0.3", "0.3", Q33)))!;
            Require(quickStale.Mismatch is { } q && q.Contains("Horizontal FOV shows 33% but the runtime uses 30%") && !q.Contains("Vertical FOV"), quickStale.Mismatch ?? "no mismatch");
            // The per-eye resolution comes from DCS's stereo views, not the Quad Views block logged before them.
            var log = Make("pimax-play-log/dcs.log", "x OpenXR:     View [0]: Recommended Width=1074 Height=1060 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=1074 Height=1060 SampleCount=1\nx OpenXR:     View [2]: Recommended Width=3478 Height=2048 SampleCount=1\nx OpenXR:     View [3]: Recommended Width=3478 Height=2048 SampleCount=1\nx OpenXR:     View [0]: Recommended Width=5424 Height=5356 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=5424 Height=5356 SampleCount=1\n");
            Require(PimaxFovea.ReadEyeResolution(log) == (5424, 5356) && PimaxFovea.ReadEyeResolution(Path.Combine(root, "pimax-play-log/none.log")) is null);
            // Only the head of dcs.log is read (the views are logged as the session starts), shared with a DCS still writing it,
            // and a changed file is read again.
            var stereo = "x OpenXR:     View [0]: Recommended Width=4000 Height=3900 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=4000 Height=3900 SampleCount=1\n";
            var big = Make("pimax-play-log/big.log", stereo + new string('.', PimaxFovea.EyeResolutionHead) + "\n" + stereo.Replace("4000", "9999"));
            using (var writer = new FileStream(big, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite))
                Require(PimaxFovea.ReadEyeResolution(big) == (4000, 3900), "Views beyond the head are not read; the file stays shared");
            File.AppendAllText(log, "x OpenXR:     View [0]: Recommended Width=4000 Height=3900 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=4000 Height=3900 SampleCount=1\n");
            Require(PimaxFovea.ReadEyeResolution(log) == (4000, 3900), "Read again when the file changed");
            Require(PimaxFovea.ParseEyeResolution("x OpenXR:     View [0]: Recommended Width=99999999999 Height=1 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=1 Height=1") is null);
        });
        Test("This profile's focus is edited in Pimax Play's Quick units and maps exactly like Pimax Quick", () =>
        {
            // Quick 25 % × 25 % · 120 % · 15 % is a focus of 0.25 × 0.25 at 1.2, periphery 0.1486.
            Require(PimaxPlayUnits.ShareFromQuickFov(25) == .25 && PimaxPlayUnits.DensityFromCenter(120) == 1.2 && PimaxPlayUnits.PeripheryFromPercent(15) == .1486 && PimaxPlayUnits.PeripheryFromPercent(20) == .1981);
            // Default profiles keep their stored values and show them in Quick units.
            var p = new VrProfile();
            Require(p.FoveaWidth == .57 && p.FoveaHeight == .34 && PimaxPlayUnits.ProfileShort(p) == "57% × 34% · 113% · 19%", PimaxPlayUnits.ProfileShort(p));
            Require(PimaxPlayUnits.ShareFromQuickFov(57) == .57 && PimaxPlayUnits.ShareFromQuickFov(34) == .34);
            for (var q = 10; q <= 90; q++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.QuickFovFromShare(PimaxPlayUnits.ShareFromQuickFov(q))) == q, "FOV " + q);
            for (var c = 50; c <= 200; c++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.CenterFromDensity(PimaxPlayUnits.DensityFromCenter(c))) == c && PimaxPlayUnits.CenterResolution((PimaxPlayUnits.DensityFromCenter(c) - .5) / 2.5) == c, "Center " + c);
            for (var r = 16; r <= 100; r++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.PeripheralPercent(PimaxPlayUnits.PeripheryFromPercent(r))) == r && PimaxPlayUnits.PeripheralResolution((PimaxPlayUnits.PeripheryFromPercent(r) - .01) / .98) == r, "Peripheral " + r);
            // What Pimax Play would store for the same slider gives the same focus through the converter.
            foreach (var q in new[] { 10, 33, 50, 90 })
            {
                var share = PimaxPlayUnits.QuickStored(q);
                var converted = PimaxFovea.Convert(new(share, share, share, share), new(share, share, share, share), .25, .1919, true);
                Require(Math.Abs(converted.RequestedWidth - PimaxPlayUnits.ShareFromQuickFov(q)) < 1e-9, "Quick " + q);
            }
            // Every bundled Quad Views value the editor can produce stays within the profile's validated ranges.
            Require(!ProfileValidation.Validate(p with { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = PimaxPlayUnits.ShareFromQuickFov(90), FoveaHeight = PimaxPlayUnits.ShareFromQuickFov(10), QuadFocusScale = PimaxPlayUnits.DensityFromCenter(200), PeripheralScale = PimaxPlayUnits.PeripheryFromPercent(16) })
                .Any(i => i.Severity == IssueSeverity.Error));
        });
        Test("Vertical focus offset (GitHub #24): 0 as before, Pimax Play's -100 to 100, written for the fixed and the eye-tracked focus only when set, not live", () =>
        {
            var own = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile };
            Require(own.QuadVerticalOffset == 0 && JsonData.Deserialize<VrProfile>("{\"quadViews\":\"QuadViewsFoveated\",\"foveaSource\":\"Profile\",\"foveaHeight\":0.4}")!.QuadVerticalOffset == 0, "0 by default, also for a profile saved before the setting");
            Require(ProfilePresets.All.All(p => p.QuadVerticalOffset == 0), "the built-in profiles have none");
            // 0 writes nothing: settings.cfg is byte for byte what it was, and the layer's own default applies.
            var plain = ConfigurationWriters.QuadViews(own);
            Require(!plain.Contains("_offset", StringComparison.Ordinal), "0: no offset key\n" + plain);
            // Pimax Play's Vertical Offset units: -100 to 100 is the layer's -0.5 to 0.5, and each value shows again as it was set.
            Require(PimaxPlayUnits.StoredFromOffset(-20) == -.1 && PimaxPlayUnits.StoredFromOffset(100) == .5 && PimaxPlayUnits.StoredFromOffset(-100) == -.5 && PimaxPlayUnits.OffsetFromStored(-.05) == -10);
            for (var v = -100; v <= 100; v++)
                Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.OffsetFromStored(PimaxPlayUnits.StoredFromOffset(v))) == v && PimaxPlayUnits.VerticalOffset(PimaxPlayUnits.StoredFromOffset(v)) == v, "Vertical offset " + v);
            // Negative is down (Quad Views adds it to the gaze point's y, up positive): the same value for both focus kinds, like the sizes.
            var down = own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-20) };
            var text = ConfigurationWriters.QuadViews(down); var lines = text.Split('\n').Select(l => l.Trim()).ToArray();
            Require(lines.Contains("vertical_focus_offset=-0.1") && lines.Contains("vertical_fixed_offset=-0.1") && !text.Contains("horizontal_focus_offset", StringComparison.Ordinal) && !text.Contains("horizontal_fixed_offset", StringComparison.Ordinal), text);
            Require(Array.IndexOf(lines, "vertical_focus_offset=-0.1") > Array.IndexOf(lines, "[exe:DCS]") && Array.IndexOf(lines, "vertical_focus_offset=-0.1") == Array.IndexOf(lines, "vertical_focus_section=0.34") + 2, "in DCS's section, after the focus sizes");
            Require(text.Replace("vertical_fixed_offset=-0.1\n", "").Replace("vertical_focus_offset=-0.1\n", "") == plain, "nothing else in settings.cfg changes");
            var fixedText = ConfigurationWriters.QuadViews(down with { Gaze = GazeMode.Fixed, QuadVerticalOffset = .25 });
            Require(fixedText.Contains("force_no_eye_tracking=1") && fixedText.Contains("vertical_fixed_offset=0.25\n") && fixedText.Contains("vertical_focus_offset=0.25\n"), "a fixed focus area takes it too\n" + fixedText);
            Require(ConfigurationWriters.QuadViews(own with { QuadVerticalOffset = .8 }).Contains("vertical_focus_offset=0.5\n") && !ConfigurationWriters.QuadViews(own with { QuadVerticalOffset = double.NaN }).Contains("_offset", StringComparison.Ordinal), "never more than the layer takes");
            Require(!ConfigurationWriters.QuadViews(down with { QuadViewsLayerDirectory = @"C:qv" }).Contains("_offset", StringComparison.Ordinal) && !ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, QuadViewsLayerDirectory = @"C:qv" }).Any(i => i.Code == "quad-offset-gaze"),
                "not with an alternative provider: without the bundled gaze export the pupil shift layer would take the moved focus centre for the gaze");
            // Range: the layer's -0.5 to 0.5.
            foreach (var ok in new[] { -.5, -.1, 0, .5 }) Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = ok }).Any(i => i.Code == "quad-vertical-offset"), "allowed: " + ok);
            foreach (var bad in new[] { -.505, .51, 3, double.NaN, double.PositiveInfinity })
                Require(ProfileValidation.Validate(own with { QuadVerticalOffset = bad }).Any(i => i.Code == "quad-vertical-offset" && i.Severity == IssueSeverity.Error && i.Message == "Vertical position: allowed range -100 to 100."), "refused: " + bad);
            // Beyond the fully sharp part of the focus area (half-height 0.34 less the 2 x 0.2 edge band: 0.204, Vertical offset 40.8) the point looked at loses detail.
            Require(Math.Abs(VrProfile.QuadSharpHalfHeight(own) - .204) < 1e-12 && Math.Abs(VrProfile.QuadSharpHalfHeight(own with { FoveaHeight = 1, QuadEdgeBlend = 0 }) - .891) < 1e-12);
            Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-40) }).Any(i => i.Code == "quad-offset-gaze"), "-40 keeps the gaze in full detail");
            var far = ProfileValidation.Validate(own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-41) }).Single(i => i.Code == "quad-offset-gaze");
            Require(far.Severity == IssueSeverity.Warning && far.Message == "Vertical position -41 moves the focus area so far that the point you look at is no longer in full detail. With this Focus height and Focus edge blending, stay within ±40.", far.Message);
            Require(ProfileValidation.Validate(own with { Gaze = GazeMode.Fixed, QuadVerticalOffset = .3 }).Single(i => i.Code == "quad-offset-gaze").Message.StartsWith("Vertical position 60 moves the focus area so far that the middle of the view is no longer in full detail."), "a fixed focus area: the middle of the view");
            Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, FoveaSource = FoveaSource.PimaxPlay }).Any(i => i.Code == "quad-offset-gaze")
                && !ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code == "quad-offset-gaze"), "only where the offset is written");
            Require(!ProfileValidation.Validate(down).Any(i => i.Message.Contains("experimental", StringComparison.OrdinalIgnoreCase)), "no warning for using it");
            // One of the profile's own focus values: Pimax Play's takes its place with Pimax Play's values, and it is written when the profile's own are (Quad View Off in Pimax, or no Pimax Play settings). A Pimax preset has no offset either.
            var follows = down with { FoveaSource = FoveaSource.PimaxPlay };
            var custom = PimaxFovea.Resolve(follows, Make("pimax-offset/custom.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_vertical_focus_offset\":-0.05}"));
            Require(custom.Applies && custom.Pimax!.Play.VerticalOffset == -10 && custom.Profile.QuadVerticalOffset == -.05 && ConfigurationWriters.QuadViews(custom.Profile).Contains("vertical_fixed_offset=-0.05\nvertical_focus_offset=-0.05\n"), "Pimax Play's values: its own Vertical Offset, not the profile's");
            var preset = PimaxFovea.Resolve(follows, Make("pimax-offset/preset.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":-1}"));
            Require(PimaxFovea.Resolve(follows, Make("pimax-offset/balanced.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":1}")).Profile.QuadVerticalOffset == 0, "a Pimax preset: its measured focus has no vertical offset");
            Require(preset.Pimax is { Preset: true } && preset.Profile.QuadVerticalOffset == -.1 && PimaxFovea.Resolve(follows, Path.Combine(root, "pimax-offset/none.json")).Profile.QuadVerticalOffset == -.1, "the profile's own values: its offset too");
            var writtenCustom = AppliedFovea.From(custom.Profile, "s");
            Require(writtenCustom.QuadVerticalOffset == -.05 && AppliedFovea.From(preset.Profile, "s").QuadVerticalOffset == -.1 && PimaxFovea.SameFovea(custom.Profile, writtenCustom) && !PimaxFovea.SameFovea(custom.Profile with { QuadVerticalOffset = -.1 }, writtenCustom), "pimax-fovea.json records the offset written");
            Require(JsonData.Deserialize<AppliedFovea>("{\"stamp\":null,\"foveaWidth\":0.43,\"foveaHeight\":0.66,\"quadFocusScale\":1.125,\"peripheralScale\":0.198,\"quadEdgeBlend\":0.2}")!.QuadVerticalOffset == 0
                && JsonData.Deserialize<AppliedFovea>(JsonData.Serialize(AppliedFovea.From(preset.Profile, "s"))) == AppliedFovea.From(preset.Profile, "s"), "a pimax-fovea.json from before the setting wrote none");
            // profile.json and a preset file keep it.
            var json = JsonData.Serialize(down);
            Require(json.Contains("\"quadVerticalOffset\": -0.1") && JsonData.Deserialize<VrProfile>(json) == down, "profile.json round trip");
            var store = new PresetStore(Path.Combine(root, "offset-presets")); Directory.CreateDirectory(store.Root);
            File.WriteAllText(store.PathOf("Gauges"), json); File.WriteAllText(store.PathOf("Before"), "{\"quadViews\":\"QuadViewsFoveated\"}");
            Require(JsonData.Deserialize<VrProfile>(File.ReadAllText(store.PathOf("Gauges")))!.QuadVerticalOffset == -.1 && JsonData.Deserialize<VrProfile>(File.ReadAllText(store.PathOf("Before")))!.QuadVerticalOffset == 0, "a preset keeps it; an older preset has none");
            // Like the focus sizes it waits for the next launch: Quad Views reads these keys when DCS starts (dcsvr_live.h reloads the post-process keys only).
            Require(LiveSettings.Find("quadVerticalOffset") is null && LiveSettings.Find("foveaWidth") is null && LiveSettings.Find("foveaHeight") is null, "not a live setting, like Horizontal and Vertical FOV");
            Require(!LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_focus_offset", "-0.1", "0") && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_fixed_offset", "-0.1", "0") && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_focus_section", "0.4", "0.34"), "its keys are not written live");
            // Foveated frame generation takes the focus area from the two layers' fields of view: the offset changes nothing it is told.
            var fg = down with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true };
            Require(fg.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(fg).Contains("dcsvr_two_layers=2") && ConfigurationWriters.QuadViews(fg).Contains("vertical_focus_offset=-0.1\n") && !ProfileValidation.Validate(fg).Any(i => i.Code is "quad-vertical-offset" or "quad-offset-gaze"), "with foveated frame generation too");
        });
        Test("Head angle moves fixed focus only and keeps the pilot's offsets", () =>
        {
            var fixedView = new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed,
                QuadVerticalOffset = -.1, QuadHorizontalOffset = .05 };
            var on = fixedView with { QuadHeadFocus = true, QuadHeadYawGain = -.2, QuadHeadPitchDeadzone = 3 };
            var text = ConfigurationWriters.QuadViews(on);
            Require(!fixedView.UsesHeadFocus && !(on with { Gaze = GazeMode.EyeTracked }).UsesHeadFocus
                && !(on with { QuestPro = true }).UsesHeadFocus && !(on with { QuadViewsLayerDirectory = "custom" }).UsesHeadFocus,
                "fixed focus on Quest 3 with bundled Quad Views only");
            foreach (var line in new[] { "vertical_fixed_offset=-0.1", "horizontal_fixed_offset=0.05", "dcsvr_head_focus=1",
                "dcsvr_head_yaw_gain=-0.2", "dcsvr_head_pitch_deadzone=3" })
                Require(text.Contains(line, StringComparison.Ordinal), line);
            Require((on with { EngineOptimizations = false }).EngineModuleRequired, "The DCS view command needs the Lua hook");
        });
        Test("Profile migration: a Horizontal position set by hand keeps the focus area in its place on the corrected centre", () =>
        {
            var state = Path.GetFullPath(Path.Combine(root, "migration-horizontal")); Directory.CreateDirectory(Path.Combine(state, "presets"));
            var own = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile, Gaze = GazeMode.Fixed, QuadVerticalOffset = -.1 };
            string Saved(string name) => File.ReadAllText(Path.Combine(state, "presets", name + ".json"));
            void Put(string name, double offset, GazeMode gaze = GazeMode.Fixed) => File.WriteAllText(Path.Combine(state, "presets", name + ".json"), JsonData.Serialize(own with { QuadHorizontalOffset = offset, Gaze = gaze }));
            // -20 on the slider is 5% of the view toward the nose of the old centre: 2.1% of the new one, -8 on the slider.
            Put("inward", -.1); Put("outward", .05); Put("mended by hand", -.06); Put("far", .48); Put("eyes", -.2, GazeMode.EyeTracked); Put("centred", 0); Put("broken", .9);
            var centred = Saved("centred"); var broken = Saved("broken");
            new DraftStore(state).Save(own with { QuadHorizontalOffset = -.1 }, @"C:\DCS\bin\DCS.exe", null);
            var applied = Path.Combine(state, "applied.json"); File.WriteAllText(applied, JsonData.Serialize(own with { QuadHorizontalOffset = -.1 })); var appliedText = File.ReadAllText(applied);
            var log = new List<string>(); var start = ProfileMigrations.AtStart(state, applied, log.Add);
            double Now(string name) => JsonData.Deserialize<VrProfile>(Saved(name)).QuadHorizontalOffset;
            Require(start.Ran.Contains(ProfileMigrations.HorizontalFromAhead) && Now("inward") == -.04 && Now("outward") == .11 && Now("mended by hand") == 0 && Now("far") == .5 && Now("eyes") == -.14, $"{Now("inward")} {Now("outward")} {Now("mended by hand")} {Now("far")} {Now("eyes")}");
            Require(!Saved("mended by hand").Contains("-0", StringComparison.Ordinal) || Saved("mended by hand").Contains("-0.1", StringComparison.Ordinal), "never -0");
            Require(Saved("centred") == centred && Saved("broken") == broken, "0 was never placed; a value out of range is left to the page");
            Require(new DraftStore(state).Load()!.Profile == own with { QuadHorizontalOffset = -.04 } && PimaxPlayUnits.JsRound(PimaxPlayUnits.OffsetFromStored(-.04)) == -8, "the draft: -8 on the slider");
            Require(start.MigratedApplied is { QuadHorizontalOffset: -.04 } shown && File.ReadAllText(applied) == appliedText && ProfileMigrations.Status(own with { QuadHorizontalOffset = -.1 }, shown)!.StartsWith("Horizontal position now counts from straight ahead", StringComparison.Ordinal), "said with the applied profile");
            Require(ProfileMigrations.Status(own with { Gaze = GazeMode.EyeTracked, QuadHorizontalOffset = -.1 }, own with { Gaze = GazeMode.EyeTracked, QuadHorizontalOffset = -.04 }) is null, "not in use: nothing to say");
            Require(!ProfileMigrations.Run(state).Contains(ProfileMigrations.HorizontalFromAhead) && Now("inward") == -.04, "once");
            // An imported file: by its date; one with a key of this version is its own.
            var file = JsonData.Serialize(own with { QuadHorizontalOffset = -.1 }); DateTime before = new(2026, 12, 24, 12, 0, 0, DateTimeKind.Utc), after = new(2027, 1, 20, 0, 0, 0, DateTimeKind.Utc);
            double Import(string json, DateTime when) => JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(json, when)).QuadHorizontalOffset;
            Require(Import(file, before) == -.04 && Import(file, after) == -.1 && Import(JsonData.Serialize(own with { QuadHorizontalOffset = -.1, QuadHeadFocus = true }), before) == -.1, "imported");
        });
        Test("Horizontal fixed offset (GitHub #58): mirrored per eye by the layer, written for a fixed focus only when set, 0 as before", () =>
        {
            // The bundled layer (external/quadviews layer.cpp, populateFovTables): the left eye's resting point gets -offset, the right
            // eye's +offset, in the view's normalised x (2 wide, right positive): a positive value is outward, a negative one inward.
            var own = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile, Gaze = GazeMode.Fixed };
            Require(own.QuadHorizontalOffset == 0 && JsonData.Deserialize<VrProfile>("{\"quadViews\":\"QuadViewsFoveated\",\"gaze\":\"Fixed\"}")!.QuadHorizontalOffset == 0 && ProfilePresets.All.All(p => p.QuadHorizontalOffset == 0), "0 by default, old profiles and built-in presets too");
            var plain = ConfigurationWriters.QuadViews(own);
            Require(!plain.Contains("_offset", StringComparison.Ordinal), "0: no offset key");
            var inward = own with { QuadHorizontalOffset = PimaxPlayUnits.StoredFromOffset(-20) };
            var text = ConfigurationWriters.QuadViews(inward);
            Require(inward.QuadHorizontalOffset == -.1 && text.Contains("horizontal_fixed_offset=-0.1\n") && !text.Contains("horizontal_focus_offset", StringComparison.Ordinal)
                && text.Replace("\nhorizontal_fixed_offset=-0.1", "") == plain, "only its own line is added\n" + text);
            var both = ConfigurationWriters.QuadViews(inward with { QuadVerticalOffset = -.1 });
            Require(both.Contains("vertical_fixed_offset=-0.1\n") && both.Contains("horizontal_fixed_offset=-0.1\n"), "next to the vertical offset");
            // Not written where it would do nothing or something else: eye tracked, Pimax Play's values, Pimax native, another build.
            Require(!ConfigurationWriters.QuadViews(inward with { Gaze = GazeMode.EyeTracked }).Contains("horizontal_fixed_offset", StringComparison.Ordinal), "eye tracked: not written");
            Require(!ConfigurationWriters.QuadViews(inward with { QuadViewsLayerDirectory = @"C:qv" }).Contains("_offset", StringComparison.Ordinal), "another Quad Views build: not written");
            var pimax = PimaxFovea.Resolve(inward with { FoveaSource = FoveaSource.PimaxPlay }, Make("pimax-hoffset/global.json", PimaxJson(0, .33, .33, .33, .33)));
            Require(pimax.Applies && pimax.Profile.QuadHorizontalOffset == 0 && AppliedFovea.From(pimax.Profile, "s").QuadHorizontalOffset == 0
                && !PimaxFovea.SameFovea(pimax.Profile with { QuadHorizontalOffset = -.1 }, AppliedFovea.From(pimax.Profile, "s")), "Pimax Play's values: none, and pimax-fovea.json records it");
            Require(ConfigurationWriters.QuadViews(inward with { QuadHorizontalOffset = .9 }).Contains("horizontal_fixed_offset=0.5\n"), "never more than the layer takes");
            // Range and the warning when the middle of the view leaves the sharp part (width 0.57, blending 0.2: sharp to 0.342).
            foreach (var bad in new[] { -.51, .6, double.NaN })
                Require(ProfileValidation.Validate(own with { QuadHorizontalOffset = bad }).Any(i => i.Code == "quad-horizontal-offset" && i.Severity == IssueSeverity.Error && i.Message == "Horizontal position: allowed range -100 to 100."), "refused: " + bad);
            Require(!ProfileValidation.Validate(own with { QuadHorizontalOffset = PimaxPlayUnits.StoredFromOffset(-68) }).Any(i => i.Code == "quad-offset-side"), "-68 keeps the middle sharp");
            Require(ProfileValidation.Validate(own with { QuadHorizontalOffset = PimaxPlayUnits.StoredFromOffset(-69) }).Single(i => i.Code == "quad-offset-side").Message.StartsWith("Horizontal position -69 moves the focus area so far"), "-69 warns");
            Require(!ProfileValidation.Validate(own with { QuadHorizontalOffset = -.4, Gaze = GazeMode.EyeTracked }).Any(i => i.Code == "quad-offset-side"), "eye tracked: no warning, nothing written");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(inward)) == inward && JsonData.Serialize(inward).Contains("\"quadHorizontalOffset\": -0.1"), "profile.json round trip");
        });

        Test("Profiles saved without foveaSource keep their own focus values; new profiles follow Pimax Play", () =>
        {
            Require(new VrProfile().FoveaSource == FoveaSource.PimaxPlay && ProfilePresets.All.All(p => p.FoveaSource == (p.Runtime == RuntimeKind.VirtualDesktop ? FoveaSource.Profile : FoveaSource.PimaxPlay)),
                "New profiles and presets follow Pimax Play (Virtual Desktop presets use their own values)");
            var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .44 }))!.AsObject();
            Require(JsonData.Deserialize<VrProfile>(node.ToJsonString()).FoveaSource == FoveaSource.PimaxPlay, "A saved source is kept");
            node.Remove("foveaSource");
            var legacy = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            Require(legacy.FoveaSource == FoveaSource.Profile && legacy.FoveaWidth == .44, "A profile saved before the setting keeps its own values");
            Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FoveaSource == FoveaSource.Profile);
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(legacy)) == legacy, "Saving it again writes the source");
            // Import, and the applied profile.json the interface shows at startup, read through the same JSON reader.
            var file = Make("legacy-fovea/profile.json", node.ToJsonString());
            Require(new ControlService(root, Path.Combine(root, "legacy-fovea/state")).LoadProfile(file).FoveaSource == FoveaSource.Profile, "Import");
            Require(JsonData.Deserialize<VrProfile>(File.ReadAllText(file)) is { FoveaSource: FoveaSource.Profile, FoveaWidth: .44 }, "Applied profile.json at startup");
            Throws<System.Text.Json.JsonException>(() => JsonData.Deserialize<VrProfile>("{\"foveaSource\":\"PimaxPlay\",\"fakeSetting\":1}"));
        });
        Test("Default focus values are Pimax Play's Fine 33/10 · 33/33 as converted", () =>
        {
            var p = new VrProfile();
            Require(p.FoveaWidth == .57 && p.FoveaHeight == .34 && p.QuadFocusScale == 1.125 && p.PeripheralScale == .19);
            var converted = PimaxFovea.Convert(new(.66, .20, .66, .66), new(.20, .66, .66, .66), .25, .1919, true, fine: true);
            Require(Math.Abs(converted.Width - p.FoveaWidth) < 1e-9 && Math.Abs(converted.Height - p.FoveaHeight) < 1e-9 && converted.FocusScale == p.QuadFocusScale && Math.Abs(converted.PeripheralScale - p.PeripheralScale) < .01);
        });
        Test("Pimax notes say when the focus resolution or periphery is clamped", () =>
        {
            var clamped = PimaxFovea.Read(Make("pimax-clamped/global.json", PimaxJson(1, .66, .20, .66, .66, gaze: 3, periphery: .1)))!;
            Require(clamped.Converted.FocusScale == 2 && clamped.Converted.PeripheralScale == .15);
            var notes = PimaxFovea.Notes(clamped);
            Require(notes.Any(n => n.Contains("clamped to 2×")) && notes.Any(n => n.Contains("clamped to 0.15×")), string.Join("\n", notes));
            var normal = PimaxFovea.Notes(PimaxFovea.Read(Make("pimax-normal/global.json", PimaxJson(1, .66, .20, .66, .66)))!);
            Require(!normal.Any(n => n.Contains("clamped")));
        });
        Test("Applied profile.json keeps the user's focus values; Pimax Play's converted values go to the provider and pimax-fovea.json", () =>
        {
            var source = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
            var quadDir = Path.Combine(root, "fovea-saved/dist/components/quadviews"); Directory.CreateDirectory(quadDir);
            foreach (var name in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
            { File.Copy(Path.Combine(source, name), Path.Combine(quadDir, name)); File.WriteAllText(Path.Combine(quadDir, name + ".sha256"), Hashing.FileSha256(Path.Combine(quadDir, name))); }
            var exe = Make("fovea-saved/bin/DCS.exe", "fixture"); var options = Make("fovea-saved/options.lua", Lua);
            var runtime = Make("fovea-saved/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("fovea-saved/runtime.dll", "fixture");
            var pimax = Make("fovea-saved/global.json", PimaxJson(1, .66, .20, .66, .66));
            var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
            try
            {
                var service = new ControlService(Path.Combine(root, "fovea-saved/dist"), Path.Combine(root, "fovea-saved/state"));
                var draft = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .44, FoveaHeight = .41, QuadFocusScale = 1.3, PeripheralScale = .5 };
                var plan = service.Preview(draft, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
                string Text(string file) => Encoding.UTF8.GetString(plan.Files.Single(f => Path.GetFileName(f.Path) == file).Content);
                Require(JsonData.Deserialize<VrProfile>(Text("profile.json")) == draft, "profile.json holds the user's own draft");
                Require(Text("settings.cfg").Contains("horizontal_focus_section=0.57") && Text("settings.cfg").Contains("peripheral_multiplier=0.198062") && Text("settings.cfg").Contains("focus_multiplier=1.125"), "The provider gets Pimax's values");
                var written = JsonData.Deserialize<AppliedFovea>(Text(AppliedFovea.FileName));
                Require(written.Stamp == PimaxFovea.Read(pimax)!.Stamp && Math.Abs(written.FoveaWidth - .57) < 1e-9 && Math.Abs(written.FoveaHeight - .34) < 1e-9);
                var journal = service.Apply(plan).Current;
                var saved = journal.Entries.Single(e => Path.GetFileName(e.Path) == "profile.json").Path;
                VrProfile Applied() => JsonData.Deserialize<VrProfile>(File.ReadAllText(saved));
                Require(Applied() == draft && PimaxFovea.ChangedSinceApply(Applied(), PimaxFovea.ReadApplied(saved)) is null, "Unchanged Pimax values are not reported");
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
                Require(PimaxFovea.ChangedSinceApply(Applied(), PimaxFovea.ReadApplied(saved)) is { } changed && changed.Contains("Pimax Play now: Quick 33% × 33% · 113% · 20%"), "Launch warns after a Pimax change");
                Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua && !File.Exists(saved) && !File.Exists(Path.Combine(Path.GetDirectoryName(saved)!, AppliedFovea.FileName)));
                // A profile that uses its own values writes no pimax-fovea.json.
                Require(service.Preview(draft with { FoveaSource = FoveaSource.Profile }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }).Files.All(f => Path.GetFileName(f.Path) != AppliedFovea.FileName));
            }
            finally { PimaxFovea.SettingsPath = previous; }
        });
    }
}
