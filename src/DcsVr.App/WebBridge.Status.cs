using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// What runs now: DCS, a DCS that looks stuck, and the read-only requests the page polls, answered outside the
// command lock.
internal sealed partial class WebBridge
{
    /// <summary>A running DCS.exe; the offline verification host reports none.</summary>
    private bool DcsRunning() => offline ? _offlineDcs : DcsProcess.AnyRunning();
    /// <summary>Whether DCS runs, after each reading of the stuck watch (every 8 s on its timer, also while the window is
    /// minimised and the page asks nothing). None on the offline verification host.</summary>
    public event Action<bool>? DcsRunningWatched
    {
        add { if (_stuck is not null) _stuck.RunningRead += value; }
        remove { if (_stuck is not null) _stuck.RunningRead -= value; }
    }
    private long _dcsLastRan = Environment.TickCount64; private bool _flightOnlyFailed;
    /// <summary>After each reading of the stuck watch: DCS's settings changed only for the flight go back to the pilot's
    /// once DCS has been gone for a while (<see cref="ControlService.ReturnFlightOnlySettings"/>).</summary>
    public void ReturnFlightOnlySettings(bool running)
    {
        if (running || _writing is not null) _dcsLastRan = Environment.TickCount64;
        else if (Environment.TickCount64 - _dcsLastRan >= ControlService.FlightOnlyGrace.TotalMilliseconds) ReturnFlightOnlySettings();
    }
    /// <summary>The window closes: nothing would put them back until the app is opened again.</summary>
    public void ReturnFlightOnlySettingsOnClose()
    {
        if (!offline && _writing is null && !DcsRunning()) ReturnFlightOnlySettings();
    }
    private void ReturnFlightOnlySettings()
    {
        try { service.ReturnFlightOnlySettings(); _flightOnlyFailed = false; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or InvalidOperationException) 
        {
            // Tried again at every reading, said once.
            if (!_flightOnlyFailed) AppLog.Error("DCS settings after the flight", e);
            _flightOnlyFailed = true;
        }
    }
    private LaunchNotice? _launchNotice; private long _launchNoticeAt; private int _launchNoticeReading; private volatile bool _launchNoticeRunning;
    /// <summary>"DCS was started without Launch DCS" (<see cref="LaunchNotice"/>, GitHub #78), as last read: the logs are
    /// read in the background, at most every 15 s and when DCS starts or closes, so neither the page's poll nor a command waits.</summary>
    private LaunchNotice? LaunchNoticeNow(bool running)
    {
        var known = Volatile.Read(ref _launchNotice);
        if (known is not null && known.Running != running) { known = null; Volatile.Write(ref _launchNotice, null); }
        if (_launchNoticeRunning != running) { _launchNoticeRunning = running; Volatile.Write(ref _launchNoticeAt, 0); }
        if (offline || Volatile.Read(ref _launchNoticeAt) is var at && at != 0 && Environment.TickCount64 - at < 15_000) return known;
        if (Interlocked.Exchange(ref _launchNoticeReading, 1) != 0) return known;
        _ = Task.Run(() =>
        {
            try
            {
                var applied = service.ReadAppliedProfile(); var instances = running ? DcsProcess.Instances() : [];
                // Running, but not in this Windows session (another user's): nothing to say about it.
                Volatile.Write(ref _launchNotice, applied is null || running && instances.Count == 0 ? null : LaunchNotice.Read(service.StateRoot, applied, DcsLogPath(applied.OptionsPath), instances, DateTimeOffset.Now));
            }
            catch (Exception e) { Volatile.Write(ref _launchNotice, null); AppLog.Error("Launch notice", e); }
            finally { Volatile.Write(ref _launchNoticeAt, Environment.TickCount64); Volatile.Write(ref _launchNoticeReading, 0); }
        });
        return known;
    }
    private string? _offlineStuck;
    /// <summary>"NoWindow", "NotResponding" or "Crashed" once DCS has looked stuck for long enough to offer ending it; else null.</summary>
    private string? DcsStuck(bool running) => _stuck is null ? running ? _offlineStuck : null : _stuck.Read(running)?.ToString();
    /// <summary>The same as last read, without asking DCS again: every reply with the state carries it, so the top bar
    /// and Home still say it after a command.</summary>
    private string? DcsStuckLast(bool running) => !running ? null : _stuck is null ? _offlineStuck : _stuck.Last?.ToString();
    /// <summary>The DCS processes the stuck state is about, sent with it: the page sends them back with End DCS, which ends
    /// only those (review 07). The offline host has one made-up DCS, replaced when its smoke test says DCS restarted.</summary>
    private IReadOnlyList<DcsInstance>? DcsStuckIds(string? stuck) => stuck is null ? null : _stuck is null ? _offlineInstances : _stuck.Judged;
    /// <summary>When the running DCS started, exact: the page tells by it a DCS that was closed and started again between two
    /// polls. Text: a JavaScript number has too few digits. Null when Windows does not say.</summary>
    private string? DcsStarted() =>
        (offline ? _offlineInstances : DcsProcess.Instances()).Select(i => i.StartTicks).Where(t => t > 0).DefaultIfEmpty().Min() is > 0 and var ticks ? ticks.ToString(System.Globalization.CultureInfo.InvariantCulture) : null;
    /// <summary>A DCS the offline verification's smoke test says is running (never set outside that host).</summary>
    private volatile bool _offlineDcs;
    private (DateTime At, string Key, object Reply)? _boostCache;
    /// <summary>"What Boost will do" is read-only and slow (it inspects running processes and the DCS log), so it is
    /// answered outside the command lock and reused for 3 s for the same Boost settings, log and DCS state.</summary>
    private Task<string>? BoostPlanRequest(string json)
    {
        if (json.Length > 128 * 1024 || !json.Contains("\"boostPlan\"", StringComparison.Ordinal)) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.GetProperty("action").GetString() != "boostPlan") return null;
            id = root.GetProperty("id").GetString();
            var data = root.GetProperty("data");
            var draftProfile = JsonData.Deserialize<VrProfile>(data.GetProperty("profile").GetRawText());
            var log = DcsLogPath(Empty(data.GetProperty("options").GetString()) ?? _options ?? _inventory.OptionsPath);
            var running = DcsRunning();
            var key = JsonData.Serialize(new { draftProfile.Desktop, draftProfile.CpuBoost, draftProfile.BoostDcsPriority, draftProfile.BoostMoveVrRuntime, draftProfile.BoostMoveBackgroundApps,
                draftProfile.BoostBackgroundApps, draftProfile.BoostElevated, draftProfile.Runtime, log,
                draftProfile.FreeVram, draftProfile.FreeVramApps, draftProfile.FlightDisplayWidth, draftProfile.FlightDisplayHeight, draftProfile.FlightDisplayRefresh, running });
            lock (_boostCacheLock)
                if (_boostCache is { } cached && cached.Key == key && DateTime.UtcNow - cached.At < TimeSpan.FromSeconds(3)) return Task.FromResult(Reply(id, cached.Reply));
            return Describe();
            async Task<string> Describe()
            {
                try
                {
                    var reading = await Task.Run(() => _boostReader.Describe(draftProfile, log, running));
                    var reply = new { plan = reading.Plan, dcsLog = log, dcsRunning = reading.DcsRunning, readAt = reading.ReadAt };
                    lock (_boostCacheLock) _boostCache = (DateTime.UtcNow, key, reply);
                    return Reply(id, reply);
                }
                catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
            }
        }
        catch (Exception e) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
    }
    /// <summary>Read-only and cheap: polled by the page so Launch and Restore lock while DCS runs.</summary>
    private async Task<string?> DcsStatusRequest(string json)
    {
        if (json.Length >= 512 || !json.Contains("\"dcsStatus\"", StringComparison.Ordinal)) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "dcsStatus") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            // The offline verification host has no DCS: its smoke test says when one "runs" (Live mode's checks).
            if (offline && doc.RootElement.TryGetProperty("data", out var simulate) && simulate.ValueKind == JsonValueKind.Object
                && simulate.TryGetProperty("simulate", out var running) && running.ValueKind is JsonValueKind.True or JsonValueKind.False) _offlineDcs = running.GetBoolean();
            if (offline && doc.RootElement.TryGetProperty("data", out var stuckData) && stuckData.ValueKind == JsonValueKind.Object
                && stuckData.TryGetProperty("stuck", out var stuckNow)) _offlineStuck = stuckNow.ValueKind == JsonValueKind.String ? stuckNow.GetString() : null;
            // Its census before a flight: "demo" (the audit's idle PC) or none; the next scan shows it.
            if (offline && doc.RootElement.TryGetProperty("data", out var vramData) && vramData.ValueKind == JsonValueKind.Object
                && vramData.TryGetProperty("vram", out var vramNow)) _offlineVram = vramNow.ValueKind == JsonValueKind.String && vramNow.GetString() == "demo" ? OfflineVramDemo() : null;
            // Its DCS restarting between the offer and the confirm (review 07): the same process id, reused, started one
            // tick later (the hardest case: only the exact start time tells them apart).
            if (offline && doc.RootElement.TryGetProperty("data", out var restartData) && restartData.ValueKind == JsonValueKind.Object
                && restartData.TryGetProperty("restart", out var restart) && restart.ValueKind == JsonValueKind.True) _offlineInstances = [new(4242, 639012345678901235)];
            var runningNow = DcsRunning();
            // Its DCS started without Launch DCS: the notice for the profile on screen (the decision itself has its own tests).
            if (offline && doc.RootElement.TryGetProperty("data", out var startData) && startData.ValueKind == JsonValueKind.Object
                && startData.TryGetProperty("otherStart", out var otherStart)) _launchNotice = otherStart.ValueKind == JsonValueKind.True ? LaunchNotice.For(_profile, runningNow) : null;
            if (offline && _launchNotice is not null && doc.RootElement.TryGetProperty("data", out var quadData) && quadData.ValueKind == JsonValueKind.Object && quadData.TryGetProperty("otherQuad", out _)) _launchNotice = _launchNotice with { OtherQuadViews = true };
            NoteDcsRunning(runningNow);
            // While DCS runs, the watch's own 8 s reading (one at a time: asking a DCS that does not answer waits
            // up to 5 seconds), not a second one beside it; gone, the count starts again at once.
            var stuckFor = runningNow ? DcsStuckLast(true) : DcsStuck(false);
            // DCS's own settings too: the pilot can change them while DCS runs (GitHub #87).
            await RereadDcsSettings();
            // The census's line too, which lands after the scan that started it and goes once its programs are closed.
            if (!runningNow && !offline) _vramCache.RefreshWhileShown();
            return Reply(id, new { dcsRunning = runningNow, dcsStarted = runningNow ? DcsStarted() : null, dcsStuck = stuckFor, dcsStuckIds = DcsStuckIds(stuckFor), vramLine = runningNow ? null : _vramLine, launchNotice = LaunchNoticeNow(runningNow), dcsSettings = capture is null ? _inventory.DcsSettings : null });
        }
        catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
    }
    /// <summary>engineStatus and pupilStatus are read-only and polled every 5 s, so they are answered outside the command
    /// lock: a file dialog left open (Save, Import, a diagnostic package) would otherwise time them out.</summary>
    private Task<string>? StatusRequest(string json)
    {
        if (json.Length > 128 * 1024 || !(json.Contains("\"engineStatus\"", StringComparison.Ordinal) || json.Contains("\"pupilStatus\"", StringComparison.Ordinal) || json.Contains("\"audioStatus\"", StringComparison.Ordinal))) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            var action = root.GetProperty("action").GetString();
            if (action is not ("engineStatus" or "pupilStatus" or "audioStatus")) return null;
            id = root.GetProperty("id").GetString();
            return Answer(action == "engineStatus");
            async Task<string> Answer(bool engine)
            {
                try
                {
                    if (action == "audioStatus")
                    {
                        // 3D headphone audio in the module's newest log (Audio page status), and the applied profile's state.
                        var audioOptions = await Task.Run(EngineOptionsPath);
                        var audioApplied = await Task.Run(service.ReadAppliedProfile);
                        var audioWanted = audioApplied?.Profile.ForLaunch().UsesBinauralAudio == true;
                        var audioRunning = DcsRunning();
                        var audioStatus = audioOptions is null ? null : await Task.Run(() => Binaural.ReadStatus(audioOptions, audioRunning));
                        return Reply(id, new { status = audioStatus, applied = audioWanted, dcsRunning = audioRunning });
                    }
                    if (engine)
                    {
                        // The DCS engine optimizations' own log, the newest test report and DCS's log.
                        var engineOptions = await Task.Run(EngineOptionsPath); // off the UI thread: it may wait for the originals lock
                        // Plus the shader warm-up while DCS runs (warmup.json) and the shader cache's size.
                        var running = DcsRunning();
                        // This DCS's own cache (one per Saved Games variant), or the module's folder when it refused that one.
                        var (cacheDirectory, cacheRefused) = await Task.Run(() => EngineShaderCache.InUse(service.StateRoot, engineOptions));
                        var (cacheFiles, cacheBytes) = await Task.Run(() => EngineShaderCache.CachedStats(cacheDirectory));
                        return Reply(id, new
                        {
                            status = engineOptions is null ? null : await Task.Run(() => EngineOptimizations.Read(engineOptions, DcsLogPath(engineOptions), running, EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), engineOptions))),
                            warmup = engineOptions is null ? null : await Task.Run(() => EngineOptimizations.ReadWarmup(EngineOptimizations.ModuleDirectory(engineOptions), running)),
                            shaderCache = new { files = cacheFiles, bytes = cacheBytes, dcsRunning = running, refused = cacheRefused }
                        });
                    }
                    // The pupil shift layer's log in the applied profile's folder.
                    var pupilApplied = await Task.Run(service.ReadAppliedProfile);
                    var pupilFolder = pupilApplied?.Profile.ForLaunch().UsesPerceptionLayer == true ? pupilApplied.PupilShiftFolder : null;
                    return Reply(id, new { status = await Task.Run(() => PupilShiftStatus.Read(pupilFolder, DcsRunning())) });
                }
                catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
            }
        }
        catch (Exception e) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
    }
    // ---- Joystick buttons for the key capture field (GitHub #71): read-only, polled while it waits for a button ----
    private static string? JoystickRequest(string json)
    {
        if (json.Length > 256 || !json.Contains("\"joystickButtons\"", StringComparison.Ordinal)) return null;
        string? id;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "joystickButtons") return null;
            id = doc.RootElement.GetProperty("id").GetString();
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return null; }
        return Reply(id, Joysticks.Read().Select(j => new { vendor = j.VendorId, product = j.ProductId, buttons = j.Buttons, id = j.Id }).ToArray());
    }
}
