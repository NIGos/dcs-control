using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// What the logs of the last DCS start say.
internal sealed partial class WebBridge
{
    private (string Key, DateTime At, object Reply)? _flightCache;
    /// <summary>Last flight: read-only, from the logs DCS, the headset runtime, OFXR, Cheeky, CPU Boost and the engine
    /// optimizations' prefetch fix leave behind; answered outside the command lock and reused for 10 s.</summary>
    private Task<string>? LastFlightRequest(string json)
    {
        if (json.Length > 1024 || !json.Contains("\"lastFlight\"", StringComparison.Ordinal)) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "lastFlight") return null;
            id = doc.RootElement.GetProperty("id").GetString();
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        return Read();
        // Logs written by other programs are never trusted: anything unexpected while reading them is logged and the
        // page simply shows no last flight.
        async Task<string> Read()
        {
            try
            {
                if (DcsRunning()) return Reply(id, new { running = true });
                var sources = FlightSourcesNow(); var engineOptions = _options ?? _inventory.OptionsPath;
                var key = JsonData.Serialize(sources);
                lock (_flightLock) if (_flightCache is { } hit && hit.Key == key && DateTime.UtcNow - hit.At < TimeSpan.FromSeconds(10)) return Reply(id, hit.Reply);
                var (flight, ran) = await Task.Run(() =>
                {
                    var read = LastFlight.Read(sources);
                    // What each feature did, for its switch: only what the logs of this flight say (FlightFeatures).
                    return (read, read is null ? null : FlightFeatures.Read(read, Diagnostics.ReadQuadViewsLog(sources.QuadViewsLog),
                        service.ReadAppliedProfile() is { } applied ? PupilShiftStatus.Read(applied.PupilShiftFolder, false) : null,
                        engineOptions is null ? null : EngineOptimizations.Read(engineOptions, null, false, EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), engineOptions))));
                });
                object reply = new { running = false, flight, ran };
                lock (_flightLock) _flightCache = (key, DateTime.UtcNow, reply);
                return Reply(id, reply);
            }
            catch (Exception e)
            {
                AppLog.Error("Last flight", e);
                return Reply(id, new { running = false, flight = (FlightSummary?)null });
            }
        }
    }
    private FlightSources FlightSourcesNow()
    {
        var options = _options ?? _inventory.OptionsPath; var dcs = _dcs ?? _inventory.DcsExecutable;
        if (flightSources is not null) return flightSources(dcs, options);
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return new(DcsLogPath(options), Path.Combine(local, "Pimax", "runtime"), service.ProfilesFolder(),
            Path.Combine(service.StateRoot, "boost", "status.json"), dcs is null ? null : Path.GetDirectoryName(dcs),
            Path.Combine(local, "Quad-Views-Foveated", "Quad-Views-Foveated.log"));
    }
    /// <summary>The applied profile against the logs of the last DCS start (Help &amp; support's table, summary.txt).
    /// Read-only; every log is optional.</summary>
    private IReadOnlyList<RanRow> ConfiguredVsRanNow()
    {
        var applied = service.ReadAppliedProfile();
        var running = DcsRunning();
        FlightSummary? flight = null;
        var sources = FlightSourcesNow();
        try { flight = LastFlight.Read(sources); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        var options = EngineOptionsPath();
        EngineStatus? engine = null;
        try { engine = options is null ? null : EngineOptimizations.Read(options, DcsLogPath(options), running, EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), options)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        var pupil = applied is null ? null : PupilShiftStatus.Read(applied.PupilShiftFolder, running);
        var quad = Diagnostics.ReadQuadViewsLog(sources.QuadViewsLog);
        var launch = Diagnostics.ReadLaunchEvidence(service.StateRoot, flight?.Start);
        // Named only when this version would install other files (as Home's warning): an update with identical bundled files
        // is not a mismatch (review 2026-12-13 of 4c7af9b9..7e02de74).
        // DCS running is the #72 case itself (started from its own shortcut after the update): not gated on it here.
        var olderInstall = service.UpdateNotInstalled(applied, CurrentInventory with { DcsRunning = false }) ? applied?.Journal.AppVersion : null;
        return Diagnostics.ConfiguredVsRan(applied?.Profile, flight, engine, pupil, quad, launch, olderInstall, Diagnostics.PanelLayerListed(sources.DcsLog));
    }
    /// <summary>Frame generation in the last session for the Copy text and summary.txt: the applied profile's settings
    /// (with the smearing warning of Checks, GitHub #79) and its newest OFXR flight log read in full. Read-only.</summary>
    private string OfxrSessionNow()
    {
        var applied = service.ReadAppliedProfile();
        var dlss = applied is null ? null : ProfileValidation.DcsUsesDlss(applied.Profile.ForLaunch(), CurrentInventory);
        return Diagnostics.FormatOfxrSession(Diagnostics.ReadOfxrSession(applied?.Folder), applied?.Profile, dlss);
    }
    /// <summary>Saved Games\DCS\Logs\dcs.log next to the selected options.lua (Saved Games\DCS\Config\options.lua).</summary>
    private static string DcsLogPath(string? options) =>
        options is not null && Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(options))) is { } profileRoot
            ? Path.Combine(profileRoot, "Logs", "dcs.log")
            : Path.Combine(SystemPaths.SavedGames(), "DCS", "Logs", "dcs.log");
}
