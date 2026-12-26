using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Live mode: a setting that waits for the next launch changes nothing in the running flight.</summary>
static class LiveWaitingTests
{
    private static VrProfile Draft(string id) => ProfileValidation.ResolveFeatures(new VrProfile
    {
        Id = id, Name = id, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, FoveaSource = FoveaSource.Profile,
        FrameGen = FrameGeneration.Nvidia, RefreshFromHeadset = false, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45, EngineOptimizations = true, DepthBoost = true
    });
    private static LiveApplyResult Live(E2eFixture f, VrProfile draft, InventorySnapshot inventory) => WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    private static void OfxrSwitches(E2eFixture f) =>
        File.WriteAllBytes(LiveEntry(f, LiveSettings.OfxrLayerFile).Path, [.. "MZ"u8, .. "x OFXR_FrameMultiplierPollV1\0 y"u8]);

    public static void Register()
    {
        Test("Live: frame generation that waits for the next launch leaves the eye lead of the running flight", () =>
        {
            var f = E2e("live-wait-lead"); var draft = Draft("live-wait-lead") with { FrameGenFactor = 3 }; var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied");
            var settings = LiveEntry(f, LiveSettings.QuadFile).Path; var before = File.ReadAllBytes(settings);
            string Lead() => IniFile.Parse(File.ReadAllText(settings))["exe:DCS.dcsvr_saccade_lead_ms"];
            Require(Lead() == "85", "3X: " + Lead());
            // This OFXR does not switch the mode in flight: 2X and Off both wait.
            var two = Live(f, draft with { FrameGenFactor = 2 }, inventory);
            Require(two.Waiting.Contains("frameGenFactor") && File.ReadAllBytes(settings).AsSpan().SequenceEqual(before), "2X waits: " + two.Message);
            var off = Live(f, draft with { FrameGen = FrameGeneration.Off, QuadSharpening = .45 }, inventory);
            Require(off.Waiting.Contains("frameGen") && off.Applied.Contains("quadSharpening") && Lead() == "85", "off waits, the rest is live: " + off.Message);
            // One that does: the lead follows with the mode.
            Live(f, draft, inventory); OfxrSwitches(f);
            var live = Live(f, draft with { FrameGenFactor = 2 }, inventory);
            Require(live.Applied.Contains("frameGenFactor") && Lead() == "55", live.Message);
        });
        Test("Live: generated frames that switched are said to be live also while a Quad Views setting waits", () =>
        {
            var f = E2e("live-wait-mode"); var draft = Draft("live-wait-mode") with { FrameGenFactor = 3 }; var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied");
            OfxrSwitches(f);
            var result = Live(f, draft with { FoveaWidth = draft.FoveaWidth - 0.05, FrameGenFactor = 2 }, inventory);
            Require(result.Applied.SequenceEqual(["frameGenFactor"]) && result.Waiting.SequenceEqual(["foveaWidth"])
                && IniFile.Parse(File.ReadAllText(LiveEntry(f, LiveSettings.FlowFile).Path))["ofxr.triple_frame_gen"] == "0", result.Message + " " + string.Join(", ", result.Waiting));
        });
        Test("Live: Fixed focus or Quad Views off for the next launch leaves Depth boost and the light fixes of the running flight", () =>
        {
            var f = E2e("live-wait-gaze"); var draft = Draft("live-wait-gaze"); var inventory = E2eInventory(f);
            Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied");
            var ini = LiveEntry(f, LiveSettings.EngineFile).Path; var before = File.ReadAllBytes(ini);
            Require(IniFile.Parse(File.ReadAllText(ini))["Perception.FixationDepth"] == "1" && draft.ForLaunch().UsesEvenLights, "Depth boost and the light fixes run");
            foreach (var next in new[] { draft with { Gaze = GazeMode.Fixed }, draft with { QuadViews = QuadProvider.None } })
            {
                var waits = Live(f, next, inventory);
                Require(waits.Waiting.Count > 0 && File.ReadAllBytes(ini).AsSpan().SequenceEqual(before), next.Gaze + " " + next.QuadViews + ": " + waits.Message);
            }
            // A setting of the module itself still goes live beside it.
            var beeps = Live(f, draft with { Gaze = GazeMode.Fixed, EngineBeeps = !draft.EngineBeeps }, inventory);
            Require(beeps.Applied.Contains("engineBeeps") && beeps.Waiting.Contains("gaze") && IniFile.Parse(File.ReadAllText(ini))["Perception.FixationDepth"] == "1", beeps.Message);
        });
    }
}
