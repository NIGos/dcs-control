using System.Diagnostics.CodeAnalysis;
using System.Globalization;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>The headset's refresh rate as read from the headset software, and where it came from.</summary>
public sealed record HeadsetRefreshFact(double Hz, string Source);

/// <summary>
/// The refresh rate the headset runs at, read instead of asked. Pimax Play stores only an index of its display timing
/// (profile.json display_timing_selection, which varies by headset), so the rate is read from its runtime log
/// (%LOCALAPPDATA%\Pimax\runtime, <see cref="ReadPimaxPanel"/>), and only while the headset runs: one rate for the interface,
/// Match refresh and DCS's engine module, or none. A past session's rate is never used: the pilot may have changed it since.
/// On the Sboys route SteamVR's preferred refresh rate is read from steamvr.vrsettings. Nothing is ever written.
/// </summary>
public static partial class HeadsetRefresh
{
    /// <summary>The Pimax runtime's logs (the compositor's live rate); replaceable for tests.</summary>
    public static string PimaxRuntimeFolder { get; set; } = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Pimax", "runtime");
    /// <summary>The local time the log's last lines are compared with; replaceable for tests.</summary>
    public static Func<DateTime> Clock { get; set; } = () => DateTime.Now;
    /// <summary>SteamVR's settings, looked up at each read: SteamVR may be installed or first started while the app is open.
    /// Replaceable for tests; null looks it up again.</summary>
    [AllowNull] public static string SteamVrSettings { get => field ?? DetectionSources.OpenVrSettings(); set; }

    private sealed record Cached(string Key, HeadsetRefreshFact? Fact, long At);
    // Read by the interface, the checks and the launch at once: one immutable entry, swapped whole.
    private static Cached? _detectCache;

    /// <summary>The refresh rate of the profile's headset route, or null when it is not known now.</summary>
    /// <remarks>PICO Connect's is not read: a SteamVR beside it has a rate of its own.</remarks>
    public static HeadsetRefreshFact? Detect(VrProfile profile) => profile.OnPicoConnect ? null : Detect(profile.Runtime);

    internal static HeadsetRefreshFact? Detect(RuntimeKind runtime)
    {
        // One answer for 3 s: a page refresh, its checks and the frame-rate summary ask several times and must agree.
        var key = runtime + "|" + PimaxRuntimeFolder + "|" + SteamVrSettings;
        var now = Environment.TickCount64;
        if (Volatile.Read(ref _detectCache) is { } cached && cached.Key == key && now - cached.At < 3000) return cached.Fact;
        // Virtual Desktop's refresh rate is not read (the profile's value is used).
        var fact = runtime switch
        {
            RuntimeKind.SboysSteamVr => SetupDetection.ReadSteamVrRefresh(SteamVrSettings) is { } steam ? new HeadsetRefreshFact(steam, "SteamVR") : null,
            RuntimeKind.VirtualDesktop => null,
            _ => ReadPimaxPanel(PimaxRuntimeFolder, Clock()) is { } hz ? new HeadsetRefreshFact(hz, "Pimax Play") : null
        };
        Volatile.Write(ref _detectCache, new Cached(key, fact, now));
        return fact;
    }

    /// <summary>The variable that tells DCS's engine module the headset's rate, so it never takes an uncapped frame rate for
    /// a fraction of another one.</summary>
    public const string LaunchVariable = "DCSVR_HEADSET_HZ";

    /// <summary>The rate for <see cref="LaunchVariable"/>: the Pimax panel's, confirmed by the compositor just now
    /// (<see cref="ReadPimaxPanel"/>). Null on the other routes (SteamVR's preferred rate is a setting, not a measurement):
    /// a wrong rate would hide a real hold, while without one the module compares with the common rates.</summary>
    public static string? ForModule(VrProfile profile) =>
        !profile.Desktop && profile.Runtime is not (RuntimeKind.SboysSteamVr or RuntimeKind.VirtualDesktop) && ReadPimaxPanel(PimaxRuntimeFolder, Clock()) is { } hz
            ? hz.ToString("0.#", CultureInfo.InvariantCulture) : null;

    [GeneratedRegex(@"eyeSize h:.*\brefresh_rate:(\d+(?:\.\d+)?)")] private static partial Regex PanelRate();
    [GeneratedRegex(@"^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})[^\]]*\].*rendering fps:\(a:[\d.]+,c:(\d+(?:\.\d+)?)\)(?: Missed:\(a:\d+,c:(\d+))?")] private static partial Regex TimedCompositorRate();

    // What was read of one server log so far: complete lines up to End. One immutable entry, swapped whole.
    private sealed record PanelLog(string Path, long End, double? Panel, (DateTime At, bool Agrees)[] Last);
    private static PanelLog? _panelLog;

