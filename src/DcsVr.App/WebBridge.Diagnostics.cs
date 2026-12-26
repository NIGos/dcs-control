using System.Diagnostics;
using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

// What the logs of the last DCS start say, the diagnostic package and the report.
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
                    // The headset's rate as SteamVR has it (Pimax's own is known only while the headset runs; there the
                    // compositor's log is beside the flight).
                    if (read?.Cap is { } cap)
                        read = read with { Cap = cap.On(read.Headset?.CompositorFps ?? (service.ReadAppliedProfile() is { } at ? HeadsetRefresh.Detect(at.Profile.Runtime)?.Hz : null)) };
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
        return Diagnostics.ConfiguredVsRan(applied?.Profile, flight, engine, pupil, quad, launch, olderInstall, Diagnostics.PanelLayerListed(sources.DcsLog), applied?.Journal.CreatedAt);
    }
    /// <summary>Frame generation in the last session for the Copy text and summary.txt: the applied profile's settings
    /// (with the smearing warning of Checks, GitHub #79) and its newest OFXR flight log read in full. Read-only.</summary>
    private string OfxrSessionNow()
    {
        var applied = service.ReadAppliedProfile();
        var dlss = applied is null ? null : ProfileValidation.DcsUsesDlss(applied.Profile.ForLaunch(), CurrentInventory);
        // Other features applied since the flight: its log, without the settings of now.
        if (Diagnostics.FlownProfile(applied?.Folder, DcsLogPath(applied?.OptionsPath ?? _options ?? CurrentInventory.OptionsPath)) is { } flown && Diagnostics.ReadOfxrSession(flown) is { } session)
            return Diagnostics.FormatOfxrSession(session, null, null);
        return Diagnostics.FormatOfxrSession(Diagnostics.ReadOfxrSession(applied?.Folder), applied?.Profile, dlss);
    }
    /// <summary>Saved Games\DCS\Logs\dcs.log next to the selected options.lua (Saved Games\DCS\Config\options.lua).</summary>
    private static string DcsLogPath(string? options) =>
        options is not null && Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(options))) is { } profileRoot
            ? Path.Combine(profileRoot, "Logs", "dcs.log")
            : Path.Combine(SystemPaths.SavedGames(), "DCS", "Logs", "dcs.log");
    /// <summary>The diagnostic package, a ZIP of the logs, the settings and a report, saved where the pilot chooses.</summary>
    private async Task SaveDiagnosticPackage()
    {
        EnsureInteractive();
        var packageDialog = new SaveFileDialog { Filter = "Diagnostic package|*.zip", FileName = $"dcs-control-diagnostics-{LogClock.FileName(DateTime.Now)[..13]}.zip" };
        if (packageDialog.ShowDialog(owner) != true) return;
        await Capture(hashFiles: true); _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
        var packageApplied = await Task.Run(service.ReadAppliedProfile);
        var packageDcs = packageApplied?.Executable ?? _dcs ?? CurrentInventory.DcsExecutable;
        var packageOptions = packageApplied?.OptionsPath ?? _options ?? CurrentInventory.OptionsPath;
        var packageSources = new DiagnosticSources(service.StateRoot, packageApplied?.Folder,
            packageOptions, packageDcs, _profile.Runtime, SteamVrSettings: HeadsetRefresh.SteamVrSettings, SteamVrHeadset: _profile.OnSteamVrHeadset, Applied: packageApplied?.Profile);
        // The headset the last flight ran on, not one chosen on the page since.
        var flown = packageApplied?.Profile ?? _profile;
        var packageFocus = await Task.Run(() => Diagnostics.DiagnoseDlssFocus(packageDcs is null ? null : Path.GetDirectoryName(packageDcs)));
        var packageRefresh = await Task.Run(() => HeadsetRefresh.Detect(flown.Runtime));
        var packageHeadset = await Task.Run(() => HeadsetRuntime.Read(CurrentInventory.PimaxVersion, CurrentInventory.ActiveRuntime, HeadsetRefresh.PimaxRuntimeFolder, service.StateRoot, flown.Runtime, flown.OnSteamVrHeadset));
        // Which build this is (version, commit, its release record, its files checked as app-verify does) and
        // what the applied profile asks for against what the logs say ran.
        var packageBuild = await Task.Run(() => Diagnostics.ReadAppIdentity(offline ? null : AppRoot));
        var packageRan = await Task.Run(ConfiguredVsRanNow);
        var packageIssues = await Task.Run(() => ProfileValidation.Validate(_profile, CurrentInventory));  // reads the runtime file (identity check)
        var packageReport = JsonData.Serialize(new { schemaVersion = 1, version = ProductInfo.Version, created = DateTimeOffset.Now, summary = packageHeadset.Line, headsetRuntime = packageHeadset, dcsRunning = DcsRunning(),
            draft = _profile, applied = packageApplied?.Profile, inventory = CurrentInventory, issues = packageIssues, readiness = _readiness,
            lastFlight = await Task.Run(() => { try { return LastFlight.Read(FlightSourcesNow()); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; } }),
            dlssFocus = packageFocus, headsetRefresh = packageRefresh, originals = service.Originals.Status(), leftovers = Leftovers(), packages = PackageCatalog.All,
            build = packageBuild, configuredVsRan = packageRan });
        var packageOfxr = await Task.Run(OfxrSessionNow);
        var packaged = await Task.Run(() => Diagnostics.CreatePackage(packageSources, packageReport, packageDialog.FileName, packageHeadset, Diagnostics.FormatRanTable(packageRan), packageOfxr));
        _status = Diagnostics.PackageStatus(Path.GetFileName(packageDialog.FileName), packaged.Count, new FileInfo(packageDialog.FileName).Length);
        using (var process = FlightPriority.App.Start(new ProcessStartInfo("explorer.exe") { ArgumentList = { "/select,", packageDialog.FileName }, UseShellExecute = false })) { }
    }
    /// <summary>A fresh diagnostic and readiness report as one JSON file, saved where the pilot chooses.</summary>
    private async Task ExportReport()
    {
        EnsureInteractive(); var export = new SaveFileDialog { Filter = "Diagnostic report|*.json", FileName = "dcs-control-report.json" };
        if (export.ShowDialog(owner) == true) { await Capture(hashFiles: true); _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
            Diagnostics.WriteReport(export.FileName, JsonData.Serialize(new { schemaVersion = 1, version = ProductInfo.Version, inventory = CurrentInventory, profile = _profile, readiness = _readiness,
                packages = PackageCatalog.All, originals = service.Originals.Status(), leftovers = Leftovers() }), service.StateRoot, Diagnostics.SavedGamesFromOptions(CurrentInventory.OptionsPath)); _status = "Fresh diagnostic and readiness report exported."; }
    }
}
