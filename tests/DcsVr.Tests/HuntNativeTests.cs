using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Frame generation: what is written for the layer and what Last flight says of it afterwards.</summary>
static class HuntNativeTests
{
    public static void Register()
    {
        Test("Motion resolution is NVIDIA's: FidelityFX always runs at its own", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, NvidiaFlowScale = 100 };
            Require(ConfigurationWriters.Ofxr(p).Contains("\nnvidia_input_scale=100") && ConfigurationWriters.Ofxr(p with { FrameGen = FrameGeneration.FidelityFx }).Contains("\nnvidia_input_scale=50"));
        });
        Test("A held frame rate is judged at the headset's own rate when it is known", () =>
        {
            static FrameCap Named(double fps, double hz, int divider) => new(fps, hz, 50, 60, divider);
            Require(Named(60, 120, 2).On(60) is { RefreshHz: 60, Divider: 1 }, "60 of 60: the full rate, no hold");
            Require(Named(72, 72, 1).On(144) is { RefreshHz: 144, Divider: 2, Fps: 72, CappedReports: 50, Reports: 60 }, "72 of 144: held");
            Require(Named(60, 120, 2).On(120) == Named(60, 120, 2) && Named(36, 72, 2).On(null) == Named(36, 72, 2) && Named(36, 72, 2).On(90) == Named(36, 72, 2), "the same rate, an unknown one, one that does not fit");
            Require(new FrameCap(null, null, 1, 1).On(90) == new FrameCap(null, null, 1, 1), "no rate named");
        });
        Test("Time in Native counts in Last flight, and a flight all in Native is no mismatch", () =>
        {
            static string Key(int ms, int now, int before) => $"seq=1 ms={ms}.500 tid=1 phase=I op=adaptive_switch result=228 dur_us=0 a={now} b={before} c=1";
            static string Second(int ms) => $"seq=1 ms={ms}.500 tid=1 phase=I op=latency_status result=12 dur_us=0 a=14012 b=30 c=13888";
            const string head = "seq=1 ms=0.000 tid=1 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208", end = "seq=9 ms=600000.000 tid=1 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=24208";
            FramegenShare? Share(params string[] lines) => LastFlight.ParseOfxr([head, .. lines, end])?.Share;
            Require(Share(Second(1000), Key(2000, 1, 0), Key(302000, 0, 1), Second(303000)) is { SecondsNative: 300, Seconds2x: 2, LiveChanges: 2 }, "Auto, Native, Auto");
            Require(Share(Key(120000, 1, 0)) is { SecondsNative: 480 }, "Native to the end of the log");
            Require(Share(Key(120000, 0, 1), Second(121000)) is { SecondsNative: 120 or 121, Seconds2x: 1 }, "started in Native");
            Require(Share() is null, "no key and no second: nothing known");
            // A mode picked in the app: bits 1 = 3x, 2 = Auto, 4 = Native. It ends the key's choice.
            static string App(int ms, int now, int before) => $"seq=1 ms={ms}.500 tid=1 phase=I op=live_settings result=228 dur_us=0 a={now} b={before} c=0";
            Require(Share(Second(1000), Key(100000, 1, 0), App(200000, 1, 0), Second(201000)) is { SecondsNative: 100, Seconds2x: 2, LiveChanges: 1 }, "the key to Native, then 3x in the app");
            Require(Share(Second(1000), App(100000, 4, 0), App(250000, 0, 4), Second(251000)) is { SecondsNative: 150, Seconds2x: 2 }, "Native in the app, and back");
            Require(Share(App(120000, 1, 4), Second(121000)) is { SecondsNative: 120 or 121 }, "started in Native, 3x picked in the app");
            Require(Share(Key(100000, 0, 1), App(200000, 1, 4), Second(201000)) is { SecondsNative: 100 or 101 }, "started in Native, left by the key before the app's change");
            Require(Share(Key(100000, 1, 0), App(200000, 4, 0)) is { SecondsNative: 500 }, "Native in the app while the key had it");
            Require(LastFlight.OfxrKeep(App(1, 4, 0)) && !LastFlight.OfxrKeep(App(1, 4, 0).Replace("result=228", "result=1")), "the app's change reaches the parser");
            var profile = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = VrProfile.FrameGenNative, DiagnosticRecorder = true };
            var flight = new FlightSummary(DateTimeOffset.Now.AddMinutes(-10), DateTimeOffset.Now, true, null, null, null, null, null, null, null, FramegenLog: true);
            RanRow Row(VrProfile p, FlightSummary f) => Diagnostics.ConfiguredVsRan(p, f, null, null, null, null, null, null).Single(r => r.ToString().Contains("Frame generation (OFXR)", StringComparison.Ordinal));
            Require(profile.StartsNative && Row(profile, flight) is { Mismatch: false } row && row.ToString().Contains("Native, no generated frames", StringComparison.Ordinal), Row(profile, flight).ToString());
            Require(Row(profile, flight with { FramegenLog = false }).Mismatch && Row(profile with { FrameGenFactor = 2 }, flight).Mismatch, "no log, or 2x asked and none made: still one");
        });
    }
}
