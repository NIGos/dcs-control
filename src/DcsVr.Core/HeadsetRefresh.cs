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
    /// <summary>SteamVR's settings; replaceable for tests.</summary>
    public static string SteamVrSettings { get; set; } = new DetectionSources().SteamVrSettings;

    private sealed record Cached(string Key, HeadsetRefreshFact? Fact, long At);
    // Read by the interface, the checks and the launch at once: one immutable entry, swapped whole.
    private static Cached? _detectCache;

    /// <summary>The refresh rate of the profile's headset route, or null when it is not known now.</summary>
    public static HeadsetRefreshFact? Detect(RuntimeKind runtime)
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
    [GeneratedRegex(@"^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d)[^\]]*\].*rendering fps:\(a:[\d.]+,c:(\d+(?:\.\d+)?)\)")] private static partial Regex TimedCompositorRate();

    /// <summary>
    /// The panel's rate as the newest server log states it ("eyeSize ... refresh_rate:89.999863", written when the headset
    /// starts), when the compositor's last five reports, the newest at most 10 s before <paramref name="now"/>, agree with
    /// it within 1.5 %. Else null. The compositor alone is not enough: it reports half the panel's rate for up to half a
    /// minute after some starts (5 of 40 logs), about 13 Hz in standby, and an earlier rate stays in the log.
    /// </summary>
    internal static double? ReadPimaxPanel(string folder, DateTime now)
    {
        double? panel = null; var last = new Queue<(DateTime At, double Hz)>();
        try
        {
            var log = Directory.Exists(folder) ? new DirectoryInfo(folder).GetFiles("pvr_srv_log_*.txt").OrderByDescending(f => f.LastWriteTimeUtc).FirstOrDefault() : null;
            if (log is null) return null;
            // The whole file (1.3 MB at most in 40 logs): the panel's line is near its start.
            using var stream = new FileStream(log.FullName, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(stream);
            for (var line = reader.ReadLine(); line is not null; line = reader.ReadLine())
            {
                if (line.Contains("eyeSize h:", StringComparison.Ordinal))
                {
                    if (PanelRate().Match(line) is { Success: true } m && Parse(m.Groups[1].Value) is { } hz) panel = hz;
                }
                else if (line.Contains("rendering fps:", StringComparison.Ordinal) && TimedCompositorRate().Match(line) is { Success: true } r && Parse(r.Groups[2].Value) is { } rate
                    && DateTime.TryParseExact(r.Groups[1].Value, "yy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture, DateTimeStyles.None, out var at))
                {
                    last.Enqueue((at, rate));
                    if (last.Count > 5) last.Dequeue();
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
        return panel is >= 50 and <= 240 && last.Count == 5 && (now - last.Last().At).Duration() <= TimeSpan.FromSeconds(10)
            && last.All(r => Math.Abs(r.Hz - panel.Value) <= panel.Value * 0.015) ? Math.Round(panel.Value, 1) : null;
        static double? Parse(string text) => double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var v) ? v : null;
    }

    /// <summary>The rate read from the headset when the profile follows it and uses exactly that rate.</summary>
    public static HeadsetRefreshFact? ReadFor(VrProfile profile) =>
        profile.RefreshFromHeadset && !profile.Desktop && Detect(profile.Runtime) is { } fact && fact.Hz == profile.HeadsetRefreshHz ? fact : null;

    /// <summary>The profile with the headset's own refresh rate when it follows the headset. A rate that is not known now is
    /// marked (<see cref="VrProfile.RefreshUnknown"/>), never replaced by the profile's number or an earlier one: no frame limit
    /// is then derived from it. Virtual Desktop's rate is the one set in the profile.</summary>
    public static VrProfile Resolve(VrProfile profile) =>
        !profile.RefreshFromHeadset || profile.Desktop || profile.Runtime == RuntimeKind.VirtualDesktop ? profile
        : Detect(profile.Runtime) is { } fact ? profile with { HeadsetRefreshHz = fact.Hz, RefreshUnknown = false } : profile with { RefreshUnknown = true };
}
