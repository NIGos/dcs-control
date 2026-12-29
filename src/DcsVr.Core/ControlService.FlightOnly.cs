namespace DcsVr.Core;

// DCS settings the profile changes only for the flights started here: the pilot's own value is back in options.lua once
// DCS has closed, so a DCS started any other way runs with it.
public sealed partial class ControlService
{
    /// <summary>DCS's Color Grading preset (<see cref="VrProfile.ColorGradingOff"/>, GitHub #117).</summary>
    public const string ColorGradingSetting = "graphics.ColorGradingLUT";
    internal static readonly IReadOnlySet<string> FlightOnlySettings = new HashSet<string>(StringComparer.Ordinal) { ColorGradingSetting };

    /// <summary>How long DCS must have been gone, and the profile's values in place: the Steam edition closes and starts
    /// again within seconds, and a launch still has to start DCS after writing them.</summary>
    public static readonly TimeSpan FlightOnlyGrace = TimeSpan.FromSeconds(30);

    /// <summary>There while the profile owns one of <see cref="FlightOnlySettings"/>: empty while the profile's values are
    /// in options.lua, else the "file: key" pairs that hold the pilot's own value.</summary>
    private string FlightOnlyFlagPath => Path.Combine(Originals.Directory, "flight-only.flag");

    /// <summary>Before options.lua is written, with DCS closed: what the pilot changed in DCS becomes the recorded original
    /// (<see cref="OriginalsStore.KeepPilotsChanges"/>). <paramref name="profileUsesThem"/>: the profile's values are in
    /// place afterwards, to be put back after the flight. An options.lua that cannot be parsed leaves the flag as it is.</summary>
    private void KeepFlightOnlyChanges(bool profileUsesThem)
    {
        if (File.Exists(FlightOnlyFlagPath))
        {
            string[] own = [];
            AtomicFile.Retry(() => own = File.ReadAllLines(FlightOnlyFlagPath));
            if (!Originals.KeepPilotsChanges(FlightOnlySettings, own, "since the last flight")) return;
            if (!profileUsesThem) AtomicFile.Retry(() => File.Delete(FlightOnlyFlagPath));
        }
        if (profileUsesThem) AtomicFile.WriteText(FlightOnlyFlagPath, "");
    }

    /// <summary>The app's watch, with DCS closed for <see cref="FlightOnlyGrace"/>: puts the pilot's own values back.
    /// Cheap when there is nothing to do.</summary>
    public IReadOnlyList<string> ReturnFlightOnlySettings()
    {
        var flag = new FileInfo(FlightOnlyFlagPath);
        return flag.Exists && flag.Length == 0 && DateTime.UtcNow - flag.LastWriteTimeUtc >= FlightOnlyGrace ? SetFlightOnlyBack("After the flight") : [];
    }

    private IReadOnlyList<string> SetFlightOnlyBack(string when)
    {
        if (!File.Exists(FlightOnlyFlagPath)) return [];
        // Another preset chosen in DCS during the flight is the pilot's.
        if (new FileInfo(FlightOnlyFlagPath).Length == 0 && !Originals.KeepPilotsChanges(FlightOnlySettings, [], "during the flight")) return [];
        var written = Originals.SetPilotsValues(FlightOnlySettings, when, out var own);
        if (own.Count > 0) AtomicFile.WriteText(FlightOnlyFlagPath, string.Join("\n", own));
        return written;
    }
}