    /// <summary>
    /// The panel's rate as the newest server log states it ("eyeSize ... refresh_rate:89.999863", written when the headset
    /// starts), when the compositor's last five reports, the newest at most 10 s before <paramref name="now"/>, agree with
    /// it. Else null. The compositor alone is not enough: it reports half the panel's rate for up to half a minute after
    /// some starts (5 of 40 logs), and an earlier rate stays in the log. A report agrees within 1.5 %; in standby, where the
    /// compositor draws about 13 frames a second, drawn and missed frames together agree within 8 % (84 to 91 at 90 Hz in
    /// 585 of 588 standby reports; the half rate counts no missed frames).
    /// </summary>
    internal static double? ReadPimaxPanel(string folder, DateTime now)
    {
        PanelLog read;
        try
        {
            var log = Directory.Exists(folder) ? new DirectoryInfo(folder).GetFiles("pvr_srv_log_*.txt").OrderByDescending(f => f.LastWriteTimeUtc).FirstOrDefault() : null;
            if (log is null) return null;
            // The panel's line is near the start of the log: read whole once (1.3 MB at most in 40 logs), then only what was added.
            using var stream = SharedFile.Open(log.FullName);
            read = Volatile.Read(ref _panelLog) is { } before && before.Path == log.FullName && before.End <= stream.Length ? before : new(log.FullName, 0, null, []);
            var added = new byte[stream.Length - read.End];
            stream.Position = read.End;
            // A line still being written is read the next time.
            var end = Array.LastIndexOf(added, (byte)'\n', Math.Max(0, stream.ReadAtLeast(added, added.Length, throwOnEndOfStream: false) - 1)) + 1;
            if (end > 0) Volatile.Write(ref _panelLog, read = Add(read, System.Text.Encoding.UTF8.GetString(added, 0, end), read.End + end));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
        return read.Panel is { } panel && read.Last.Length == 5 && (now - read.Last[^1].At).Duration() <= TimeSpan.FromSeconds(10) && read.Last.All(r => r.Agrees) ? Math.Round(panel, 1) : null;
    }

    private static PanelLog Add(PanelLog before, string text, long end)
    {
        var panel = before.Panel; var last = new Queue<(DateTime At, bool Agrees)>(before.Last);
        foreach (var line in text.Split('\n'))
        {
            if (line.Contains("eyeSize h:", StringComparison.Ordinal))
            {
                // Reports before the headset's new line say nothing about the new rate.
                if (PanelRate().Match(line) is { Success: true } m && Parse(m.Groups[1].Value) is >= 50 and <= 240 and var hz) { panel = hz; last.Clear(); }
            }
            else if (line.Contains("rendering fps:", StringComparison.Ordinal) && TimedCompositorRate().Match(line) is { Success: true } r && Parse(r.Groups[2].Value) is { } drawn
                && DateTime.TryParseExact(r.Groups[1].Value, "yy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture, DateTimeStyles.None, out var at))
            {
                var agrees = panel is { } rate && Math.Abs(drawn - rate) <= rate * 0.015;
                if (!agrees && panel is { } full && drawn < 20 && last.Count > 0 && (at - last.Last().At).TotalSeconds is > 0.5 and < 2 and var seconds && Parse(r.Groups[3].Value) is { } missed)
                    agrees = Math.Abs(drawn + missed / seconds - full) <= full * 0.08;
                last.Enqueue((at, agrees));
                if (last.Count > 5) last.Dequeue();
            }
        }
        return new(before.Path, end, panel, [.. last]);
        static double? Parse(string text) => double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var v) ? v : null;
    }

    /// <summary>The rate read from the headset when the profile follows it and uses exactly that rate.</summary>
    public static HeadsetRefreshFact? ReadFor(VrProfile profile) =>
        profile.RefreshFromHeadset && !profile.Desktop && Detect(profile) is { } fact && fact.Hz == profile.HeadsetRefreshHz ? fact : null;

    /// <summary>The profile with the headset's own refresh rate when it follows the headset. A rate that is not known now is
    /// marked (<see cref="VrProfile.RefreshUnknown"/>), never replaced by the profile's number or an earlier one: no frame limit
    /// is then derived from it. Virtual Desktop's and PICO Connect's rate is the one set in the profile, and so is SteamVR's while its settings
    /// hold none (it is a setting there, not something read while the headset runs).</summary>
    public static VrProfile Resolve(VrProfile profile) =>
        !profile.RefreshFromHeadset || profile.Desktop || profile.Runtime == RuntimeKind.VirtualDesktop ? profile
        : Detect(profile) is { } fact ? profile with { HeadsetRefreshHz = fact.Hz, RefreshUnknown = false }
        : profile with { RefreshUnknown = profile.Runtime == RuntimeKind.Pimax };
}
