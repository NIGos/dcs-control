using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Fast head-turn compensation in the app (docs/EDGE_LEAD.md): the setting, the keys for OFXR and Quad Views, loading OFXR for it,
/// Live mode and what is said about it.</summary>
static class HeadTurnCompensationTests
{
    static readonly VrProfile Quad = new() { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Off };
    static readonly VrProfile Foveated = Quad with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true };
    static VrProfile On(VrProfile p) => p with { HeadTurnCompensation = true };
    static Dictionary<string, string> Ofxr(VrProfile p) => IniFile.Parse(ConfigurationWriters.Ofxr(p, "C:/bin"));
    static Dictionary<string, string> QuadKeys(VrProfile p) => IniFile.Parse(ConfigurationWriters.QuadViews(p));
    static string Text(E2eFixture f, string file) => IniFile.Decode(File.ReadAllBytes(LiveEntry(f, file).Path));

    /// <summary>An OFXR in the distribution that reads the option's keys, as the layer names them (UTF-16).</summary>
    static E2eFixture Pc(string name, bool readsTheKeys = true)
    {
        var f = E2e(name);
        var layer = Path.Combine(f.Service.DistributionRoot, "components/ofxr", LiveSettings.OfxrLayerFile);
        File.WriteAllBytes(layer, [.. "MZ ofxr fork (fixture) "u8, .. readsTheKeys ? Encoding.Unicode.GetBytes("edge_lead") : []]);
        AtomicFile.WriteText(layer + ".sha256", Hashing.FileSha256(layer));
        return f;
    }

    static VrProfile Applied(E2eFixture f, VrProfile p)
    {
        var draft = ProfileValidation.ResolveFeatures(p with { Id = "edges", Name = "Edges", RefreshFromHeadset = false, FoveaSource = FoveaSource.Profile, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45 });
        var sync = f.Service.SyncApplied(draft, E2eInventory(f));
        Require(sync.Kind == LaunchSyncKind.Applied, sync.Message);
        return draft;
    }

    static IReadOnlyList<string> Tagged(E2eFixture f) { var applied = f.Service.ReadAppliedProfile()!; return LiveSettings.AvailableFields(applied.Profile, applied.Journal, E2eInventory(f).DcsSettings); }
    static LiveApplyResult Live(E2eFixture f, VrProfile draft) => WhileDcsRuns(f, () => f.Service.ApplyLive(draft, E2eInventory(f)));

    public static void Register()
    {
        Test("Fast head-turn compensation: off in a new profile, in every preset and in an old one, saved only when on, and any value it does not know is off", () =>
        {
            Require(!new VrProfile().HeadTurnCompensation && ProfilePresets.All.All(p => !p.HeadTurnCompensation), "off");
            Require(!JsonData.Serialize(new VrProfile()).Contains("headTurnCompensation", StringComparison.OrdinalIgnoreCase) && ProfilePresets.All.All(p => !JsonData.Serialize(p).Contains("headTurnCompensation", StringComparison.OrdinalIgnoreCase)), "not in a file while off");
            var saved = JsonData.Serialize(On(new VrProfile()));
            Require(saved.Contains("\"headTurnCompensation\": true") && JsonData.Deserialize<VrProfile>(saved) == On(new VrProfile()), saved);
            Require(!JsonData.Deserialize<VrProfile>("{\"id\":\"old\"}").HeadTurnCompensation, "a profile from before");
            foreach (var value in new[] { "null", "false", "\"true\"", "\"maybe\"", "1", "2", "[true]", "{\"on\":true}" })
                Require(JsonData.Deserialize<VrProfile>($"{{\"id\":\"mine\",\"headTurnCompensation\":{value},\"name\":\"Mine\"}}") is { HeadTurnCompensation: false, Name: "Mine", Id: "mine" }, value);
        });
        Test("Fast head-turn compensation: its keys only while it is on, the soft edge only where something draws it, and without the option every file as before", () =>
        {
            foreach (var (what, p, rim, quadRim) in new[]
            {
                ("foveated frame generation", Foveated, true, false),
                ("NVIDIA with Quad Views, not foveated", Foveated with { FrameGenFoveated = false }, false, false),
                ("NVIDIA without Quad Views", new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None }, false, false),
                ("FidelityFX", Foveated with { FrameGen = FrameGeneration.FidelityFx }, false, false),
                ("Quad Views alone", Quad, true, true),
                ("Quad Views from another folder", Quad with { QuadViewsLayerDirectory = @"C:\qv" }, false, false),
                ("Pimax's own Quad Views", Quad with { QuadViews = QuadProvider.PimaxNative }, false, false),
                ("neither", new VrProfile { FrameGen = FrameGeneration.Off, QuadViews = QuadProvider.None }, false, false),
            })
            {
                var on = On(p);
                Require(Ofxr(on).GetValueOrDefault("ofxr.edge_lead") == "1" && Ofxr(on).GetValueOrDefault("ofxr.edge_rim") == (rim ? "2" : null), what + ": OFXR's keys");
                Require(QuadKeys(on).GetValueOrDefault("exe:DCS.dcsvr_edge_rim") == (quadRim ? "2" : null), what + ": Quad Views' key");
                Require(!Ofxr(on).ContainsKey("ofxr.edge_lead_light_ms"), what + ": the developer's key stays out");
                Require(ConfigurationWriters.Ofxr(on, "C:/bin").Replace(rim ? "\nedge_lead=1\nedge_rim=2" : "\nedge_lead=1", "") == ConfigurationWriters.Ofxr(p, "C:/bin")
                    && ConfigurationWriters.QuadViews(on).Replace("\ndcsvr_edge_rim=2", "") == ConfigurationWriters.QuadViews(p), what + ": nothing else changes");
            }
            foreach (var p in ProfilePresets.All.Append(new VrProfile()))
                Require(!ConfigurationWriters.Ofxr(p).Contains("edge_lead") && !ConfigurationWriters.Ofxr(p).Contains("edge_rim") && !ConfigurationWriters.QuadViews(p).Contains("edge_rim"), p.Name + ": off, no key");
            var monitor = On(Foveated with { Desktop = true }).ForLaunch();
            Require(!monitor.UsesHeadTurnCompensation && !Ofxr(monitor).ContainsKey("ofxr.edge_lead") && !QuadKeys(monitor).ContainsKey("exe:DCS.dcsvr_edge_rim"), "Optimizations only: nothing");
        });
        Test("Fast head-turn compensation: OFXR is loaded for it without frame generation and the headset panel, passing DCS's frames on, and not with Optimizations only", () =>
        {
            foreach (var quad in new[] { QuadProvider.None, QuadProvider.QuadViewsFoveated })
            {
                var f = Pc("edges-load-" + quad); var inventory = E2eInventory(f);
                var off = ProfileValidation.ResolveFeatures(Quad with { QuadViews = quad, Id = "edges" }); var on = On(off);
                bool Ini(VrProfile p) => f.Service.Preview(p, inventory).Files.Any(x => Path.GetFileName(x.Path) == LiveSettings.FlowFile);
                string Layers(VrProfile p) => f.Service.Preview(p, inventory).LaunchEnvironment.GetValueOrDefault("XR_ENABLE_API_LAYERS") ?? "";
                Require(!Ini(off) && !Layers(off).Contains("XRFrameBridge") && Ini(on) && Layers(on).Contains("XRFrameBridge"), quad + ": loaded only with the option");
                Require(!Ini(on with { Desktop = true }) && Layers(on with { Desktop = true }) == "", "Optimizations only loads no layer");
                var environment = f.Service.Preview(on, inventory).LaunchEnvironment;
                Require(environment["DCSVR_DIAG_HOTKEY"] == "0:0" && environment["DCSVR_DIAG_OVERLAY"] == "0", "the headset panel stays off");
                // The same quiet file as for the headset panel alone: no generation, no bridge, no log.
                var quiet = ConfigurationWriters.Ofxr(off with { HeadsetPanel = true });
                Require(Ofxr(on)["ofxr.enabled"] == "0" && ConfigurationWriters.Ofxr(on).Replace("\nedge_lead=1", "").Replace("\nedge_rim=2", "") == quiet, "OFXR's file for the panel alone, and the option's keys");
                // The layer is checked before it is planned, as for frame generation.
                File.AppendAllText(Path.Combine(f.Service.DistributionRoot, "components/ofxr", LiveSettings.OfxrLayerFile), "changed");
                Throws<InvalidDataException>(() => f.Service.Preview(on, inventory));
                Require(!Ini(off), "without the option the layer is not looked at");
            }
        });
        Test("Fast head-turn compensation Live: on and off while DCS runs; the soft edge comes with the next start when DCS started without it, and off leaves the file as it was", () =>
        {
            var f = Pc("edges-live"); var draft = Applied(f, Foveated); var before = Text(f, LiveSettings.FlowFile); var quad = Text(f, LiveSettings.QuadFile);
            Require(Tagged(f).Contains("headTurnCompensation") && LiveSettings.PartlyFields(draft).SequenceEqual(["headTurnCompensation"]), "live, the soft edge from the next start");
            var on = Live(f, On(draft));
            Require(on.Applied.SequenceEqual(["headTurnCompensation"]) && on.Waiting.Count == 0 && on.Written.Select(Path.GetFileName).SequenceEqual([LiveSettings.FlowFile]), on.Message);
            var written = IniFile.Parse(Text(f, LiveSettings.FlowFile));
            Require(written["ofxr.edge_lead"] == "1" && !written.ContainsKey("ofxr.edge_rim") && Text(f, LiveSettings.FlowFile).Replace("\nedge_lead=1", "") == before, "the look ahead alone");
            // Another live setting goes with it, and the option stays on.
            var both = Live(f, On(draft) with { NvidiaFlowScale = 75, QuadSharpening = .6 });
            Require(both.Waiting.Count == 0 && Text(f, LiveSettings.FlowFile).Contains("\nedge_lead=1") && Text(f, LiveSettings.QuadFile) != quad && !Text(f, LiveSettings.QuadFile).Contains("edge_rim"), both.Message);
            var off = Live(f, draft);
            Require(off.Waiting.Count == 0 && Text(f, LiveSettings.FlowFile) == before && Text(f, LiveSettings.QuadFile) == quad, "off again: the bytes of the launch: " + off.Message);
            // The next launch has all of it, and then all of it goes off and on again.
            draft = Applied(f, On(Foveated)); before = Text(f, LiveSettings.FlowFile);
            Require(before.Contains("\nedge_lead=1\nedge_rim=2") && Tagged(f).Contains("headTurnCompensation") && LiveSettings.PartlyFields(draft).Count == 0, "started with it: wholly live");
            off = Live(f, draft with { HeadTurnCompensation = false });
            Require(off.Applied.SequenceEqual(["headTurnCompensation"]) && off.Waiting.Count == 0 && Text(f, LiveSettings.FlowFile) == before.Replace("\nedge_lead=1\nedge_rim=2", ""), "off: as a launch without it writes the file");
            Require(Live(f, draft).Waiting.Count == 0 && Text(f, LiveSettings.FlowFile) == before, "on again, with its soft edge");
        });
        Test("Fast head-turn compensation Live without frame generation: both files, and OFXR loaded for it alone stays until DCS closes", () =>
        {
            var f = Pc("edges-live-quad"); var draft = Applied(f, On(Quad)); var flow = Text(f, LiveSettings.FlowFile); var quad = Text(f, LiveSettings.QuadFile);
            Require(flow.Contains("\nenabled=0") && flow.Contains("\nedge_lead=1\nedge_rim=2") && quad.Contains("\ndcsvr_edge_rim=2") && Tagged(f).Contains("headTurnCompensation"), "started with it");
            var off = Live(f, draft with { HeadTurnCompensation = false });
            Require(off.Applied.SequenceEqual(["headTurnCompensation"]) && off.Waiting.Count == 0 && off.Written.Count == 2, off.Message);
            Require(Text(f, LiveSettings.FlowFile) == flow.Replace("\nedge_lead=1\nedge_rim=2", "") && Text(f, LiveSettings.QuadFile) == quad.Replace("\ndcsvr_edge_rim=2", ""), "off in both files, OFXR's stays in place");
            Require(Live(f, draft).Waiting.Count == 0 && Text(f, LiveSettings.FlowFile) == flow && Text(f, LiveSettings.QuadFile) == quad, "on again");
            // The next launch without it takes the layer out.
            Applied(f, Quad);
            Require(f.Service.Originals.ReadCurrent()!.Entries.All(e => Path.GetFileName(e.Path) != LiveSettings.FlowFile) && Text(f, LiveSettings.QuadFile) == quad.Replace("\ndcsvr_edge_rim=2", ""), "not loaded any more");
        });
        Test("Fast head-turn compensation Live: it waits for the next launch where DCS runs without OFXR, or with one that does not know it", () =>
        {
            var without = Pc("edges-wait"); var draft = Applied(without, Quad); var quad = Text(without, LiveSettings.QuadFile);
            var result = Live(without, On(draft));
            Require(!Tagged(without).Contains("headTurnCompensation") && result.Applied.Count == 0 && result.Waiting.SequenceEqual(["headTurnCompensation"]) && result.Written.Count == 0 && Text(without, LiveSettings.QuadFile) == quad, "no OFXR: " + result.Message);
            // Live settings next to it still go through.
            result = Live(without, On(draft) with { QuadSharpening = .6 });
            Require(result.Applied.SequenceEqual(["quadSharpening"]) && result.Waiting.SequenceEqual(["headTurnCompensation"]) && !Text(without, LiveSettings.QuadFile).Contains("edge_rim"), result.Message);
            var older = Pc("edges-older", readsTheKeys: false); draft = Applied(older, Foveated); var flow = Text(older, LiveSettings.FlowFile);
            result = Live(older, On(draft));
            Require(!Tagged(older).Contains("headTurnCompensation") && result.Waiting.SequenceEqual(["headTurnCompensation"]) && result.Written.Count == 0 && Text(older, LiveSettings.FlowFile) == flow, "an OFXR without the keys: " + result.Message);
            // Only what draws a soft edge has one to wait for.
            Require(LiveSettings.PartlyFields(Foveated with { FrameGenFoveated = false }).Count == 0 && LiveSettings.PartlyFields(Foveated with { Desktop = true }).Count == 0 && LiveSettings.PartlyFields(null).Count == 0, "no soft edge there");
        });
        Test("Fast head-turn compensation: the last flight says whether its layer was loaded, and a DCS started without Launch DCS that it was missing", () =>
        {
            RanRow? Row(VrProfile p, bool? layer, string part = "Fast head-turn compensation") => Diagnostics.ConfiguredVsRan(p, null, null, null, null, null, panelLayer: layer).SingleOrDefault(r => r.Part == part);
            Require(Row(Quad, true) is null && Row(On(Quad with { Desktop = true }), false) is null, "no row while it is off");
            Require(Row(On(Quad), true) is { Configured: "on", Mismatch: false, Ran: "its layer (OFXR) was loaded" } && Row(On(Quad), null) is { Mismatch: false, Ran: "no OpenXR layer list in dcs.log" }, "loaded, or not known");
            Require(Row(On(Quad), false) is { Mismatch: true, Ran: "not loaded: DCS had no OFXR layer at this start" }, "not loaded");
            Require(Row(On(Quad), true, "Headset panel") is { Configured: "off", Mismatch: false, Ran: "off (OFXR was loaded for Fast head-turn compensation)" }, "the panel was not loaded by it");
            Require(LaunchNotice.Parts(On(Quad with { QuadViews = QuadProvider.None })).Select(p => p.Key).SequenceEqual(["edges"]) && LaunchNotice.Parts(On(Quad with { Desktop = true })).Count == 0, "a part that needs Launch DCS");
            Require(LaunchNotice.For(On(Quad with { QuadViews = QuadProvider.None }), true)?.Text == "DCS was started without Launch DCS. Fast head-turn compensation from this profile is not active in this flight.", "said by its name");
        });
        Test("Fast head-turn compensation: the OFXR log of the last flight says how many views were turned, and when none could be", () =>
        {
            static string Line(int ms, int result, ulong a, ulong b, ulong c) => $"seq={ms} ms={ms}.0 tid=1 phase=I op=edge_lead result={result} dur_us=0 a={a} b={b} c={c}";
            static ulong Pair(ulong low, ulong high) => low | (high << 32);
            static string Report(params string[] lines) => Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([lines]));
            // Each count starts again with the keys: on, 900 of 1,000; off and on again, 90 of 100 more.
            var flown = Report(Line(1, 1, Pair(1, 2), 5, 3), Line(10, 2, Pair(500, 450), Pair(900, 8000), 0), Line(20, 2, Pair(1000, 900), Pair(1000, 9500), 0), Line(30, 1, 0, 6, 3),
                Line(40, 1, 1, 7, 3), Line(50, 2, Pair(100, 90), Pair(2000, 4000), 0));
            Require(flown.Contains("Fast head-turn compensation: 990 of 1,100 views turned ahead, by 9.5 degrees at most."), flown);
            Require(Report(Line(1, 1, 1, 5, 4)).Contains("Fast head-turn compensation: on, but the headset's runtime gave no way to ask for the head. No view was turned."), "no spaces");
            Require(!Report(Line(1, 1, 0, 5, 3)).Contains("Fast head-turn compensation") && !Report(Line(1, 1, 2, 5, 3), Line(10, 2, Pair(100, 90), 0, 0)).Contains("Fast head-turn compensation"), "off, or only measured: nothing to say");
        });
    }
}
