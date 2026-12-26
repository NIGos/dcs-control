using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

/// <summary>One serialized command channel. Web content never owns an approved deployment plan.</summary>
internal sealed class WebBridge(ControlService service, Window? owner = null,
    Func<string?, string?, InventorySnapshot>? capture = null, bool offline = false, Func<string?, string?, FlightSources>? flightSources = null,
    Updates? updates = null, string? releaseNotesPath = null, string? setupTemp = null, IHrtfConverter? hrtfConverter = null, string? linksPath = null, Notices? notices = null)
{
    private readonly SemaphoreSlim _commands = new(1);
    private volatile string? _writing;
    /// <summary>Launch, Apply or Back to stock DCS while it changes files: the window does not close in the middle.</summary>
    public string? Writing => _writing;
    /// <summary>DCS started or exited, as the page's status poll sees it: the window lowers the browser's memory use while
    /// DCS runs (WebWindow).</summary>
    public event Action<bool>? DcsRunningChanged;
    private bool? _dcsRunningSeen;
    private void NoteDcsRunning(bool running)
    {
        if (_dcsRunningSeen == running) return;
        _dcsRunningSeen = running;
        DcsRunningChanged?.Invoke(running);
    }
    private InventorySnapshot _inventory = new();
    private VrProfile _profile = new();
    private bool _shownApplied;
    /// <summary>The PC page's file list was opened: later scans hash its files too.</summary>
    private bool _fileHashes;
    /// <summary>On opening, the editor shows the profile that is applied (its saved profile.json), not a preset, so the
    /// settings on screen are the ones DCS will launch with.</summary>
    private void ShowAppliedProfile()
    {
        // The applied profile (with the DCS files it was written for, not whatever detection would find first), or the
        // draft left on screen last time when it differs; Reset to applied is one click (StartProfile.Choose).
        var applied = service.ReadAppliedProfile();
        // Defaults this version changed in profiles saved before (the draft and the presets), once per PC; under the draft
        // lock, never while Go back has the earlier version's settings in place, and never in the way of opening the app.
        // The applied profile's own file is part of the install record and stays as it is: the editor shows it with this
        // start's updates, keeps that as the draft, and Launch DCS applies it (the CLI's launch runs the same start).
        VrProfile? migratedApplied = null;
        lock (_draftLock)
            if (!_stateFrozen)
                try { migratedApplied = ProfileMigrations.AtStart(service.StateRoot, applied?.ProfilePath, AppLog.Info, _start.ReturnedDone).MigratedApplied; }
                catch (Exception e) when (e is not OutOfMemoryException) { AppLog.Error("Profile update at start", e); }
        // A draft that cannot be used: the active preset instead, after the updates above and before the page can save.
        SavedDraft? draft; string? fromPreset = null;
        lock (_draftLock) draft = _stateFrozen ? Drafts.Load(AppLog.Info) : Drafts.AtStart(Presets, applied?.Executable, applied?.OptionsPath, AppLog.Info, out fromPreset, out _presetHeld);
        if (StartProfile.Choose(applied?.Profile, applied?.Executable, applied?.OptionsPath, draft, migratedApplied) is not { } start) return;
        _profile = start.Profile;
        if (start.Dcs is { } dcs) _dcs = dcs;
        if (start.Options is { } options) _options = options;
        _status = fromPreset is not null && start.Status != StartProfile.AppliedStatus ? $"Your last draft could not be read, so your preset {fromPreset} is shown." : start.Status;
        if (start.SaveDraft) lock (_draftLock) if (!_stateFrozen) Drafts.Save(_profile, _dcs, _options);
    }
    private DraftStore Drafts => new(service.StateRoot);
    private PresetStore Presets => new(service.StateRoot);
    /// <summary>At start neither the draft nor the active preset could be read, and the preset could not be deselected
    /// (<see cref="DraftStore.AtStart"/>): edits stay out of it until the pilot picks or saves a preset.</summary>
    private bool _presetHeld;
    /// <summary>The user's presets and the one edits are saved into (null: none).</summary>
    private object PresetsView() { var presets = Presets; return new { items = presets.List(), active = _presetHeld ? null : presets.Active, details = presets.Details() }; }
    private readonly Lock _draftLock = new();
    /// <summary>The page saves the draft a moment after each edit, outside the command lock (a launch may hold it).</summary>
    private string? SaveDraftRequest(string json)
    {
        if (json.Length > 128 * 1024 || !json.Contains("\"saveDraft\"", StringComparison.Ordinal)) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.GetProperty("action").GetString() != "saveDraft") return null;
            id = root.GetProperty("id").GetString();
            var data = root.GetProperty("data");
            var draft = JsonData.Deserialize<VrProfile>(data.GetProperty("profile").GetRawText());
            string? preset;
            // detach: Undo changes went back to the installed settings, which are no preset's edit; the active preset is
            // left as it was and no longer active, before the draft is saved (code review 2026-12-11, 05).
            var detach = data.TryGetProperty("detach", out var detachValue) && detachValue.ValueKind == JsonValueKind.True;
            // The active preset follows every edit, so a preset is never "unsaved".
            lock (_draftLock) { if (_stateFrozen) return JsonData.Serialize(new { id, ok = false, error = "DCS Control is going back to the earlier version." }); var presets = Presets; if (detach) presets.SetActive(null); preset = Drafts.SaveEdit(presets, _presetHeld, draft, Empty(data.GetProperty("dcs").GetString()), Empty(data.GetProperty("options").GetString())); }
            return Reply(id, new { saved = true, preset });
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException or IOException or UnauthorizedAccessException or NotSupportedException)
        { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
    }
    private readonly Lock _flightLock = new();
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
    // ---- Updates and What's new: answered outside the command lock (a check waits up to 10 s, a download longer) ----
    private readonly Updates _updates = updates ?? new Updates(service.StateRoot);
    private AppSettingsStore Settings => new(service.StateRoot, AppLog.Info);
    private readonly Lock _updateLock = new();
    private Task<UpdateCheck>? _checking;
    private UpdateCheck? _lastCheck;
    private bool _installing, _cleaned, _handedOff, _rollingBack;
    /// <summary>How long the started setup must stay running before the app closes for it (<see cref="Updates.StartSetup"/>).</summary>
    private static readonly TimeSpan SetupWait = TimeSpan.FromSeconds(1.5);
    /// <summary>Set (under the update lock) once a going back is past the point where Cancel still stops it: DCS is
    /// about to be put back to stock. The page then shows "Going back…" instead of Cancel.</summary>
    private bool _committed;
    /// <summary>Go back: one step, to the version this installation replaced. Created at start, where a going back that
    /// did not happen is undone and presets set aside return, before the draft is read.</summary>
    private readonly (Rollback Rollback, IReadOnlyDictionary<string, IReadOnlyCollection<string>> ReturnedDone) _start = StartRollback(service, offline);
    private Rollback _rollback => _start.Rollback;
    /// <summary>Set (under the draft lock) once the earlier version's settings are in place: nothing saves over them.</summary>
    private bool _stateFrozen;
    /// <summary>The offline verification's stand-in for an installation: its smoke test writes what it "replaced" there.</summary>
    private static string OfflineInstallRoot(ControlService service) => Path.Combine(service.StateRoot, "rollback-fixture");
    /// <summary>Also the presets that came back at this start, each with the profile updates its copy had (the profile
    /// update gives it the others).</summary>
    private static (Rollback, IReadOnlyDictionary<string, IReadOnlyCollection<string>>) StartRollback(ControlService service, bool offline)
    {
        var rollback = new Rollback(service.StateRoot, offline ? OfflineInstallRoot(service) : Installed ? AppRoot : null);
        var found = rollback.Reconcile(new AppSettingsStore(service.StateRoot, AppLog.Info));
        if (found.Undone) AppLog.Info("Going back to the earlier version did not happen: the settings set aside for it are back.");
        if (found.ReturnedPresets.Count > 0) AppLog.Info("Presets set aside when going back are back: " + string.Join(", ", found.ReturnedPresets));
        return (rollback, found.ReturnedDone);
    }
    /// <summary>The version the offline verification goes back to: one patch before this one, or for an x.y.0 the earlier minor's .9 (0.7.0 -> 0.6.9:
    /// 0.6.0 would be older than the oldest version Go back can reach, 0.6.3); its
    /// fixture release list carries a signed setup for it.</summary>
    internal static string OfflinePrevious()
    {
        var v = ReleaseVersion.Parse(ProductInfo.Version) ?? throw new InvalidOperationException("The product version is not a release version.");
        return (v.Patch > 0 ? v with { Patch = v.Patch - 1 } : v.Minor > 0 ? v with { Minor = v.Minor - 1, Patch = 9 } : v with { Major = Math.Max(0, v.Major - 1), Minor = 99, Patch = 9 }).ToString();
    }
    private CancellationTokenSource? _downloadCancel;
    private (long Done, long Total)? _downloaded;
    private string? _updateMessage;
    /// <summary>The folder above files\ (the installation, or the unzipped release); an installation has installation.json there.</summary>
    private static string AppRoot => Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory))!;
    private static bool Installed => File.Exists(Path.Combine(AppRoot, "installation.json"));
    /// <summary>Where the update installs: this installation, or for an unzipped copy the installation Settings > Apps
    /// knows (the pilot may have chosen its folder in the setup), else the standard folder.</summary>
    private static string UpdateFolder()
    {
        if (Installed) return AppRoot;
        try
        {
            using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\DcsControl");
            if (key?.GetValue("InstallLocation") is string location && Path.IsPathFullyQualified(location) && File.Exists(Path.Combine(location, "installation.json"))) return Path.GetFullPath(location);
        }
        catch (Exception e) when (e is System.Security.SecurityException or IOException or UnauthorizedAccessException or ArgumentException) { }
        return ApplicationInstaller.DefaultDestination;
    }
    private Task<string>? UpdateRequest(string json)
    {
        if (json.Length > 1024 || !(json.Contains("\"update", StringComparison.Ordinal) || json.Contains("\"whatsNew\"", StringComparison.Ordinal) || json.Contains("\"support", StringComparison.Ordinal))) return null;
        string? id = null, action; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            action = doc.RootElement.GetProperty("action").GetString();
            if (action is not ("updateStatus" or "updateCheck" or "updateSettings" or "updateInstall" or "updateRollback" or "updateCancel" or "updatePage" or "whatsNew" or "support" or "supportOpen" or "supportOff" or "supportLinks" or "supportLink")) return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.TryGetProperty("data", out var d) ? d.Clone() : default;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        bool Flag(string name) => data.ValueKind == JsonValueKind.Object && data.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.True;
        return Answer();
        async Task<string> Answer()
        {
            try
            {
                switch (action)
                {
                    case "updateStatus":
                        // The offline verification host is not an installation: its smoke test says what it "replaced"
                        // ("previous": the fixture's earlier release; "" forgets it).
                        if (offline && data.ValueKind == JsonValueKind.Object && data.TryGetProperty("simulatePrevious", out var simulated) && simulated.ValueKind == JsonValueKind.String)
                        {
                            var record = Rollback.RecordPath(OfflineInstallRoot(service));
                            if (File.Exists(record)) File.Delete(record);
                            if (simulated.GetString() is { Length: > 0 } replaced) Rollback.Record(OfflineInstallRoot(service), replaced == "previous" ? OfflinePrevious() : replaced, replaced == ProductInfo.Version ? OfflinePrevious() : ProductInfo.Version, DateTimeOffset.UtcNow);
                        }
                        break;
                    case "updateRollback": await GoBack(); break;
                    case "updateCheck":
                        // At start only while the pilot leaves the check on (and at most every 6 hours); Check now always asks.
                        var force = Flag("force");
                        if (force || Settings.Load().CheckForUpdates)
                        {
                            Task<UpdateCheck> running;
                            lock (_updateLock) running = _checking ??= _updates.Check(force);
                            // A check that was running when the pilot turned checks off does not announce its result.
                            // The version the pilot went back from is not offered again at start; Check now shows it.
                            try { var result = await running; if (force || Settings.Load().CheckForUpdates) { var announced = Updates.Announced(result, Settings.Load().SkippedVersion, force); lock (_updateLock) _lastCheck = announced; } }
                            finally { lock (_updateLock) if (_checking == running) _checking = null; }
                        }
                        // Setups of earlier updates are not needed once this version runs: removed once per start, before
                        // the reply (an update can only start after it), whether or not automatic checks are on.
                        // First, an installation keeps the signed setup it was installed from (and, for a month, the one
                        // of the version it replaced): the way back without a download.
                        // The offline verification keeps its fixture downloads and never looks into the real %TEMP%: it
                        // cleans the folder it was given (setupTemp), so the call below is one its run reaches.
                        if (!_cleaned && (!offline || setupTemp is not null))
                        {
                            _cleaned = true;
                            await Task.Run(() =>
                            {
                                if (!offline)
                                {
                                    if (Installed) { var before = _rollback.Recorded; _updates.KeepSetups(before?.Version, before is not null && DateTimeOffset.UtcNow - before.At < Rollback.KeepSetupFor); }
                                    _updates.CleanDownloads();
                                }
                                // What a setup that was ended mid-way left in %TEMP% (its unpacked package).
                                _updates.CleanSetupLeftovers(setupTemp);
                            });
                        }
                        break;
                    case "updateSettings":
                        var enabled = Flag("checkForUpdates");
                        Settings.Update(s => s with { CheckForUpdates = enabled });
                        // Turned off, no update is announced any more; turned on, the next check (or Check now) finds it again.
                        if (!enabled) lock (_updateLock) _lastCheck = null;
                        break;
                    case "updatePage":
                        EnsureInteractive();
                        var page = _lastCheck?.Update?.PageUrl ?? Updates.ReleasesPage;
                        if (!page.StartsWith(Updates.ReleasesPage, StringComparison.Ordinal)) page = Updates.ReleasesPage;
                        using (FlightPriority.App.Start(new ProcessStartInfo(page) { UseShellExecute = true })) { }
                        break;
                    case "updateInstall": await InstallUpdate(); break;
                    case "updateCancel": lock (_updateLock) if (!_handedOff && !_committed) _downloadCancel?.Cancel(); break;
                    case "whatsNew":
                        // At start: this version's notes once, after an update. From the rail's version number: always.
                        var notes = ReleaseNotes();
                        var show = !Flag("startup") || (notes is not null && Settings.TakeWhatsNew(ProductInfo.Version, UsedBefore()));
                        return Reply(id, new { show, version = ProductInfo.Version, @short = ReleaseVersion.Parse(ProductInfo.Version)?.Short ?? ProductInfo.Version, notes });
                    case "support":
                        // The support prompt on Home (banner or side card): asked once per start, when neither What's new nor the tour opened.
                        return Reply(id, new { show = Settings.TakeSupport(DateTimeOffset.Now) });
                    case "supportOpen":
                        EnsureInteractive();
                        // Ko-fi from ui\links.json, as the Support menu opens it: one place for the address.
                        var kofi = SupportLinks.Url(Links(), "kofi") ?? throw new InvalidOperationException("This link is not set in this version.");
                        using (FlightPriority.App.Start(new ProcessStartInfo(kofi) { UseShellExecute = true })) { }
                        return Reply(id, new { });
                    case "supportLinks":
                        // The links of the Home side column and the Support menu, from the file shipped with the interface.
                        var links = Links();
                        return Reply(id, new { urls = SupportLinks.Keys.Where(k => SupportLinks.Url(links, k) is not null).ToDictionary(k => k, _ => true), video = links.Video is { } v ? new { v.Title, v.Length, v.Thumbnail } : null, links.Tips });
                    case "supportLink":
                        // Opens one of those links in the browser: only an address the shipped file sets, never one from the page.
                        var key = data.ValueKind == JsonValueKind.Object && data.TryGetProperty("key", out var k) && k.ValueKind == JsonValueKind.String ? k.GetString() : null;
                        var url = key is not null && SupportLinks.Keys.Contains(key) ? SupportLinks.Url(Links(), key) : null;
                        if (url is null) throw new InvalidOperationException("This link is not set in this version.");
                        EnsureInteractive();
                        using (FlightPriority.App.Start(new ProcessStartInfo(url) { UseShellExecute = true })) { }
                        return Reply(id, new { });
                    case "supportOff":
                        Settings.Update(s => s with { SupportOff = true });
                        return Reply(id, new { });
                }
                return Reply(id, UpdateView());
            }
            catch (Exception e)
            {
                if (e is not (IOException or InvalidDataException or InvalidOperationException or UnauthorizedAccessException or HttpRequestException or TaskCanceledException or System.ComponentModel.Win32Exception)) AppLog.Error("Update", e);
                return JsonData.Serialize(new { id, ok = false, error = e is TaskCanceledException ? "The download timed out. Try again." : e.Message });
            }
        }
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
    // ---- Combinations of buttons and keys (DcsVr.Core.Bindings): their file, and recording one while its dialog is open ----
    /// <summary>The offline verification shows these devices, never the build machine's, and presses their buttons itself.</summary>
    private static readonly DcsVr.Core.Bindings.InputDevice[] OfflineDevices =
        [new("{0A0A0A0A-0000-0000-0000-000000000001}", "Demo Stick", 40, 1), new("{0A0A0A0A-0000-0000-0000-000000000002}", "Demo Throttle", 64, 0)];
    private readonly DcsVr.Core.Bindings.BindingRecorder _recorder = new(offline ? OfflineDevices : null);
    private sealed record WatchedKey(string Key, bool Combination, IReadOnlyList<DcsVr.Core.Bindings.BindingInput> Inputs);
    private Task<string>? BindingsRequest(string json)
    {
        if (json.Length > 8192 || !json.Contains("\"bindings\"", StringComparison.Ordinal)) return null;
        string? id; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "bindings") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.TryGetProperty("data", out var d) ? d.Clone() : default;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return null; }
        if (data.ValueKind == JsonValueKind.Object && data.TryGetProperty("step", out var wanted) && wanted.ValueKind == JsonValueKind.String && wanted.GetString() == "importSound") return Task.FromResult(ImportSound(id, data));
        // Listing the devices can take a moment: never on the window's thread.
        return Task.Run(() =>
        {
            try { return Reply(id, BindingsStep(data)); }
            catch (Exception e) when (e is IOException or InvalidDataException or InvalidOperationException or UnauthorizedAccessException or JsonException or KeyNotFoundException or System.ComponentModel.Win32Exception)
            { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
        });
    }
    /// <summary>Copies a WAV file the pilot picks (the offline verification names a fixture) beside the combinations.</summary>
    private string ImportSound(string? id, JsonElement data)
    {
        try
        {
            string? path;
            if (offline) path = data.GetProperty("fixture").GetString();
            else
            {
                var dialog = new OpenFileDialog { Title = "Choose a sound (WAV file)", Filter = "WAV sound|*.wav" };
                path = dialog.ShowDialog(owner) == true ? dialog.FileName : null;
            }
            if (path is null) return Reply(id, new { cancelled = true });
            var sound = DcsVr.Core.Bindings.BindingSounds.Import(service.StateRoot, path);
            return Reply(id, new { sound, files = DcsVr.Core.Bindings.BindingSounds.Files(service.StateRoot) });
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or KeyNotFoundException or InvalidOperationException)
        { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
    }
    private object BindingsStep(JsonElement data)
    {
        var path = DcsVr.Core.Bindings.BindingsFile.PathIn(service.StateRoot);
        switch (data.GetProperty("step").GetString())
        {
            case "list": break;
            case "open": _recorder.Open(); return _recorder.Poll();
            case "record": _recorder.Record(single: false); return _recorder.Poll();
            case "add": _recorder.Record(single: true); return _recorder.Poll();
            case "stop": _recorder.Stop(); return _recorder.Poll();
            case "poll": return _recorder.Poll();
            case "close": _recorder.Close(); return new { };
            case "playSound":
                var played = data.GetProperty("sound").GetString() ?? "";
                if (!offline && !DcsVr.Core.Bindings.BindingSoundPlayer.Play(service.StateRoot, played)) throw new InvalidOperationException("The sound cannot be played. Its file may be gone, or Windows has no sound device.");
                return new { };
            // Which of the page's keys are held, while the page is open: only their names go to the page.
            case "watch":
                var watched = JsonData.Deserialize<WatchedKey[]>(data.GetProperty("keys").GetRawText()).ToLookup(k => k.Combination, k => new DcsVr.Core.Bindings.KeyBinding(k.Key, k.Inputs));
                _recorder.Watch([.. watched[true]], [.. watched[false]]);
                return new { pressed = _recorder.Pressed() };
            case "pressed": return new { pressed = _recorder.Pressed() };
            case "press" when offline:
                _recorder.Feed(new(JsonData.Deserialize<DcsVr.Core.Bindings.BindingInput>(data.GetProperty("input").GetRawText()), data.GetProperty("down").GetBoolean()));
                return _recorder.Poll();
            case "save":
                var action = data.GetProperty("key").GetString() ?? "";
                if (DcsVr.Core.Bindings.BridgeAction.Find(action) is null) throw new InvalidOperationException("Unknown in-flight key.");
                var inputs = data.GetProperty("inputs") is { ValueKind: JsonValueKind.Array } list ? JsonData.Deserialize<DcsVr.Core.Bindings.BindingInput[]>(list.GetRawText()) : null;
                if (inputs is not null && DcsVr.Core.Bindings.KeyBinding.Problem(inputs) is { } problem) throw new InvalidOperationException(problem);
                var sounds = data.TryGetProperty("sounds", out var chosen) && chosen.ValueKind == JsonValueKind.Object ? JsonData.Deserialize<Dictionary<string, string>>(chosen.GetRawText()) : null;
                if (DcsVr.Core.Bindings.KeyBinding.SoundProblem(action, sounds) is { } soundProblem) throw new InvalidOperationException(soundProblem);
                DcsVr.Core.Bindings.BindingsFile file;
                try { file = DcsVr.Core.Bindings.BindingsFile.Load(path); }
                catch (InvalidDataException e)
                {
                    // Set aside, not lost: a file that cannot be read would refuse every combination from now on.
                    AppLog.Info("Combinations: " + e.Message + " It is kept as bindings.json.unreadable.");
                    File.Move(path, path + ".unreadable", overwrite: true); file = DcsVr.Core.Bindings.BindingsFile.Empty;
                }
                file.With(action, inputs, sounds).Save(path);
                break;
            default: throw new InvalidOperationException("Unknown request.");
        }
        return new
        {
            bindings = DcsVr.Core.Bindings.BindingsFile.Load(path).Bindings.Select(b => new { key = b.Action, code = b.Bridge.Code, inputs = b.Inputs, sounds = b.Sounds }),
            tones = DcsVr.Core.Bindings.BindingTone.All.Select(t => new { id = t.Id, name = t.Name }), soundFiles = DcsVr.Core.Bindings.BindingSounds.Files(service.StateRoot),
            slots = DcsVr.Core.Bindings.BridgeAction.All.ToDictionary(a => a.Id, a => a.Sounds.Select(s => new { id = s.Id, name = s.Name }))
        };
    }
    // ---- Notices and the DCS build line on Home: answered outside the command lock (the feed waits up to 10 s) ----
    private readonly Notices _notices = notices ?? new Notices(service.StateRoot, log: AppLog.Info);
    /// <summary>The notices last shown, by id: Open link opens only a link of one of them, never an address from the page.</summary>
    private IReadOnlyDictionary<string, Notice> _shownNotices = new Dictionary<string, Notice>();
    private Task<string>? NoticesRequest(string json)
    {
        if (json.Length > 1024 || !json.Contains("\"notices", StringComparison.Ordinal)) return null;
        string? id = null, action; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            action = doc.RootElement.GetProperty("action").GetString();
            if (action is not ("notices" or "noticesDismiss" or "noticesSettings" or "noticesOpen")) return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.TryGetProperty("data", out var d) ? d.Clone() : default;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        string? Field(string name) => data.ValueKind == JsonValueKind.Object && data.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
        return Answer();
        async Task<string> Answer()
        {
            try
            {
                switch (action)
                {
                    case "noticesDismiss":
                        // An important notice stays while it matches: only the others are remembered as closed.
                        if (Field("notice") is not { } dismiss || !_shownNotices.TryGetValue(dismiss, out var closed) || closed.Severity == "important") throw new InvalidOperationException("This notice cannot be closed.");
                        Notices.Dismiss(Settings, dismiss);
                        break;
                    case "noticesSettings":
                        var on = data.ValueKind == JsonValueKind.Object && data.TryGetProperty("on", out var o) && o.ValueKind == JsonValueKind.True;
                        Settings.Update(s => s with { Notices = on });
                        break;
                    case "noticesOpen":
                        if (Field("notice") is not { } open || !_shownNotices.TryGetValue(open, out var notice) || notice.Link is not { } link || !Notices.AllowedLink(link)) throw new InvalidOperationException("This notice has no link.");
                        EnsureInteractive();
                        using (FlightPriority.App.Start(new ProcessStartInfo(link) { UseShellExecute = true })) { }
                        return Reply(id, new { });
                }
                return Reply(id, await NoticesView());
            }
            catch (Exception e)
            {
                if (e is not (IOException or InvalidOperationException or UnauthorizedAccessException or ArgumentException or System.ComponentModel.Win32Exception)) AppLog.Error("Notices", e);
                return JsonData.Serialize(new { id, ok = false, error = e.Message });
            }
        }
    }
    /// <summary>The notices that match this PC (none while they are off), and the line about the installed DCS build: what
    /// the last DCS start on it logged, or, before one, whether the notices list it as checked. Nothing while DCS runs:
    /// the line is about a finished session.</summary>
    private async Task<object> NoticesView()
    {
        var settings = Settings.Load();
        var feed = settings.Notices ? await _notices.Refresh() : null;
        return await Task.Run(() =>
        {
            var applied = service.ReadAppliedProfile();
            var options = EngineOptionsPath();
            var installed = DcsBuild.Installed(applied?.Executable ?? _dcs ?? _inventory.DcsExecutable);
            var session = DcsBuild.FromFile(DcsLogPath(options), moduleLog: false);
            var context = new NoticeContext(ProductInfo.Version, installed ?? session, applied is null ? null : Notices.RouteKey(applied.Profile),
                applied is null ? [] : Notices.Features(applied.Profile), DateTimeOffset.UtcNow);
            var shown = Notices.Select(feed, context, settings.DismissedNotices);
            _shownNotices = shown.ToDictionary(n => n.Id);
            DcsCompatibility? compat = null;
            var running = DcsRunning();
            if (!running)
            {
                var module = options is null ? null : EngineOptimizations.ModuleDirectory(options);
                var moduleBuild = module is null ? null : DcsBuild.FromFile(EngineOptimizations.ModuleLog(module), moduleLog: true);
                var engine = options is null ? null : EngineOptimizations.Read(options, DcsLogPath(options), false, EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), options));
                compat = DcsCompatibility.Assess(installed, session, moduleBuild, engine, Notices.IsVerified(feed, ProductInfo.Version, installed ?? session));
            }
            return (object)new
            {
                enabled = settings.Notices, checkedAt = settings.Notices ? _notices.LastCheck()?.CheckedAt : null, dcsRunning = running,
                notices = shown.Select(n => new { id = n.Id, severity = n.Severity, title = n.Title, body = n.Body, link = n.Link is not null, dismissible = n.Severity != "important" }),
                compat = compat is null ? null : new { kind = compat.Kind, build = compat.Build, @short = compat.Short, text = compat.Text, count = compat.Count, parts = compat.Parts }
            };
        });
    }
    /// <summary>ui\links.json next to the interface (the offline verification passes its own copy).</summary>
    private SupportLinks.Links Links() => SupportLinks.Read(linksPath ?? Path.Combine(AppContext.BaseDirectory, "ui", "links.json"));
    /// <summary>This version's section of docs\RELEASE_NOTES.md (shipped in files\docs); null when the copy has none.</summary>
    private string? ReleaseNotes()
    {
        try
        {
            var path = releaseNotesPath ?? Path.Combine(AppContext.BaseDirectory, "docs", "RELEASE_NOTES.md");
            return File.Exists(path) ? Updates.ReleaseNotesSection(File.ReadAllText(path), ProductInfo.Version) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }
    /// <summary>DCS Control was used before this start (a draft, a record of original files or a profile folder exists):
    /// its first start of a new version is an update, not a new installation.</summary>
    private bool UsedBefore() => File.Exists(Drafts.Path) || Directory.Exists(service.Originals.Directory) || Directory.Exists(service.ManagedRoot);
    private object UpdateView()
    {
        UpdateCheck? check; bool checking;
        lock (_updateLock) { check = _lastCheck; checking = _checking is not null; }
        var u = check?.Update;
        return new { enabled = Settings.Load().CheckForUpdates, current = ProductInfo.Version, checking, checkedAt = check?.CheckedAt, error = check?.Error,
            update = u is null ? null : new { version = u.Version, @short = u.Short, pageUrl = u.PageUrl, notes = u.Notes, published = u.Published, canInstall = u.CanInstall, bytes = u.SetupBytes },
            installing = _installing || _handedOff, handedOff = _handedOff, rollingBack = _rollingBack, cancellable = _installing && !_handedOff && !_committed, rollback = RollbackView(), downloaded = _downloaded is { } d ? new { done = d.Done, total = d.Total } : null, message = _updateMessage,
            portable = !Installed, appFolder = Shown(AppRoot), installFolder = Shown(UpdateFolder()) };
    }
    /// <summary>Go back, as Help &amp; support shows it: the version one step back (null: looked up on GitHub when asked),
    /// or why there is none; whether it starts from its defaults (no copy of its settings); and where settings set
    /// aside earlier are.</summary>
    private object RollbackView()
    {
        var target = _rollback.Target(); var reason = target.Reason;
        if (reason is not null && _rollback.SetAside() is { } kept)
            reason += $" Your settings from {ReleaseVersion.Parse(kept.Version)?.Short ?? kept.Version} are kept in {Shown(kept.Folder)}.";
        return new { available = reason is null, version = target.Version, @short = ReleaseVersion.Parse(target.Version)?.Short, reason, fresh = !_rollback.HasSnapshot(target.Version) };
    }
    /// <summary>
    /// Go back to the earlier version: its signed setup (kept on this PC, else downloaded again) is verified like an
    /// update, DCS is put back to stock with this version's own restore (the earlier one may not know every file this one
    /// manages), the settings are switched (<see cref="Rollback.Prepare"/>), and the setup replaces this installation
    /// once this process has exited. Refused while DCS runs. Anything that fails before DCS is put back to stock leaves
    /// this version, DCS and the settings as they were; a failure after that leaves DCS stock (the error says so) and the
    /// settings as they were.
    /// </summary>
    private async Task GoBack()
    {
        var target = _rollback.Target();
        if (target.Reason is not null) throw new InvalidOperationException(target.Reason);
        CancellationTokenSource cancel;
        lock (_updateLock)
        {
            if (_handedOff) throw new InvalidOperationException("DCS Control is already being replaced.");
            if (_installing) throw new InvalidOperationException("A download is already running.");
            _installing = _rollingBack = true; _downloadCancel = cancel = new();
        }
        var locked = false;
        try
        {
            if (DcsRunning()) throw new InvalidOperationException("Close DCS before going back to the earlier version.");
            _downloaded = null; _updateMessage = "Looking for the earlier version…";
            var version = target.Version;
            var setup = version is null ? null : await Task.Run(() => _updates.KeptSetup(version));
            if (setup is null)
            {
                try
                {
                    var release = await _updates.Earlier(version, cancel.Token);
                    version = release.Version;
                    _updateMessage = "Downloading DCS Control " + release.Short + "…";
                    setup = await _updates.Download(release, new Progress<(long Done, long Total)>(p => _downloaded = p), cancel.Token);
                }
                catch (OperationCanceledException) when (cancel.IsCancellationRequested) { throw new InvalidOperationException("The download was cancelled. Nothing changed."); }
            }
            var name = "DCS Control " + (ReleaseVersion.Parse(version)?.Short ?? version);
            _updateMessage = "Signature verified.";
            if (DcsRunning()) throw new InvalidOperationException("Close DCS before going back to the earlier version.");
            if (!await _commands.WaitAsync(TimeSpan.FromSeconds(5))) throw new InvalidOperationException("Finish the current operation (Launch, Apply, Back to stock DCS...), then go back.");
            locked = true;
            using var hold = _updates.HoldVerified(setup, "The earlier version's setup changed after it was verified. Nothing changed.");
            // The offline verification's fixture setup is not a program and carries no version.
            if (!offline && (ReleaseVersion.Parse(FileVersionInfo.GetVersionInfo(setup).ProductVersion ?? "") is not { } carried || ReleaseVersion.Parse(version) is not { } wanted || carried.CompareTo(wanted) != 0))
                throw new InvalidDataException("The setup is not " + name + ". Nothing changed.");
            // Cancel is honoured up to here (a click while the kept setup was verified, or just after the download);
            // from here DCS's files and the settings change, and the button no longer says Cancel.
            // The offline verification's kept setup is verified in a few milliseconds: it holds here briefly so its
            // Cancel-right-after-Go-back check lands before this point on any machine (a fast one reached it first, 2026-12-11).
            if (offline) try { await Task.Delay(TimeSpan.FromMilliseconds(500), cancel.Token); } catch (OperationCanceledException) { }
            lock (_updateLock)
            {
                if (cancel.IsCancellationRequested) throw new InvalidOperationException("Going back was cancelled. Nothing changed.");
                _committed = true;
            }
            // DCS first: every file this version changed goes back to its original, with this version's own record.
            var (dcs, options) = (CurrentInventory.DcsExecutable, CurrentInventory.OptionsPath);
            Invalidate();
            // Like Back to stock DCS, the window does not close in the middle.
            RestoreResult restored;
            _writing = "restore";
            try { restored = await Task.Run(() => service.RestoreOriginals(dcs, options)); }
            finally { _writing = null; }
            if (!restored.Complete) throw new InvalidOperationException("DCS could not be put back to stock first" + (restored.Conflicts.Count > 0 ? " (" + restored.Conflicts[0] + ")" : "") + ". Use Back to stock DCS, then go back.");
            // From here DCS is stock: a failure says so, and Home shows nothing applied.
            static Exception LeftStock(Exception e) => e is IOException or UnauthorizedAccessException or InvalidOperationException or InvalidDataException or System.Text.Json.JsonException or System.ComponentModel.Win32Exception
                ? new InvalidOperationException(e.Message.TrimEnd() + " DCS was put back to stock; Launch DCS applies your profile again.", e) : e;
            PendingRollback pending;
            try { lock (_draftLock) { pending = _rollback.Prepare(version!, Settings); _stateFrozen = true; } }
            catch (Exception e) { Invalidate(); if (LeftStock(e) is { } wrapped && wrapped != e) throw wrapped; throw; }
            try
            {
                if (offline)
                {
                    lock (_draftLock) { _rollback.Undo(pending, Settings); _stateFrozen = false; }
                    _updateMessage = "Offline verification: the setup of " + name + " was verified and the settings were switched and put back; the setup was not started.";
                    // The fixture download goes again: the verification ends with only the update's own download.
                    hold.Dispose();
                    try { Directory.Delete(Path.GetDirectoryName(setup)!, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
                    _commands.Release(); locked = false; return;
                }
                var start = new ProcessStartInfo(setup) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(setup)! };
                foreach (var argument in new[] { "--update", "--wait-pid", Environment.ProcessId.ToString(System.Globalization.CultureInfo.InvariantCulture), "--relaunch", "--destination", AppRoot, "--relaunch-path", Path.Combine(AppRoot, "DcsControl.exe") }) start.ArgumentList.Add(argument);
                lock (_updateLock) _handedOff = true;
                _updateMessage = "Going back to " + name + ". DCS Control closes now and starts again when it is done.";
                await Updates.StartSetup(() => FlightPriority.App.Start(start), SetupWait);
            }
            catch (Exception failed)
            {
                lock (_draftLock) { try { _rollback.Undo(pending, Settings); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { AppLog.Error("Go back", e); } _stateFrozen = false; }
                Invalidate();
                if (LeftStock(failed) is { } wrapped && wrapped != failed) throw wrapped;
                throw;
            }
            AppLog.Info("Going back to " + version + " started: " + setup);
            if (owner is not null) _ = Task.Delay(500).ContinueWith(_ => owner.Dispatcher.BeginInvoke(owner.Close), TaskScheduler.Default);
        }
        catch { lock (_updateLock) _handedOff = false; _downloaded = null; _updateMessage = null; if (locked) _commands.Release(); throw; }
        finally { lock (_updateLock) { _installing = false; _committed = false; if (!_handedOff) _rollingBack = false; _downloadCancel = null; } cancel.Dispose(); }
    }
    /// <summary>A folder as the update dialog names it; the offline verification's renders ship with the release, so there
    /// the Windows user's profile folder reads %USERPROFILE%.</summary>
    private string Shown(string path)
    {
        var profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        return offline && profile.Length > 3 && path.StartsWith(profile, StringComparison.OrdinalIgnoreCase) ? "%USERPROFILE%" + path[profile.Length..] : path;
    }
    /// <summary>
    /// Update: downloads the setup and its signature, verifies the signature with the release key (a mismatch deletes the
    /// download and stops), refuses while DCS runs, then starts the setup, which replaces this installation (or, from an
    /// unzipped copy, installs in the standard folder) once this process has exited, and closes the window.
    /// </summary>
    private async Task InstallUpdate()
    {
        var update = _lastCheck?.Update ?? throw new InvalidOperationException("No update is available. Use Check now first.");
        if (!update.CanInstall) throw new InvalidOperationException("This release has no installer to download. Open its page on GitHub instead.");
        CancellationTokenSource cancel;
        lock (_updateLock)
        {
            if (_handedOff) throw new InvalidOperationException("The update is already installing.");
            if (_installing) throw new InvalidOperationException("The update is already being downloaded.");
            _installing = true; _downloadCancel = cancel = new();
        }
        var locked = false;
        try
        {
            if (DcsRunning()) throw new InvalidOperationException("Close DCS before updating DCS Control.");
            _downloaded = null; _updateMessage = "Downloading DCS Control " + update.Short + "…";
            string setup;
            try { setup = await _updates.Download(update, new Progress<(long Done, long Total)>(p => _downloaded = p), cancel.Token); }
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { throw new InvalidOperationException("The download was cancelled. Nothing was installed."); }
            _updateMessage = "Signature verified.";
            if (offline) { _updateMessage = "Offline verification: the update's signature was verified; the setup was not started."; return; }
            if (DcsRunning()) throw new InvalidOperationException("Close DCS before updating DCS Control.");
            // Never in the middle of Launch, Apply or Back to stock DCS: the command lock is taken and kept until the app closes.
            // A short wait: the checks that follow every edit hold the lock for a moment, which is not "an operation".
            if (!await _commands.WaitAsync(TimeSpan.FromSeconds(5))) throw new InvalidOperationException("Finish the current operation (Launch, Apply, Back to stock DCS...), then update.");
            locked = true;
            // Held open (no writing or deleting) from the second check until the setup runs: the file waited in %TEMP%.
            using var hold = _updates.HoldVerified(setup, "The downloaded update changed after it was verified. Nothing was installed.");
            // A signature covers the file, not the release it was offered as: the setup must be the version announced.
            if (ReleaseVersion.Parse(FileVersionInfo.GetVersionInfo(setup).ProductVersion ?? "") is not { } carried || ReleaseVersion.Parse(update.Version) is not { } offered || carried.CompareTo(offered) != 0)
                throw new InvalidDataException("The downloaded setup is not DCS Control " + update.Short + ". Nothing was installed.");
            var start = new ProcessStartInfo(setup) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(setup)! };
            foreach (var argument in new[] { "--update", "--wait-pid", Environment.ProcessId.ToString(System.Globalization.CultureInfo.InvariantCulture), "--relaunch", "--destination", UpdateFolder() }) start.ArgumentList.Add(argument);
            // A failed update starts this copy again (an unzipped one is not where the update installs).
            if (File.Exists(Path.Combine(AppRoot, "DcsControl.exe"))) { start.ArgumentList.Add("--relaunch-path"); start.ArgumentList.Add(Path.Combine(AppRoot, "DcsControl.exe")); }
            lock (_updateLock) _handedOff = true;
            _updateMessage = "Installing DCS Control " + update.Short + ". DCS Control closes now and starts again when it is done.";
            await Updates.StartSetup(() => FlightPriority.App.Start(start), SetupWait);
            AppLog.Info("Update to " + update.Version + " started: " + setup);
            // Closed once the reply reached the page; the setup waits for this process to exit.
            if (owner is not null) _ = Task.Delay(500).ContinueWith(_ => owner.Dispatcher.BeginInvoke(owner.Close), TaskScheduler.Default);
        }
        catch { lock (_updateLock) _handedOff = false; _downloaded = null; _updateMessage = null; if (locked) _commands.Release(); throw; }
        finally { lock (_updateLock) { _installing = false; _downloadCancel = null; } cancel.Dispose(); }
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
    /// <summary>"Pimax Play changed …" while the applied profile follows Pimax Play and its values changed since Apply;
    /// Launch DCS updates the focus area first.</summary>
    private static string? FoveaChanged(AppliedProfile? applied) =>
        applied is not null && PimaxFovea.UsesPimaxPlay(applied.Profile) && PimaxFovea.Resolve(applied.Profile) is { Pimax: { } pimax } resolved
            && !PimaxFovea.SameFovea(resolved.Profile, applied.Fovea ?? AppliedFovea.From(applied.Profile, null))
            ? PimaxFovea.WillUpdate(pimax, applied.Profile.Gaze) : null;
    /// <summary>A running DCS.exe; the offline verification host reports none.</summary>
    private bool DcsRunning() => offline ? _offlineDcs : DcsProcess.AnyRunning();

    /// <summary>The launch's "DCS launch:" line and, in VR, the headset software of this flight (<see cref="ControlService.RecordLaunch"/>).</summary>
    private void RecordLaunch(bool in2D)
    {
        try { service.RecordLaunch(in2D, CurrentInventory, _profile, AppLog.Info); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { AppLog.Error("Headset runtime record", e); }
    }
    /// <summary>Counts how long DCS has looked stuck on its own timer, so a minimised window does not start the count
    /// again. The offline verification host has no DCS: its smoke test says what is stuck.</summary>
    private readonly DcsStuckWatch? _stuck = offline ? null : new DcsStuckWatch();
    /// <summary>Whether DCS runs, after each reading of the stuck watch (every 8 s on its timer, also while the window is
    /// minimised and the page asks nothing). None on the offline verification host.</summary>
    public event Action<bool>? DcsRunningWatched
    {
        add { if (_stuck is not null) _stuck.RunningRead += value; }
        remove { if (_stuck is not null) _stuck.RunningRead -= value; }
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
    private IReadOnlyList<DcsInstance> _offlineInstances = OfflineDcs;
    // Real-size start ticks (about 6.4e17, past the 53 bits a JavaScript number keeps): this one and the restarted one
    // are one and the same JavaScript number, so the smoke passes only while the ticks cross the page exactly.
    private static readonly IReadOnlyList<DcsInstance> OfflineDcs = [new(4242, 639012345678901234)];
    /// <summary>A DCS the offline verification's smoke test says is running (never set outside that host).</summary>
    private volatile bool _offlineDcs;
    private readonly Lock _boostCacheLock = new();
    private (DateTime At, string Key, object Reply)? _boostCache;
    /// <summary>Keeps the running programs and video memory read before DCS started: while DCS runs they are not read again.</summary>
    private readonly BoostPlanReader _boostReader = new();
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
    /// <summary>
    /// Live mode: while DCS runs, an edit of a setting its components re-read in flight is written at once
    /// (<see cref="ControlService.ApplyLive"/>); the rest waits for the next launch. Refused while Launch, Apply or Back to
    /// stock DCS runs; otherwise it waits briefly for the command lock (the checks after each edit hold it for a moment).
    /// Replies with what was applied and what waits, not the whole state.
    /// </summary>
    private Task<string>? LiveApplyRequest(string json)
    {
        if (json.Length > 128 * 1024 || !json.Contains("\"liveApply\"", StringComparison.Ordinal)) return null;
        string? id = null; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "liveApply") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.GetProperty("data").Clone();
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        return Answer();
        async Task<string> Answer()
        {
            if (_writing is not null || !await _commands.WaitAsync(TimeSpan.FromSeconds(3)))
                return JsonData.Serialize(new { id, ok = false, error = "Another operation is running. Try again when it is done." });
            try
            {
                if (_writing is not null) throw new InvalidOperationException("Another operation is running. Try again when it is done.");
                ReadDraft(data);
                var draftNow = _profile; var inventory = CurrentInventory;
                // DCS is flying: the Live work runs below normal priority (review 04). The managed priority, restored before
                // the pool thread goes back; Windows' background mode would also drop the thread to idle CPU and memory
                // priority while it holds the record's lock, which a command on the window's side may wait for.
                var (result, elapsedMs, hashedBytes) = await Task.Run(() =>
                {
                    var thread = Thread.CurrentThread; var priority = thread.Priority;
                    var started = Stopwatch.GetTimestamp(); var hashedBefore = Hashing.BytesHashed;
                    try
                    {
                        thread.Priority = ThreadPriority.BelowNormal;
                        var applied = service.ApplyLive(draftNow, inventory);
                        return (applied, Stopwatch.GetElapsedTime(started).TotalMilliseconds, Hashing.BytesHashed - hashedBefore);
                    }
                    finally { thread.Priority = priority; }
                });
                if (result.Written.Count > 0) AppLog.Info("Live: " + string.Join(", ", result.Written) + " (" + string.Join(", ", result.Applied) + ")"
                    + FormattableString.Invariant($" in {elapsedMs:0} ms, {hashedBytes} bytes hashed"));
                // Cheeky saves its INI itself: read again in a moment, written once more if its save dropped a value.
                if (result.Rechecks is { Count: > 0 } rechecks)
                    _ = Task.Run(async () =>
                    {
                        try
                        {
                            var outcomes = await service.RecheckLiveAsync(rechecks);
                            if (outcomes.Any(o => o != LiveRecheckOutcome.Kept)) AppLog.Info("Live recheck: " + string.Join(", ", outcomes));
                        }
                        catch (Exception e) { AppLog.Error("Live recheck", e); }
                    });
                return Reply(id, result);
            }
            catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
            finally { _commands.Release(); }
        }
    }
    private string? _previewFoveaStamp;
    /// <summary>A SOFA file picked whose name was taken: the page sends another name for it (the path stays here).</summary>
    private string? _pendingSofa;
    private readonly IHrtfConverter _hrtfConverter = hrtfConverter ?? new CliHrtfConverter();
    private string? _dcs, _options, _sboys;
    private ApplyPlan? _plan;
    private ReadinessReport? _readiness;
    private Dictionary<string, string>? _sboysHashes;
    private string _status = "Ready. Launch DCS applies these settings, then starts DCS.";
    private string _report = "Files Launch DCS writes lists what Launch DCS will write.";
    public string StateRoot => service.StateRoot;
    public async Task<string> Handle(string json)
    {
        // Requests answered outside the command lock; every await sits inside the try, so nothing escapes to the window.
        try
        {
            if (BoostPlanRequest(json) is { } boostPlan) return await boostPlan;
            if (SaveDraftRequest(json) is { } savedDraft) return savedDraft;
            if (LastFlightRequest(json) is { } lastFlight) return await lastFlight;
            if (UpdateRequest(json) is { } update) return await update;
            if (NoticesRequest(json) is { } noticesReply) return await noticesReply;
            if (JoystickRequest(json) is { } joystick) return joystick;
            if (BindingsRequest(json) is { } bindings) return await bindings;
            if (StatusRequest(json) is { } status) return await status;
            if (LiveApplyRequest(json) is { } live) return await live;
        }
        catch (Exception e) { AppLog.Error("Request", e); return JsonData.Serialize(new { id = RequestId(json), ok = false, error = e.Message }); }
        // Read-only and cheap: polled by the page so Launch and Restore lock while DCS runs.
        if (json.Length < 512 && json.Contains("\"dcsStatus\"", StringComparison.Ordinal))
        {
            string? statusId = null;
            try
            {
                using var doc = JsonDocument.Parse(json);
                if (doc.RootElement.GetProperty("action").GetString() == "dcsStatus")
                {
                    statusId = doc.RootElement.GetProperty("id").GetString();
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
                    // The census's line too, which lands after the scan that started it.
                    return Reply(statusId, new { dcsRunning = runningNow, dcsStuck = stuckFor, dcsStuckIds = DcsStuckIds(stuckFor), vramLine = runningNow ? null : _vramLine, launchNotice = LaunchNoticeNow(runningNow) });
                }
            }
            catch (Exception e) { return JsonData.Serialize(new { id = statusId, ok = false, error = e.Message }); }
        }
        // Title-bar buttons answer at once, not after a running command; the window refuses to close while files are written.
        if (json.Length < 512 && json.Contains("\"window\"", StringComparison.Ordinal))
        {
            string? windowId = null;
            try
            {
                using var doc = JsonDocument.Parse(json);
                if (doc.RootElement.GetProperty("action").GetString() == "window")
                { windowId = doc.RootElement.GetProperty("id").GetString(); return Reply(windowId, Window(doc.RootElement.GetProperty("data").GetProperty("op").GetString())); }
            }
            catch (Exception e) { return JsonData.Serialize(new { id = windowId, ok = false, error = e.Message }); }
        }
        await _commands.WaitAsync();
        string? id = null;
        (VrProfile, string?, string?, InventorySnapshot, (int, int)?, string)? wizardBefore = null;
        try
        {
            if (json.Length > 128 * 1024) throw new InvalidDataException("The request is too large.");
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            id = root.GetProperty("id").GetString();
            var action = root.GetProperty("action").GetString();
            var data = root.GetProperty("data");
            // The guided setup checks its candidate (replace=true): the page's own draft, paths and scan are kept from before.
            if (action == "checkReadiness" && data.TryGetProperty("replace", out var replace) && replace.ValueKind == JsonValueKind.True)
                wizardBefore = (_profile, _dcs, _options, _inventory, _eyeResolution, _status);
            if (action is "launch" or "launch2d" or "apply" or "restore" or "grantWriteAccess") _writing = action;
            // import and restore reply with the profile too: without the page's draft they would bring back an older one.
            if (action is "preview" or "apply" or "launch" or "launch2d" or "resetNeural" or "save" or "export" or "refresh" or "checkReadiness" or "import" or "restore" or "prepareSboys" or "importSboys" or "openSboys" or "detect" or "diagnosticPackage" or "grantWriteAccess" or "presetSave" or "presetRename" or "presetDelete" or "presetDuplicate") ReadDraft(data);
            switch (action)
            {
                case "ready":
                    if (!_shownApplied) { _shownApplied = true; ShowAppliedProfile(); }
                    await Capture(); break;
                case "engineFacts":
                    // Another profile's Engine facts (the guided setup's preview): the same rule as the draft's, nothing kept.
                    try { return Reply(id, EngineView(JsonData.Deserialize<VrProfile>(data.GetProperty("profile").GetRawText()))); }
                    catch (Exception e) when (e is JsonException or InvalidDataException or KeyNotFoundException or InvalidOperationException) { return Reply(id, new { }); }
                case "changed":
                    // Every edit: the checks and the dxgi.dll question follow the draft as it is now (the page shows them
                    // without a full refresh). A draft that cannot be read yet (a value being typed) only drops the plan.
                    // The DCS-status poll asks again with the same draft (keep): Review files and the checks stay.
                    if (!(data.ValueKind == JsonValueKind.Object && data.TryGetProperty("keep", out var keep) && keep.ValueKind == JsonValueKind.True)) Invalidate();
                    if (data.ValueKind != JsonValueKind.Object || !data.TryGetProperty("profile", out _)) return Reply(id, new { invalidated = true });
                    try { ReadDraft(data); }
                    catch (Exception e) when (e is JsonException or InvalidDataException or KeyNotFoundException or InvalidOperationException) { return Reply(id, new { invalidated = true }); }
                    // Off the UI thread: the checks read the applied record (its lock) and the dxgi.dll check hashes files.
                    var draftNow = _profile;
                    var (issues, foreignDxgi, headsetRefresh, ownQuadViews, addOns) = await Task.Run(() => (Issues(), service.ForeignDxgi(draftNow, CurrentInventory), HeadsetRefresh.Detect(draftNow.Runtime), OwnQuadViewsView(draftNow), OtherLayers.AddOns(draftNow, CurrentInventory)));
                    return Reply(id, new { invalidated = true, issues, foreignDxgi, headsetRefresh, ownQuadViews, addOns, engine = EngineView(draftNow) });
                case "detect":
                    EnsureInteractive();
                    // Proposes a profile from the running headset route and existing tool settings. Nothing is applied
                    // until the user accepts it and previews.
                    await Capture();
                    var detection = await Task.Run(() => SetupDetection.Detect(_profile, CurrentInventory, new DetectionSources { SavedRuntimes = service.SavedRuntime }));
                    _activeRoute = (DateTime.UtcNow, detection.Active);
                    var detectedRefresh = await Task.Run(() => HeadsetRefresh.Detect(detection.Profile.Runtime));
                    return Reply(id, new { profile = JsonData.ProfileNode(detection.Profile), detected = detection.Detected, notes = detection.Notes, active = detection.Active.Summary,
                        activeRoute = new { route = detection.Active.Route?.ToString(), summary = detection.Active.Summary }, headsetRefresh = detectedRefresh });
                case "refresh": Invalidate(); await Capture(); _status = "PC rescanned."; break;
                case "inventoryHashes":
                    // The PC page's file list was opened: its files are hashed now, and at every later scan.
                    _fileHashes = true;
                    // A rescan that finished while hashing is kept (never the older inventory put back over it).
                    await WindowsInventory.HashLatestAsync(() => _inventory, hashed => _inventory = hashed);
                    return Reply(id, new { files = CurrentInventory.Files });
                case "pimaxFovea":
                    // Read-only: Pimax Play's Quad View values as they are on disk now.
                    await RefreshEyeResolution();
                    return Reply(id, new { pimax = PimaxView() });
                case "checkReadiness":
                    Invalidate(); await Capture();
                    _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
                    if (FoveaFact(_profile) is { } fact)
                        _readiness = _readiness with { Checks = [.. _readiness.Checks, new("pimax-fovea", fact.Severity == IssueSeverity.Warning ? CheckState.Warning : CheckState.Pass, "Focus area from Pimax Play", fact.Message)] };
                    _status = _readiness.CanPrepare ? "Automatic checks done. Confirm the items under Check yourself." : "Setup needs attention. Resolve the listed blockers, then check again.";
                    // The wizard reads this report; afterwards (finally, even on an error) the page's draft, paths and scan come
                    // back, and the Checks page does not show a check made with the candidate.
                    if (wizardBefore is not null) return Reply(id, new { readiness = _readiness });
                    _report = JsonData.Serialize(_readiness); break;
                case "openGuide":
                    EnsureInteractive(); var guide = data.GetProperty("guide").GetString();
                    var url = guide switch {
                        "sboys" => "https://github.com/sboys3/CustomHeadsetOpenVR/releases/tag/1.3.0",
                        "gaze" => "https://github.com/mbucchia/Quad-Views-Foveated/wiki/Pimax-Crystal",
                        "pimax" => "https://pimax.com/pages/downloads",
                        "steamvr" => "https://store.steampowered.com/app/250820/SteamVR/",
                        "virtualdesktop" => "https://www.vrdesktop.net/",
                        "vcredist" => "https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist",
                        "nvidia" => "https://www.nvidia.com/en-us/drivers/", _ => throw new InvalidDataException("Unknown setup guide.") };
                    using (var process = FlightPriority.App.Start(new ProcessStartInfo(url) { UseShellExecute = true })) { } break;
                case "preview":
                    // Review files: read-only. Lists every file a fresh apply of this draft writes; Launch DCS rebuilds
                    // and checks the plan itself, so nothing here has to be approved first.
                    Invalidate(); await Capture();
                    var fovea = PimaxFovea.Resolve(_profile);
                    _plan = await Task.Run(() => service.Preview(_profile, CurrentInventory, fovea));
                    _previewFoveaStamp = fovea.Pimax?.Stamp;
                    var current = service.ReadAppliedProfile();
                    _report = (fovea.Applies ? string.Join("\n", fovea.Notes.Prepend("Focus area from Pimax Play:")) + "\n\n" : "") + service.Describe(_plan);
                    _status = $"Review · {_plan.Files.Count} files. " + (current is null ? "Launch DCS backs up the originals, then writes them."
                        : ControlService.SameDraft(_profile, current.Profile) ? "This is the applied profile: Launch DCS writes nothing new" + (FoveaChanged(current) is null ? "." : " except Pimax Play's new focus values.")
                        : $"Launch DCS writes them over {current.Profile?.Name ?? current.Journal.ProfileId}; the original files stay backed up.")
                        + (fovea.Pimax is { } pimax ? " " + PimaxFovea.Summary(pimax, bundled: true) : fovea.Applies ? " " + fovea.Notes[0] : ""); break;
                case "grantWriteAccess":
                    EnsureInteractive(); await Capture();
                    _status = await EnsureWritable(LaunchSafety.ProfileFolders(_profile, CurrentInventory), askedByPilot: true)
                        ? "Write access granted: DCS Control can now write the profile's files." : "DCS Control can already write to every folder this profile uses.";
                    Invalidate(); break;
                case "apply":
                    // Apply without launching: the same steps as Launch DCS, with Pimax Play's values read now.
                    Invalidate(); await Capture();
                    var synced = await WithWriteAccess(() => service.SyncApplied(_profile, CurrentInventory), () => LaunchSafety.ProfileFolders(_profile, CurrentInventory));
                    _status = synced.Message + " Start DCS with Launch DCS so it receives the profile's OpenXR environment.";
                    _report = SyncReport(synced); break;
                case "restore":
                    // Back to stock DCS: every path DCS Control changed goes back to what was there before.
                    Invalidate();
                    // The DCS shown is also searched for DCS Control's files the record does not list (a lost record).
                    var (restoreDcs, restoreOptions) = (CurrentInventory.DcsExecutable, CurrentInventory.OptionsPath);
                    var damagedRecord = await Task.Run(() => service.Originals.Status().State == "damaged");
                    var restored = await Task.Run(() => service.RestoreOriginals(restoreDcs, restoreOptions));
                    // A file left behind in a protected folder (DCS under Program Files): one Windows prompt, then the rest.
                    if (!restored.Complete && !offline)
                    {
                        var restoreFolders = await Task.Run(() => service.Originals.Status().Files.Select(f => f.Path)
                            .Concat(service.LeftoverFiles(restoreDcs, restoreOptions).Select(f => f.Path)).Select(Path.GetDirectoryName).OfType<string>().ToList());
                        if (await Task.Run(() => { LaunchSafety.ForgetWriteProbes(); return LaunchSafety.UnwritableFolders(restoreFolders); }) is { Count: > 0 }
                            && await EnsureWritable(restoreFolders, askedByPilot: false, throwWhenBlocked: false))
                            restored = await Task.Run(() => service.RestoreOriginals(restoreDcs, restoreOptions));
                    }
                    // A damaged record: only DCS Control's own files went, and the page says what could not be put back.
                    if (damagedRecord) { _status = restored.Complete ? "Back to stock DCS: DCS Control's own files are removed. Check DCS's settings: the damaged record could not say what they were before." : "Back to stock DCS could not finish with the damaged record."; _report = string.Join("\n", restored.Conflicts); break; }
                    // Files left in place (changed since, or in a folder that is gone) are counted, not called restored (review 10).
                    _status = !restored.Complete ? "Some original files could not be restored; they are still listed under Help."
                        : restored.LeftInPlace is { } leftInPlace ? "Back to stock DCS: " + leftInPlace + "."
                        : "Back to stock DCS: every file and setting DCS Control changed is back to its original. DCS runs as if the app had never been used.";
                    // A complete result can still say something (an OpenXR layer folder that could not be removed).
                    {
                        // Audit 2026-12-12 (restore F3): an unreadable options.lua was put back whole, so "your own changes
                        // stay" would be wrong; the line under the headline says what happened instead.
                        var keptEdits = !restored.Conflicts.Any(c => c.Contains(OriginalsStore.WholeFileMarker, StringComparison.Ordinal));
                        var lua = keptEdits ? " In options.lua only DCS Control's settings were put back; your own changes stay." : "";
                        _report = restored.Complete ? string.Join("\n", [(restored.LeftInPlace is null ? "Every file DCS Control changed is back to its original." : "The other files DCS Control changed are back to their originals.") + lua, .. restored.Conflicts]) : string.Join("\n", restored.Conflicts);
                    }
                    break;
                case "dlssFocus":
                    // Read-only: why DLSS 5 did or did not reach the focus area in the last session (Cheeky's log).
                    var focusFallback = _dcs ?? _inventory.DcsExecutable;
                    return Reply(id, new { report = await Task.Run(() =>
                    {
                        var exe = service.ReadAppliedProfile()?.Executable ?? focusFallback;
                        return Diagnostics.DiagnoseDlssFocus(exe is null ? null : Path.GetDirectoryName(exe));
                    }) });
                case "configuredVsRan":
                    // Read-only: the applied profile against the logs of the last DCS start, with the table as text to copy.
                    // The text adds frame generation in the last session, from the whole OFXR log (numbers and times only).
                    var ranRows = (await Task.Run(ConfiguredVsRanNow)).Select(r => r.Shown()).ToList();
                    var ranOfxr = await Task.Run(OfxrSessionNow);
                    return Reply(id, new { rows = ranRows, text = $"DCS Control {ProductInfo.VersionAndCommit}: set and ran at the last DCS start (!! = check)\n" + Diagnostics.FormatRanTable(ranRows, "Set", "Last DCS start") + "\n" + ranOfxr });
                case "diagnosticPackage":
                    EnsureInteractive();
                    var packageDialog = new SaveFileDialog { Filter = "Diagnostic package|*.zip", FileName = $"dcs-control-diagnostics-{DateTime.Now:yyyyMMdd-HHmm}.zip" };
                    if (packageDialog.ShowDialog(owner) != true) break;
                    await Capture(hashFiles: true); _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
                    var packageApplied = await Task.Run(service.ReadAppliedProfile);
                    var packageDcs = packageApplied?.Executable ?? _dcs ?? CurrentInventory.DcsExecutable;
                    var packageOptions = packageApplied?.OptionsPath ?? _options ?? CurrentInventory.OptionsPath;
                    var packageSources = new DiagnosticSources(service.StateRoot, packageApplied?.Folder,
                        packageOptions, packageDcs, _profile.Runtime, SteamVrSettings: HeadsetRefresh.SteamVrSettings);
                    var packageFocus = await Task.Run(() => Diagnostics.DiagnoseDlssFocus(packageDcs is null ? null : Path.GetDirectoryName(packageDcs)));
                    var packageRefresh = await Task.Run(() => HeadsetRefresh.Detect(_profile.Runtime));
                    var packageHeadset = await Task.Run(() => HeadsetRuntime.Read(CurrentInventory.PimaxVersion, CurrentInventory.ActiveRuntime, HeadsetRefresh.PimaxRuntimeFolder, service.StateRoot, _profile.Runtime));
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
                    break;
                case "pupilOpenLog":
                    EnsureInteractive();
                    var pupilLog = (await Task.Run(service.ReadAppliedProfile)) is { } applied && applied.Profile.ForLaunch().UsesPerceptionLayer
                        ? Path.Combine(applied.PupilShiftFolder, PupilShiftStatus.LogName) : null;
                    if (pupilLog is null || !File.Exists(pupilLog)) throw new InvalidOperationException("No log yet: the layer writes it when DCS starts VR.");
                    using (var process = FlightPriority.App.Start(new ProcessStartInfo(pupilLog) { UseShellExecute = true })) { } break;
                case "engineSuite":
                    EnsureInteractive();
                    var suiteOptions = EngineOptionsPath() ?? throw new InvalidOperationException("Select DCS's options.lua first.");
                    // Installed for Depth boost alone, or with no part on, the module runs no test suite: the flag would wait for a
                    // later flight.
                    if (EngineOptimizations.SuiteRefusal(service.ReadAppliedProfile()?.Profile) is { } suiteRefused) throw new InvalidOperationException(suiteRefused);
                    return Reply(id, new { message = EngineOptimizations.StartSuite(suiteOptions, DcsRunning()) });
                case "engineClearShaderCache":
                    // The same as DcsVr.Cli clear-shader-cache; never while DCS runs (the module reads and writes it).
                    EnsureInteractive();
                    if (DcsRunning()) throw new InvalidOperationException("Close DCS first: it uses the shader cache while it runs.");
                    // This DCS's cache: the one the Engine page shows (see engineStatus).
                    var (clearedFiles, clearedBytes) = await Task.Run(() => EngineShaderCache.Clear(EngineShaderCache.InUse(service.StateRoot, EngineOptionsPath()).Directory));
                    return Reply(id, new { message = clearedFiles == 0 ? "The shader cache was already empty."
                        : string.Format(System.Globalization.CultureInfo.InvariantCulture, "Cleared {0} shader variants ({1:0.0} MB). DCS prepares them again in the first minutes of the next flight.", clearedFiles, clearedBytes / 1048576.0) });
                case "engineOpen":
                    EnsureInteractive();
                    var openOptions = EngineOptionsPath() ?? throw new InvalidOperationException("Select DCS's options.lua first.");
                    var engineStatus = EngineOptimizations.Read(openOptions, DcsLogPath(openOptions), DcsRunning(), EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), openOptions));
                    var engineTarget = data.GetProperty("target").GetString() switch
                    {
                        "report" => engineStatus.LastReport ?? throw new InvalidOperationException("No test report yet."),
                        "log" => engineStatus.LogPath ?? throw new InvalidOperationException("No log yet: DCS writes it when it loads the module."),
                        _ => throw new InvalidDataException("Unknown file.")
                    };
                    using (var process = FlightPriority.App.Start(new ProcessStartInfo(engineTarget) { UseShellExecute = true })) { } break;
                case "resumeTobii":
                    // Desktop Tobii services an ended helper left stopped: started again by the CLI, with one Windows prompt.
                    EnsureInteractive();
                    var tobii = BoostRuntime.TobiiResumeStart(service.StateRoot) ?? throw new InvalidOperationException("A file of DCS Control is missing, so the eye tracker cannot be restarted from here. Restart the \"Tobii Service\" service in Services, or restart Windows.");
                    _status = await Task.Run(() =>
                    {
                        try { using var process = FlightPriority.App.Start(tobii); process?.WaitForExit(); }
                        catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) { return "The Windows prompt was declined: the desktop Tobii eye tracker is still stopped."; }
                        return BoostRuntime.TobiiLeftPaused(service.StateRoot)
                            ? "The desktop Tobii eye tracker could not be started. Restart the \"Tobii Service\" service in Services, or restart Windows."
                            : "Desktop Tobii eye tracker started again.";
                    });
                    break;
                case "openBackups":
                    EnsureInteractive(); Directory.CreateDirectory(service.Originals.Directory);
                    using (var process = FlightPriority.App.Start(new ProcessStartInfo("explorer.exe") { ArgumentList = { service.Originals.Directory }, UseShellExecute = false })) { } break;
                case "launch":
                case "launch2d":
                    // One click: bring the installed profile in line with this draft (nothing, Pimax Play's focus values
                    // in place, or restore + apply), verify the launch contract, then start DCS and CPU Boost.
                    // Launch in 2D does the same and adds DCS's --force_disable_VR: the profile stays applied (VR.enable
                    // too), DCS starts on the monitor. No headset step runs for it (see ControlService.SyncAndLaunch).
                    var in2D = action == "launch2d";
                    Invalidate(); await Capture();
                    // Logged when the census lands (the scan's own, or one younger than 30 s): the launch does not wait for it.
                    _ = (offline || DcsRunning() ? Task.FromResult(_vram) : _vramCache.Refresh()).ContinueWith(t =>
                    { if (t.IsCompletedSuccessfully && t.Result is { } vramBefore) AppLog.Info("Video memory before launch: " + VramCensusReader.Summary(vramBefore)); }, TaskScheduler.Default);
                    if (offline)
                    {
                        // The offline verification host never starts the game: everything up to the process start runs.
                        var (checkedSync, checkedStart) = await Task.Run(() => service.SyncAndPrepareLaunch(_profile, CurrentInventory, in2D));
                        _status = LaunchStatus(checkedSync, in2D ? "Offline verification: launch contract verified, DCS was not started in 2D." : "Offline verification: launch contract verified, DCS was not started.");
                        _report = SyncReport(checkedSync) + "\nLaunch contract verified: " + checkedStart.FileName + (checkedStart.ArgumentList.Count > 0 ? " " + string.Join(' ', checkedStart.ArgumentList) : ""); break;
                    }
                    var (launched, dcsProcess) = await WithWriteAccess(() => service.SyncAndLaunch(_profile, CurrentInventory, in2D), () => LaunchSafety.ProfileFolders(_profile, CurrentInventory));
                    dcsProcess.Dispose();
                    // The headset software is recorded for VR flights only: a flight on the monitor says nothing about it. A
                    // 2D start still writes its "DCS launch:" line, marked, so Configured vs ran knows the VR layers had nothing to do.
                    await Task.Run(() => RecordLaunch(in2D));
                    _status = LaunchStatus(launched, in2D ? "DCS launched in 2D. Your VR profile stays applied." : "DCS launched."); _report = SyncReport(launched); break;
                case "launchCheck":
                    var start = await Task.Run(() => service.PrepareLaunchApplied()); _report = "Launch contract verified: " + start.FileName; break;
                case "resetNeural": _profile = RenoSettings.ResetAdvanced(_profile); Invalidate(); _status = "Advanced DLSS 5 image controls reset to their defaults."; break;
                case "browse":
                    EnsureInteractive();
                    var target = data.GetProperty("target").GetString();
                    if (target is "quadViewsLayerDirectory")
                    {
                        var folder = new OpenFolderDialog { Title = "Select provider folder" };
                        return Reply(id, new { path = folder.ShowDialog(owner) == true ? folder.FolderName : null });
                    }
                    // DLSS 5: NVIDIA's DLSS files are listed, not only nvngx_dlssnr.dll, so a folder holding only nvngx_dlss.dll
                    // does not look empty; picking another file says what is missing (NeuralRuntimeStore.Locate, GitHub #70).
                    var file = new OpenFileDialog { Title = target is "neuralRuntimePath" ? "Select nvngx_dlssnr.dll, NVIDIA's DLSS 5 file" : "Select component", Filter = target switch { "dcs" => "DCS executable|DCS.exe", "options" => "DCS settings|options.lua", "neuralRuntimePath" => "NVIDIA DLSS files|nvngx_dlss*.dll|All DLL files|*.dll","engineDevPayloadPath" => "DcsQvCull payload|*.dll", "engineDevIniPath" => "DcsQvCull settings|*.ini", _ => "OpenXR manifest|*.json" } };
                    return Reply(id, new { path = file.ShowDialog(owner) == true ? file.FileName : null });
                case "rememberRuntime":
                    // The file picked with Browse (DLSS 5 page or guided setup): verified exactly like deployment and kept
                    // as the app's copy, so it is not asked for again. Nothing in the draft or the game changes here.
                    var remembered = await Task.Run(() => service.RememberNeuralRuntime(data.GetProperty("path").GetString() ?? throw new InvalidDataException("Select nvngx_dlssnr.dll.")));
                    Invalidate();
                    return Reply(id, new { savedRuntime = SavedRuntimeView(), retainedRuntime = RetainedRuntime(), message = "Saved a verified copy of nvngx_dlssnr.dll " + remembered.Version + (remembered.Modified ? " (NVIDIA's file changed by a compatibility patch)" : "") + " at " + remembered.Path + ". DLSS 5 uses it from now on." + (GpuInfo.RuntimeNote(remembered.Modified) is { } note ? " " + note : "") });
                case "forgetRuntime":
                    var kept = service.ForgetNeuralRuntime(); Invalidate();
                    return Reply(id, new { savedRuntime = SavedRuntimeView(), retainedRuntime = RetainedRuntime(), message = kept
                        ? "The saved copy is no longer used. Its file stays while the applied settings use it."
                        : "The saved copy was deleted. Select nvngx_dlssnr.dll again to use DLSS 5." });
                case "endDcs":
                    // The pilot asked, twice, to end a DCS that has no window or does not answer: nothing else can be
                    // launched or put back while it stays.
                    var endedMessage = "DCS ended.";
                    // Only the DCS the page warned about (review 07): a DCS started since is never ended by this click.
                    var judged = DcsInstance.FromPage(data);
                    if (offline)
                    {
                        if (judged is not null && !DcsInstance.SameSet(judged, _offlineInstances)) { Invalidate(); _status = DcsProcess.RestartedMessage; throw new InvalidOperationException(DcsProcess.RestartedMessage); }
                        _offlineDcs = false; _offlineStuck = null; _offlineInstances = OfflineDcs;
                    }
                    else
                    {
                        // Between the offer and the second click DCS may have come back (a long mission load): then it stays.
                        // Off the window's thread: each DCS.exe gets up to 5 s to go.
                        if (await Task.Run(() => DcsProcess.EndStuck(judged)) is not { } ended) throw new InvalidOperationException("DCS is responding again, so it was not ended.");
                        if (ended.Restarted) { Invalidate(); _status = DcsProcess.RestartedMessage; throw new InvalidOperationException(DcsProcess.RestartedMessage); }
                        int? elevatedExit = null; var declined = false;
                        // A DCS with administrator rights (GitHub #21): ended by the CLI with them, after one Windows prompt.
                        if (ended.Denied > 0 && DcsProcess.AnyRunningHere() && DcsProcess.ElevatedEndStart(judged: judged) is { } elevated)
                        {
                            _status = "Asking Windows for permission to end DCS…";
                            (elevatedExit, declined) = await Task.Run(() =>
                            {
                                try { using var process = FlightPriority.App.Start(elevated); if (process is null) return ((int?)null, false); process.WaitForExit(); return (process.ExitCode, false); }
                                catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) { return (null, true); } // the prompt was declined
                            });
                        }
                        if (DcsProcess.EndFailure(ended, DcsProcess.AnyRunningHere(), elevatedExit, declined) is { } failure) { Invalidate(); _status = failure; throw new InvalidOperationException(failure); }
                        // A DCS that had already exited (still listed while another program holds on to it, GitHub #49): said so.
                        endedMessage = DcsProcess.EndedMessage(ended);
                    }
                    Invalidate(); _status = endedMessage; break;
                case "presetSave":
                    {   // These settings under a new name (or over a preset, when the page asked first); edits follow it from now on.
                        var presets = Presets; var name = PresetStore.Clean(data.GetProperty("name").GetString());
                        var overwrite = data.TryGetProperty("replace", out var r) && r.ValueKind == JsonValueKind.True;
                        if (presets.Exists(name) && !overwrite) throw new InvalidDataException($"A preset named {name} already exists.");
                        lock (_draftLock) { Directory.CreateDirectory(presets.Root); service.SaveProfile(_profile, presets.PathOf(name)); presets.SetActive(name); presets.KeepOpened(name); _presetHeld = false; }
                        _status = $"Preset {name} saved. Your changes are saved into it as you make them."; break;
                    }
                case "presetLoad":
                    {
                        var presets = Presets; var name = PresetStore.Clean(data.GetProperty("name").GetString());
                        if (!presets.Exists(name)) throw new InvalidDataException($"The preset {name} no longer exists.");
                        lock (_draftLock) { _profile = service.LoadProfile(presets.PathOf(name), keepDeveloper: _profile.DeveloperOptions); presets.SetActive(name); presets.KeepOpened(name); _presetHeld = false; Drafts.Save(_profile, _dcs, _options); }
                        Invalidate(); _status = $"Preset {name} loaded. Launch DCS applies it."; break;
                    }
                case "presetContents":
                    {
                        // Read-only: what every preset holds, for the comparison, and the active one as it was when opened.
                        var presets = Presets; var active = _presetHeld ? null : presets.Active; var developer = _profile.DeveloperOptions;
                        return Reply(id, await Task.Run(() =>
                        {
                            object? Content(string? path)
                            {
                                try { return path is not null && File.Exists(path) ? JsonData.ProfileNode(service.LoadProfile(path, keepDeveloper: developer)) : null; }
                                catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or JsonException or NotSupportedException or ArgumentException) { return null; }
                            }
                            return new { items = presets.List().Select(name => new { name, profile = Content(presets.PathOf(name)) }).ToArray(), opened = Content(active is null ? null : presets.OpenedPath(active)) };
                        }));
                    }
                case "presetRename":
                    {
                        var to = PresetStore.Clean(data.GetProperty("to").GetString());
                        lock (_draftLock) Presets.Rename(data.GetProperty("name").GetString() ?? "", to);
                        _status = $"Preset renamed to {to}."; break;
                    }
                case "presetDuplicate":
                    {
                        var to = PresetStore.Clean(data.GetProperty("to").GetString());
                        lock (_draftLock) Presets.Duplicate(data.GetProperty("name").GetString() ?? "", to);
                        _status = $"Preset {to} created as a copy."; break;
                    }
                case "presetDelete":
                    {
                        var name = PresetStore.Clean(data.GetProperty("name").GetString());
                        lock (_draftLock) Presets.Delete(name);
                        _status = $"Preset {name} deleted. Your settings on screen stay as they are."; break;
                    }
                case "save":
                    if (ProfileFile(save: true) is { } save) { service.SaveProfile(_profile, save); _status = "Settings exported."; } break;
                case "import":
                    if (ProfileFile(save: false) is { } import)
                    {
                        // Paths DCS loads code from are not taken from a file: the pilot selects them on this PC.
                        var left = new List<string>();
                        _profile = service.LoadProfile(import, keepDeveloper: _profile.DeveloperOptions, imported: true, log: AppLog.Info, current: _profile, left: left);
                        lock (_draftLock) Presets.SetActive(null); Invalidate();
                        _status = "Settings imported. Save them as a preset to keep them by name."
                            + (left.Count > 0 ? " Not taken from the file: " + string.Join(", ", left) + ". Select " + (left.Count == 1 ? "it" : "them") + " again on this PC." : "");
                    }
                    break;
                case "export":
                    EnsureInteractive(); var export = new SaveFileDialog { Filter = "Diagnostic report|*.json", FileName = "dcs-control-report.json" };
                    if (export.ShowDialog(owner) == true) { await Capture(hashFiles: true); _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
                        Diagnostics.WriteReport(export.FileName, JsonData.Serialize(new { schemaVersion = 1, version = ProductInfo.Version, inventory = CurrentInventory, profile = _profile, readiness = _readiness,
                            packages = PackageCatalog.All, originals = service.Originals.Status(), leftovers = Leftovers() }), service.StateRoot, Diagnostics.SavedGamesFromOptions(CurrentInventory.OptionsPath)); _status = "Fresh diagnostic and readiness report exported."; } break;
                case "importSboys":
                    EnsureInteractive(); var sboysImport = new OpenFileDialog { Title = "Import official Sboys 1.3.0 ZIP", Filter = "Official Sboys archive|*.zip" };
                    if (sboysImport.ShowDialog(owner) != true) break;
                    await PackageAcquisition.Acquire(PackageCatalog.Get("sboys"), Path.Combine(service.StateRoot, "cache"), sboysImport.FileName);
                    goto case "prepareSboys";
                case "prepareSboys":
                    var sboysPackage = PackageCatalog.Get("sboys");
                    var bundled = Path.Combine(service.PackageRoot, sboysPackage.ArchiveName);
                    var cached = Path.Combine(service.StateRoot, "cache", sboysPackage.ArchiveName);
                    if (offline && !File.Exists(bundled) && !File.Exists(cached)) throw new InvalidOperationException("Network downloads are disabled during offline verification.");
                    var archive = await PackageAcquisition.Acquire(sboysPackage, Path.Combine(service.StateRoot, "cache"), File.Exists(bundled) ? bundled : null);
                    _sboys = await Task.Run(() => {
                        var sboysCache = new ComponentCache(Path.Combine(service.StateRoot, "cache"));
                        // Each Prepare extracts a fresh copy; older ones not in use go after a week.
                        sboysCache.RemoveStaleStaging(TimeSpan.FromHours(1));
                        var folder = sboysCache.Import(sboysPackage, archive);
                        _sboysHashes = Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).ToDictionary(p => p, Hashing.FileSha256, StringComparer.OrdinalIgnoreCase);
                        return Directory.EnumerateFiles(folder, "custom-headset-gui.exe", SearchOption.AllDirectories).Single();
                    });
                    _report = "Verified Sboys configuration tool:\n" + _sboys; _status = "Sboys 1.3.0 is ready. Open the Sboys tool, choose About → Install driver, set up tracking, then press Check this PC."; break;
                case "openSboys":
                    EnsureInteractive(); if (_sboys is null || !File.Exists(_sboys)) throw new InvalidOperationException("Press Download / verify first.");
                    if (_sboysHashes is null || _sboysHashes.Any(f => !File.Exists(f.Key) || Hashing.FileSha256(f.Key) != f.Value))
                        throw new InvalidDataException("The Sboys files changed since they were verified. Press Download and verify again.");
                    using (var process = FlightPriority.App.Start(new ProcessStartInfo(_sboys) { UseShellExecute = true, WorkingDirectory = Path.GetDirectoryName(_sboys)! })) { } break;
                case "hrtfImport":
                {
                    // A personal SOFA file, converted once into the app's HRTF library (never kept itself). The file is
                    // picked here; a name already taken comes back as needName, and the page sends the new name (the file
                    // stays on this side). The offline verification gives a fixture path instead of the dialog.
                    var library = service.Hrtf;
                    string? sofa;
                    if (data.TryGetProperty("name", out var chosen) && chosen.ValueKind == JsonValueKind.String)
                    {
                        // The second step: the file picked before. A name the library would refuse asks again (the file is kept).
                        sofa = _pendingSofa;
                        var again = chosen.GetString()!.Trim();
                        if (sofa is not null && (!Binaural.IsValidHrtfName(again) || again.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase)))
                            return Reply(id, new { needName = true, invalid = HrtfLibrary.NameRule, suggested = library.FreeName(Binaural.NameFrom(again.Length > 0 ? again : Path.GetFileNameWithoutExtension(sofa))) });
                    }
                    else if (offline && data.TryGetProperty("fixture", out var fixturePath) && fixturePath.ValueKind == JsonValueKind.String) sofa = fixturePath.GetString();
                    else
                    {
                        EnsureInteractive();
                        var sofaDialog = new OpenFileDialog { Title = "Import your HRTF (SOFA file)", Filter = "SOFA HRTF|*.sofa" };
                        sofa = sofaDialog.ShowDialog(owner) == true ? sofaDialog.FileName : null;
                    }
                    if (sofa is null) return Reply(id, new { cancelled = true });
                    var wanted = chosen.ValueKind == JsonValueKind.String ? chosen.GetString()!.Trim() : Binaural.NameFrom(Path.GetFileNameWithoutExtension(sofa));
                    try
                    {
                        var set = await Task.Run(() => library.Import(sofa, wanted, _hrtfConverter));
                        _pendingSofa = null; Invalidate();
                        // Never the set's name: the pilot names it, often after a person, and app.log goes into diagnostic packages.
                        AppLog.Info("HRTF imported: a personal set (" + set.Directions + " directions, " + set.SampleRate + " Hz)");
                        return Reply(id, new { imported = set, hrtfSets = library.List(), message = $"Imported \"{set.Name}\": {set.Directions} directions, {set.SampleRate} Hz. It is now selected." });
                    }
                    catch (HrtfNameTakenException taken) { _pendingSofa = sofa; return Reply(id, new { needName = true, taken = taken.Name, suggested = taken.Suggested }); }
                    catch (Exception e) when (e is HrtfConversionException or InvalidDataException or InvalidOperationException or IOException or UnauthorizedAccessException)
                    { _pendingSofa = null; AppLog.Info("HRTF import refused: " + e.Message); return Reply(id, new { refused = e.Message, hrtfSets = library.List() }); }
                }
                case "hrtfDelete":
                {
                    var name = data.GetProperty("name").GetString() ?? throw new InvalidDataException("Name the set to remove.");
                    await Task.Run(() => service.Hrtf.Delete(name)); Invalidate();
                    return Reply(id, new { hrtfSets = service.Hrtf.List(), message = $"Removed \"{name}\". The next launch takes it out of DCS too." });
                }
                case "audioToggle":
                {
                    // The kill switch: toggle_audio.flag next to the running module (the same as the in-flight key).
                    var audioOptions = EngineOptionsPath() ?? throw new InvalidOperationException("Select DCS's options.lua first.");
                    return Reply(id, new { message = Binaural.ToggleNow(audioOptions, DcsRunning()) });
                }
                default: throw new InvalidDataException("Unknown interface command.");
            }
            // Off the UI thread (it hashes dxgi.dll, reads the applied record and probes the headset); the fields it reads
            // only change under the command lock, held until it returns. The keyboard layout is the UI thread's.
            var keys = NeuralHotkeys.DcsDefaultsForCurrentLayout();
            return Reply(id, await Task.Run(() => State(keys)));
        }
        // An error before the id was read (a request too large, for example) still answers the page's request, so it
        // never stays busy.
        catch (Exception e) { return JsonData.Serialize(new { id = id ?? RequestId(json), ok = false, error = e.Message }); }
        finally
        {
            if (wizardBefore is { } before) { (_profile, _dcs, _options, _inventory, _eyeResolution, _status) = before; Invalidate(); }
            _writing = null; _commands.Release();
        }
    }
    /// <summary>The request's id, for an error reply; null when the message has none.</summary>
    internal static string? RequestId(string json)
    {
        try { using var doc = JsonDocument.Parse(json); return doc.RootElement.TryGetProperty("id", out var id) && id.ValueKind == JsonValueKind.String ? id.GetString() : null; }
        catch (JsonException) { return null; }
    }
    /// <summary>The page draws the title-bar buttons; the offline verification host has no window.</summary>
    private object Window(string? op)
    {
        if (owner is not null)
            switch (op)
            {
                case "minimize": owner.WindowState = WindowState.Minimized; break;
                case "maximize": owner.WindowState = owner.WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized; break;
                // A running command (a saved runtime, a Sboys import, a diagnostic package) finishes first.
                case "close": if (_commands.CurrentCount == 0) _ = CloseWhenIdle(owner); else owner.Close(); break;
                default: throw new InvalidDataException("Unknown window command.");
            }
        return new { maximized = owner?.WindowState == WindowState.Maximized };
    }
    private async Task CloseWhenIdle(Window window)
    {
        await _commands.WaitAsync();
        _commands.Release();
        await window.Dispatcher.InvokeAsync(window.Close);
    }
    private InventorySnapshot CurrentInventory => _inventory with { DcsExecutable = _dcs, OptionsPath = _options };
    private void ReadDraft(JsonElement data)
    {
        _profile = JsonData.Deserialize<VrProfile>(data.GetProperty("profile").GetRawText());
        var dcs = Empty(data.GetProperty("dcs").GetString()); var options = Empty(data.GetProperty("options").GetString());
        // Another DCS.exe chosen while options.lua is still the one the scan found for the old one (a release and an open
        // beta): the next scan finds the new install's own Saved Games folder (dcs_variant.txt) instead of keeping the old.
        if (!string.Equals(dcs, _dcs, StringComparison.OrdinalIgnoreCase) && options is not null && string.Equals(options, _autoOptions, StringComparison.OrdinalIgnoreCase))
            options = null;
        _dcs = dcs; _options = options;
    }
    /// <summary>The options.lua the last scan found by itself (not one the pilot chose).</summary>
    private string? _autoOptions;
    private static string? Empty(string? value) => string.IsNullOrWhiteSpace(value) ? null : value.Trim();
    private void Invalidate() { _plan = null; _readiness = null; }
    // Unchanged: the profile's name, plus any launch note (CPU Boost declined at the administrator prompt, audit 2026-12-13).
    private string LaunchStatus(LaunchSync sync, string launched) => sync.Kind == LaunchSyncKind.Unchanged
        ? launched + " " + _profile.Name + "." + (sync.Notes is { Count: > 0 } notes ? " " + string.Join(" ", notes) : "") : sync.Message + " " + launched;
    private static string SyncReport(LaunchSync sync) => sync.Message + "\nProfile: " + sync.Journal.ProfileId
        + (sync.ReplacedProfileId is { } replaced && replaced != sync.Journal.ProfileId && !sync.Message.Contains(" over " + replaced, StringComparison.Ordinal) ? "\nWritten over: " + replaced : "");
    // The hidden WebView exercises both commands without opening a native dialog.
    // Its only file is inside the fixture. The page never supplies a path.
    private string? ProfileFile(bool save)
    {
        if (offline) return Path.Combine(service.StateRoot, "offline-profile.json");
        FileDialog dialog = save ? new SaveFileDialog { FileName = "dcs-control-profile.json" } : new OpenFileDialog();
        dialog.Filter = "DCS Control profile|*.json";
        return dialog.ShowDialog(owner) == true ? dialog.FileName : null;
    }

    private void EnsureInteractive() { if (offline) throw new InvalidOperationException("Interactive commands are disabled during offline verification."); }
    /// <summary>Runs a step that writes game files (Launch, Apply). Only when Windows actually refuses a write (a
    /// protected folder: DCS under Program Files) is it asked for the permission, once, and the step runs again; a
    /// launch that writes nothing never asks.</summary>
    private async Task<T> WithWriteAccess<T>(Func<T> step, Func<IReadOnlyList<string>> folders)
    {
        try { return await Task.Run(step); }
        catch (Exception e) when (!offline && (e is UnauthorizedAccessException || e.InnerException is UnauthorizedAccessException))
        {
            if (!await EnsureWritable(folders(), askedByPilot: false)) throw;
            return await Task.Run(step);
        }
    }

    /// <summary>Folders whose permission change was declined or did not help in this session: not asked again.</summary>
    private readonly HashSet<string> _grantRefused = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>
    /// Makes <paramref name="folders"/> writable: one Windows prompt for the folders whose permissions keep this account
    /// out (local NTFS only). A folder blocked by something else (antivirus, Controlled folder access, a read-only or
    /// network drive) is never "fixed" with a prompt that cannot help: the pilot reads what blocks it instead. Returns
    /// whether permissions were changed.
    /// </summary>
    private async Task<bool> EnsureWritable(IReadOnlyList<string> folders, bool askedByPilot, bool throwWhenBlocked = true)
    {
        var blocked = await Task.Run(() => { LaunchSafety.ForgetWriteProbes(); return LaunchSafety.UnwritableFolders(folders); });
        if (blocked.Count == 0) return false;
        var grantable = await Task.Run(() => blocked.Where(f => LaunchSafety.PermissionsDenyWrite(f) && LaunchSafety.CanGrant(f) && (askedByPilot || !_grantRefused.Contains(f))).ToList());
        string Advice(IReadOnlyList<string> list) => string.Join(" ", list.Select(f => f + ": " + LaunchSafety.WriteAdvice(f)).Distinct());
        if (grantable.Count == 0)
        {
            if (!throwWhenBlocked) return false;
            throw new InvalidOperationException("DCS Control cannot write to " + string.Join("; ", blocked) + ". " + Advice(blocked));
        }
        _status = "Asking Windows for permission to write to " + string.Join(" and ", grantable) + "…";
        if (!await Task.Run(() => LaunchSafety.GrantWriteAccess(grantable)))
        {
            _grantRefused.UnionWith(grantable);
            if (!throwWhenBlocked) return false;
            throw new InvalidOperationException("DCS Control cannot write to " + string.Join("; ", grantable) + " and the Windows prompt was declined. " + LaunchSafety.WriteAccessAdvice);
        }
        if (await Task.Run(() => LaunchSafety.UnwritableFolders(folders)) is { Count: > 0 } still)
        {
            _grantRefused.UnionWith(still);
            if (!throwWhenBlocked) return true;
            throw new InvalidOperationException("DCS Control still cannot write to " + string.Join("; ", still) + ". " + Advice(still));
        }
        return true;
    }
    /// <param name="hashFiles">With the hashes of DCS.exe and its bin DLLs (the diagnostic package, the text report). Without,
    /// they are read only once the PC page's file list was opened (inventoryHashes): hundreds of MB at every start otherwise.</param>
    private async Task Capture(bool hashFiles = false)
    {
        var hash = hashFiles || _fileHashes;
        _inventory = await Task.Run(() =>
        {
            var scanned = capture is null ? new WindowsInventory().Capture(_dcs, _options, hashFiles: false) : capture(_dcs, _options);
            return hash ? WindowsInventory.WithFileHashes(scanned) : scanned;
        });
        if (_options is null && _inventory.OptionsPath is { } found) { _options = found; _autoOptions = found; }
        _dcs ??= _inventory.DcsExecutable;
        await RefreshEyeResolution();
        RefreshVram();
    }
    /// <summary>The census shown now: the offline host's stand-in as of its last scan, or the last one that landed.</summary>
    private VramCensus? _vram => offline ? _offlineVramShown : _vramCache.Census;
    private string? _vramLine => VramCensusReader.Line(_vram);
    private VramCensus? _offlineVramShown;
    private readonly VramCensusCache _vramCache = new(() =>
    {
        try { return VramCensusReader.Provider(); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or IOException or UnauthorizedAccessException) { AppLog.Info("Video memory census: " + Diagnostics.ErrorKind(e)); return null; }
    }, failed: e => AppLog.Info("Video memory census: " + Diagnostics.ErrorKind(e)));
    /// <summary>The offline verification's stand-in census (its smoke test picks it); the host never reads this PC's processes.</summary>
    private VramCensus? _offlineVram;
    /// <summary>Who holds video memory, read at every scan while DCS is closed (start, Rescan, before each launch): the
    /// Home's one line when programs that can be closed hold 1.5 GB or more (<see cref="VramCensusReader.Line"/>). Read only, off
    /// the UI thread; a census that fails leaves no line. The scan does not wait for it (<see cref="VramCensusCache"/>): the
    /// line reaches the page with the next DCS status poll once it lands.</summary>
    private void RefreshVram()
    {
        if (DcsRunning()) { _vramCache.Clear(); _offlineVramShown = null; return; }
        if (offline) _offlineVramShown = _offlineVram;
        else _ = _vramCache.Refresh();
    }
    /// <summary>The offline smoke test's census: the audit's idle PC (a browser, dwm, Discord, the headset software; 0.8 GB uncharged).
    /// 3.0 GB is held outside DCS, 1.6 GB of it by programs that can be closed (msedge, Discord, Spotify): over the line's
    /// 1.5 GB threshold, which counts only those (dwm's 0.8 and pi_server's 0.6 GB never do).</summary>
    private static VramCensus OfflineVramDemo()
    {
        const long MiB = 1024L * 1024;
        BoostProcessFact P(int pid, string name, int session = 1) => new(pid, name, 1, true, session);
        var snapshot = new BoostSnapshot([P(10, "msedge.exe"), P(11, "msedge.exe"), P(20, "dwm.exe"), P(30, "Discord.exe"), P(40, "pi_server.exe", 0), P(60, "Spotify.exe")], null, 1);
        return VramCensusReader.Build(snapshot, 3883 * MiB, new Dictionary<int, long> { [10] = 700 * MiB, [11] = 222 * MiB, [30] = 512 * MiB, [60] = 205 * MiB },
            new HashSet<int> { 20, 40 }, new Dictionary<int, long> { [20] = 820 * MiB, [40] = 600 * MiB }, -1);
    }
    private (int Width, int Height)? _eyeResolution;
    /// <summary>The per-eye resolution from dcs.log, read off the UI thread (head of the file only, cached by length
    /// and time) whenever the inventory or Pimax Play's values are read again; replies reuse the last value.</summary>
    private async Task RefreshEyeResolution()
    {
        var log = DcsLogPath(_options ?? _inventory.OptionsPath);
        _eyeResolution = await Task.Run(() => PimaxFovea.ReadEyeResolution(log));
    }
    private (DateTime At, ActiveRouteState Value)? _activeRoute;
    /// <summary>Which route currently drives the headset, refreshed at most every five seconds.</summary>
    private ActiveRouteState ActiveRoute()
    {
        // The offline verification host chooses what is "running" (Readiness.ActiveRouteProvider); it never probes this PC.
        if (offline) return Readiness.ActiveRouteProvider();
        if (_activeRoute is { } cached && DateTime.UtcNow - cached.At < TimeSpan.FromSeconds(5)) return cached.Value;
        var value = SetupDetection.DetectActiveRoute(); _activeRoute = (DateTime.UtcNow, value); return value;
    }
    /// <summary>The draft's checks as the page lists them: validation, the running headset route, the Pimax focus
    /// values and the DCS launcher.</summary>
    /// <summary>DCS Control's files in the DCS shown that the record of originals does not list (see
    /// ControlService.LeftoverFiles); empty when they cannot be read.</summary>
    private IReadOnlyList<LeftoverFile> Leftovers()
    {
        try { return service.LeftoverFiles(CurrentInventory.DcsExecutable, CurrentInventory.OptionsPath); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { return []; }
    }
    /// <param name="leftovers">Already read for the same refresh (<see cref="State"/>); read now when null.</param>
    private List<ValidationIssue> Issues(ActiveRouteState? route = null, IReadOnlyList<LeftoverFile>? leftovers = null)
    {
        var activeRoute = route ?? ActiveRoute();
        // DCS running is read now: the scan's flag would keep "Close DCS" listed after DCS exits.
        var issues = ProfileValidation.Validate(service.ResolveNeuralRuntime(_profile), CurrentInventory with { DcsRunning = DcsRunning() }).ToList();
        if (!_profile.Desktop && activeRoute.Route is { } running && running != _profile.Runtime)
            issues.Insert(0, new("route-mismatch", IssueSeverity.Warning, activeRoute.Summary + " This profile uses " + HeadsetRoute.Describe(_profile.Runtime) + ". Change the headset in the top bar or use Read settings from this PC before applying."));
        if (FoveaFact(_profile) is { } fact) issues.Add(fact);
        // The record of originals cannot be read: Launch and Apply refuse until Back to stock DCS starts a new one.
        if (service.Originals.Status() is { State: "damaged", Problem: { } damaged })
            issues.Insert(0, new("originals-damaged", IssueSeverity.Error, damaged.StartsWith(OriginalsStore.NewerMessage, StringComparison.Ordinal) ? OriginalsStore.NewerMessage : OriginalsStore.DamagedMessage));
        if ((leftovers ?? Leftovers()) is { Count: > 0 } found)
            issues.Insert(0, new("leftovers", IssueSeverity.Warning, $"DCS Control's files are in DCS without a record of what was there before ({string.Join(", ", found.Take(3).Select(l => Path.GetFileName(l.Path)))}{(found.Count > 3 ? $" and {found.Count - 3} more" : "")}), for example after Windows was reinstalled. They stay active even when DCS starts from Steam. Back to stock DCS removes them."));
        // A helper ended mid-flight (Task Manager, a crash) left the desktop Tobii services stopped; starting them needs
        // administrator rights, so the pilot is asked.
        if (!offline && BoostRuntime.TobiiLeftPaused(service.StateRoot))
            issues.Insert(0, new("tobii-paused", IssueSeverity.Warning, "The desktop Tobii eye tracker is still stopped from an earlier flight. Press Start Tobii (one Windows prompt), or restart the \"Tobii Service\" service."));
        var launcherBlocked = LaunchSafety.LauncherRestartBlocked;
        if (_profile.KeepDcsLauncher && launcherBlocked) issues.Insert(0, new("dcs-launcher", IssueSeverity.Error, LaunchSafety.LauncherBlockedMessage));
        else if (_profile.KeepDcsLauncher && LaunchSafety.LauncherRestartUnknown) issues.Insert(0, new("dcs-launcher", IssueSeverity.Warning, LaunchSafety.LauncherUnknownMessage));
        return issues;
    }
    private object State(IReadOnlySet<string> dcsDefaultKeys)
    {
        var originals = service.Originals.Status();
        // DCS Control's files the record does not list (the record was lost): listed and removed like the others.
        var leftovers = Leftovers();
        var applied = originals.State == "applied" ? service.ReadAppliedProfile() : null;
        var activeRoute = ActiveRoute();
        var issues = Issues(activeRoute, leftovers);
        var launcherBlocked = LaunchSafety.LauncherRestartBlocked;
        // DCS started or closed since the last scan or Check this PC: its row and the "DCS is closed" check follow now.
        var dcsNow = DcsRunning();
        var readiness = _readiness is { } r && r.Checks.Any(c => c.Id == "closed" && (c.State == CheckState.Error) != dcsNow)
            ? r with { Checks = [.. r.Checks.Where(c => c.Id != "closed")] } : _readiness;
        var paced = HeadsetRefresh.Resolve(_profile); var ownCap = service.WithOwnFrameCap(CurrentInventory);
        // Profiles go to the page with every setting (JsonData.ProfileNode): the file leaves out those at their default.
        return new { version = ProductInfo.Version, profile = JsonData.ProfileNode(_profile), presets = PresetsView(), dcs = _dcs, options = _options, inventory = CurrentInventory with { DcsRunning = dcsNow }, pimax = PimaxView(),
            activeRoute = new { route = activeRoute.Route?.ToString(), summary = activeRoute.Summary },
            issues, cadence = Enum.IsDefined(_profile.FpsLimit) ? FramePacing.Describe(paced, service.PacingInventory(paced, CurrentInventory)) : null, ownFrameLimit = FramePacing.PositiveNumber(ownCap.DcsSettings.GetValueOrDefault("graphics.maxFPS")), headsetRefresh = HeadsetRefresh.Detect(_profile.Runtime), foreignDxgi = service.ForeignDxgi(_profile, CurrentInventory), dcsCustomIpd = CurrentInventory.DcsSettings.GetValueOrDefault("VR.custom_IPD_enable") == "true" ? CurrentInventory.DcsSettings.GetValueOrDefault("VR.custom_IPD")?.Trim('"') : null, gpu = new { nvidiaRtx = GpuInfo.Unknown || GpuInfo.HasNvidiaRtx, names = GpuInfo.Names, vramGb = GpuInfo.DcsAdapter?.MemoryBytes is { } vramBytes ? VramAdvice.Gb(vramBytes) : (int?)null, lowVram = VramAdvice.IsLow(GpuInfo.DcsAdapter?.MemoryBytes), amdOnly = EngineOptimizations.AmdOnly(GpuInfo.Adapters()), autoEmulatedLists = EngineOptimizations.EmulatedListsAutoOn(), amdCpu = CpuInfo.IsAmd() }, status = _status, report = _report,
            plan = _plan is null ? null : new { foveaStamp = _previewFoveaStamp, files = _plan.Files.Select(f => new { f.Path, f.Purpose, bytes = f.Source.Length, replaces = f.ExpectedSha256 is not null, f.LuaChanges }), environment = _plan.LaunchEnvironment },
            // Recovery: one record of original files, restored with one action.
            originals = new { count = originals.Count + leftovers.Count, files = originals.Files.Concat(leftovers.Select(l => new OriginalItem(l.Path, l.RenameTo is null ? "remove" : "restore", false, l.Detail + "; not in the record of originals"))).ToArray(), state = originals.State, problem = originals.Problem, lastAction = originals.LastAction, lastActionAt = originals.LastActionAt, folder = originals.Folder },
            launchReady = applied is not null, appliedProfile = applied?.Journal.ProfileId, appliedName = applied?.Profile?.Name ?? applied?.Journal.ProfileId,
            // The applied profile.json content, so the page labels a draft "Applied" only when it matches it.
            appliedDraft = applied?.Profile is { } appliedProfile ? JsonData.ProfileNode(appliedProfile) : null, appliedDcs = applied?.Executable, appliedOptions = applied?.OptionsPath, foveaChanged = FoveaChanged(applied), updateNotInstalled = service.UpdateNotInstalled(applied, CurrentInventory with { DcsRunning = dcsNow }), dcsRunning = dcsNow, launchNotice = LaunchNoticeNow(dcsNow), dcsStuck = DcsStuckLast(dcsNow), dcsStuckIds = DcsStuckIds(DcsStuckLast(dcsNow)), vramLine = dcsNow ? null : _vramLine,
            // The settings Live mode writes while DCS runs (LiveSettings): the page tags them.
            liveFields = LiveSettings.AvailableFields(applied?.Profile, applied?.Journal),
            savedRuntime = SavedRuntimeView(), retainedRuntime = RetainedRuntime(), sboysReady = _sboys is not null, launcherBlocked, launcherUnknown = LaunchSafety.LauncherRestartUnknown, dcsDefaultKeys, readiness,
            // 3D headphone audio: the pilot's own HRTF sets (the generic one is always there), and whether this build has
            // the pupil shift layer that publishes the head pose.
            // The SOFA converter (DcsVr.Cli hrtf-convert, out of process) ships with every build: nothing is probed here.
            ownQuadViews = OwnQuadViewsView(_profile), addOns = OtherLayers.AddOns(_profile, CurrentInventory), engine = EngineView(_profile), appliedEngine = applied?.Profile is { } appliedFacts ? EngineView(appliedFacts) : null, appliedEngineRuns = applied?.Profile.EngineRuns, hrtfSets = service.Hrtf.List(), headPoseLayer = File.Exists(Path.Combine(service.DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll")) };
    }
    /// <summary>The Quad Views summary's facts (GitHub #65): off = Launch DCS turns off the pilot's own Quad Views for DCS
    /// (the planner's rule), installed = one is registered and on in Windows.</summary>
    private object OwnQuadViewsView(VrProfile draft) { var (off, installed) = service.OwnQuadViews(draft, CurrentInventory); return new { off, installed, turbo = OwnQuadTurbo.TurnsOwnQuadViewsOff(draft, CurrentInventory), vectorXr = VectorXr.RunsQuadViews(draft, CurrentInventory) }; }
    /// <summary>The Engine page's facts from the profile's own rule (GitHub #34), so the page keeps no second list of parts:
    /// runs = Engine Optimizations run in DCS (<see cref="VrProfile.EngineRuns"/>), nothingToRun = on with no part on,
    /// moduleUsed = Launch DCS installs the module (the planner's condition).</summary>
    private object EngineView(VrProfile draft) { var f = ControlService.EngineFacts(draft, service.DistributionRoot); return new { runs = f.Runs, nothingToRun = f.NothingToRun, moduleUsed = f.ModuleUsed }; }
    /// <summary>The app's saved DLSS 5 runtime copy, shown on the DLSS 5 page; null when there is none (or it was forgotten).</summary>
    private object? SavedRuntimeView() => service.SavedRuntime.Current() is { } s
        ? new { path = s.Path, version = s.Version, sha256 = s.Sha256, originalPath = s.OriginalPath, originalExists = File.Exists(s.OriginalPath), savedAt = s.SavedAt, modified = s.Modified, note = GpuInfo.RuntimeNote(s.Modified) } : null;
    /// <summary>A forgotten copy kept because the applied profile was installed from it.</summary>
    private string? RetainedRuntime() => service.SavedRuntime.Read() is { Forgotten: true } s ? s.Path : null;
    private static string Reply(string? id, object data) => JsonData.Serialize(new { id, ok = true, data });
    /// <summary>Pimax Play's Quad View page as Pimax Play shows it, with the bundled Quad Views values it converts to.</summary>
    private object PimaxView()
    {
        if (PimaxFovea.Read() is not { } s) return new { found = false, path = PimaxFovea.SettingsPath, explanation = PimaxFovea.Explanation };
        // The per-eye resolution the headset runtime recommended in DCS's last session, for the focus size in pixels.
        var eye = _eyeResolution;
        var c = s.Converted;
        return new { found = true, path = s.Path, modified = s.Modified, mode = s.Play.Mode, controls = s.Play.Controls, bundledControls = s.Play.ControlsFor(bundled: true), @short = s.Short, mismatch = s.Mismatch,
            preset = s.Preset, presetName = s.PresetName, level = s.Level, quadViewsOff = s.QuadViewsOff, nativeOffWarning = s.QuadViewsOff ? PimaxFovea.NativeOffWarning : null, presetNote = s.Preset ? PimaxFovea.PresetNote(s) : null,
            capNote = PimaxFovea.CapNote(s), leftEye = s.LeftEye, rightEye = s.RightEye, fromQuickSliders = s.FromQuickSliders, gazeScale = s.GazeResolutionScale,
            peripheryScale = s.PeripheryResolutionScale, transitionMode = s.Play.TransitionMode, converted = c, stamp = s.Stamp, summary = PimaxFovea.Summary(s),
            notes = PimaxFovea.Notes(s).Skip(1), explanation = PimaxFovea.Explanation, sameLabelNote = PimaxFovea.SameLabelNote,
            eyeResolution = eye is { } e ? new { width = e.Width, height = e.Height,
                focusWidth = PimaxPlayUnits.FocusPixels(e.Width, c.Width, c.FocusScale), focusHeight = PimaxPlayUnits.FocusPixels(e.Height, c.Height, c.FocusScale),
                pimaxFocusWidth = PimaxPlayUnits.FocusPixels(e.Width, c.RequestedWidth, PimaxPlayUnits.FocusDensity(s.GazeResolutionScale)), pimaxFocusHeight = PimaxPlayUnits.FocusPixels(e.Height, c.RequestedHeight, PimaxPlayUnits.FocusDensity(s.GazeResolutionScale)) } : null };
    }
    /// <summary>The Pimax Play fact for checks and readiness, in Pimax Play's own units.</summary>
    private static ValidationIssue? FoveaFact(VrProfile profile)
    {
        if (PimaxFovea.UsesPimaxPlay(profile))
        {
            var resolved = PimaxFovea.Resolve(profile);
            // Quad View Off in Pimax: a plain note (bundled Quad Views renders the profile's own focus either way).
            if (resolved.Pimax is { Preset: true } preset) return new("pimax-fovea", preset.QuadViewsOff || preset.Measured is not null ? IssueSeverity.Info : IssueSeverity.Warning, PimaxFovea.PresetNote(preset));
            return resolved.Pimax is { } pimax ? new("pimax-fovea", pimax.Mismatch is null ? IssueSeverity.Info : IssueSeverity.Warning, PimaxFovea.Summary(pimax, bundled: true) + " Bundled Quad Views renders the same focus size."
                    + (PimaxFovea.CapNote(pimax) is { } cap ? " " + cap : "") + (pimax.Mismatch is { } m ? " " + m : ""))
                : new("pimax-fovea", IssueSeverity.Warning, resolved.Notes[0]);
        }
        if (profile.QuadViews == QuadProvider.PimaxNative && PimaxFovea.Read() is { } native)
            return native.QuadViewsOff ? new("pimax-fovea", IssueSeverity.Warning, PimaxFovea.NativeOffWarning) : new("pimax-fovea", native.Mismatch is null ? IssueSeverity.Info : IssueSeverity.Warning, "Pimax native Quad Views applies Pimax Play's settings itself. " + PimaxFovea.Summary(native) + (native.Mismatch is { } m2 ? " " + m2 : ""));
        return null;
    }
    /// <summary>The options.lua the engine optimizations belong to: the applied profile's when one is applied (its files
    /// are what DCS runs with), otherwise the selected or detected one.</summary>
    private string? EngineOptionsPath() => service.ReadAppliedProfile()?.OptionsPath ?? _options ?? _inventory.OptionsPath;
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
        return Diagnostics.ConfiguredVsRan(applied?.Profile, flight, engine, pupil, quad, launch, olderInstall);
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
