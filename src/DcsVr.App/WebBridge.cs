using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using DcsVr.Core;

namespace DcsVr.App;

/// <summary>One serialized command channel. Web content never owns an approved deployment plan. This file: what the bridge
/// keeps, <see cref="Handle"/> and the command switch; the other parts of the class are WebBridge.&lt;Part&gt;.cs.</summary>
internal sealed partial class WebBridge(ControlService service, Window? owner = null,
    Func<string?, string?, InventorySnapshot>? capture = null, bool offline = false, Func<string?, string?, FlightSources>? flightSources = null,
    Updates? updates = null, string? releaseNotesPath = null, string? setupTemp = null, IHrtfConverter? hrtfConverter = null, string? linksPath = null, Notices? notices = null,
    Func<string, int, Task>? openManual = null)
{
    // Every field with an initialiser stays here, static ones too: they run in the order of this text (_start undoes a going
    // back that did not happen, _stuck starts a timer), and across the files of a partial class no order is promised.
    private readonly SemaphoreSlim _commands = new(1);
    private InventorySnapshot _inventory = new();
    private VrProfile _profile = new();
    private readonly Lock _draftLock = new();
    private readonly Lock _flightLock = new();
    private readonly Updates _updates = updates ?? new Updates(service.StateRoot);
    private readonly Lock _updateLock = new();
    /// <summary>How long the started setup must stay running before the app closes for it (<see cref="Updates.StartSetup"/>).</summary>
    private static readonly TimeSpan SetupWait = TimeSpan.FromSeconds(1.5);
    /// <summary>Go back: one step, to the version this installation replaced. Created at start, where a going back that
    /// did not happen is undone and presets set aside return, before the draft is read.</summary>
    private readonly (Rollback Rollback, IReadOnlyDictionary<string, IReadOnlyCollection<string>> ReturnedDone) _start = StartRollback(service, offline);
    private readonly Notices _notices = notices ?? new Notices(service.StateRoot, log: AppLog.Info);
    /// <summary>The notices last shown, by id: Open link opens only a link of one of them, never an address from the page.</summary>
    private IReadOnlyDictionary<string, Notice> _shownNotices = new Dictionary<string, Notice>();
    /// <summary>Counts how long DCS has looked stuck on its own timer, so a minimised window does not start the count
    /// again. The offline verification host has no DCS: its smoke test says what is stuck.</summary>
    private readonly DcsStuckWatch? _stuck = offline ? null : new DcsStuckWatch();
    private IReadOnlyList<DcsInstance> _offlineInstances = OfflineDcs;
    // Real-size start ticks (about 6.4e17, past the 53 bits a JavaScript number keeps): this one and the restarted one
    // are one and the same JavaScript number, so the smoke passes only while the ticks cross the page exactly.
    private static readonly IReadOnlyList<DcsInstance> OfflineDcs = [new(4242, 639012345678901234)];
    private readonly Lock _boostCacheLock = new();
    /// <summary>Keeps the running programs and video memory read before DCS started: while DCS runs they are not read again.</summary>
    private readonly BoostPlanReader _boostReader = new();
    private readonly IHrtfConverter _hrtfConverter = hrtfConverter ?? new CliHrtfConverter();
    /// <summary>The offline verification shows these devices, never the build machine's, and presses their buttons itself.</summary>
    private static readonly DcsVr.Core.Bindings.InputDevice[] OfflineDevices =
        [new("{0A0A0A0A-0000-0000-0000-000000000001}", "Demo Stick", 40, 1), new("{0A0A0A0A-0000-0000-0000-000000000002}", "Demo Throttle", 64, 0)];
    private readonly DcsVr.Core.Bindings.BindingRecorder _recorder = new(offline ? OfflineDevices : null);
    private string _status = "Ready. Launch DCS applies these settings, then starts DCS.";
    private string _report = "Files Launch DCS writes lists what Launch DCS will write.";
    /// <summary>Folders whose permission change was declined or did not help in this session: not asked again.</summary>
    private readonly HashSet<string> _grantRefused = new(StringComparer.OrdinalIgnoreCase);
    private readonly DcsSettingsRefresh _dcsSettings = new();
    private readonly VramCensusCache _vramCache = new(() =>
    {
        try { return VramCensusReader.Provider(); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or IOException or UnauthorizedAccessException) { AppLog.Info("Video memory census: " + Diagnostics.ErrorKind(e)); return null; }
    }, failed: e => AppLog.Info("Video memory census: " + Diagnostics.ErrorKind(e)));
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
    private bool _shownApplied;
    /// <summary>The PC page's file list was opened: later scans hash its files too.</summary>
    private bool _fileHashes;
    private string? _previewFoveaStamp;
    /// <summary>A SOFA file picked whose name was taken: the page sends another name for it (the path stays here).</summary>
    private string? _pendingSofa;
    private string? _dcs, _options, _sboys;
    private ApplyPlan? _plan;
    private ReadinessReport? _readiness;
    private Dictionary<string, string>? _sboysHashes;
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
            if (await DcsStatusRequest(json) is { } dcsStatus) return dcsStatus;
            if (WindowRequest(json) is { } window) return window;
        }
        catch (Exception e) { AppLog.Error("Request", e); return JsonData.Serialize(new { id = RequestId(json), ok = false, error = e.Message }); }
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
            if (await RunCommand(action, id, data, wizardBefore is not null) is { } reply) return reply;
            // Off the UI thread (it hashes dxgi.dll, reads the applied record and probes the headset); the fields it reads
            // only change under the command lock, held until it returns. The keyboard layout is the UI thread's.
            var keys = NeuralHotkeys.DcsDefaultsForCurrentLayout();
            var keyNames = NeuralHotkeys.LayoutNames();
            return Reply(id, await Task.Run(() => State(keys, keyNames)));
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
    /// <summary>One command, under the command lock: its own reply, or null when the answer is the whole state.</summary>
    /// <param name="guidedSetup">The guided setup checks its candidate (see <see cref="Handle"/>).</param>
    private async Task<string?> RunCommand(string? action, string? id, JsonElement data, bool guidedSetup)
    {
        switch (action)
        {
            case "ready":
                if (!_shownApplied) { _shownApplied = true; ShowAppliedProfile(); }
                await Capture(); break;
            case "engineFacts":
                // Another profile's Engine facts (the guided setup's preview): the same rule as the draft's, nothing kept.
                try { return Reply(id, EngineView(JsonData.Deserialize<VrProfile>(data.GetProperty("profile").GetRawText()))); }
                catch (Exception e) when (e is JsonException or InvalidDataException or KeyNotFoundException or InvalidOperationException) { return Reply(id, new { }); }
            case "changed": return await Changed(id, data);
            case "detect": return await Detect(id);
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
            case "checkReadiness": return await CheckReadiness(id, guidedSetup);
            case "openGuide": OpenGuide(data); break;
            case "preview": await Preview(); break;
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
            case "restore": await Restore(); break;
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
            case "diagnosticPackage": await SaveDiagnosticPackage(); break;
            case "pupilOpenLog":
                EnsureInteractive();
                var pupilLog = (await Task.Run(service.ReadAppliedProfile)) is { } applied && applied.Profile.ForLaunch().UsesPerceptionLayer
                    ? PupilShiftStatus.LogFile(applied.PupilShiftFolder) : null;
                if (pupilLog is null || !File.Exists(pupilLog)) throw new InvalidOperationException("No log yet: the layer writes it when DCS starts VR.");
                using (var process = FlightPriority.App.Start(new ProcessStartInfo(pupilLog) { UseShellExecute = true })) { } break;
            case "engineSuite":
                EnsureInteractive();
                var suiteOptions = EngineOptionsPath() ?? throw new InvalidOperationException("Select DCS's options.lua first.");
                // Installed for Depth boost alone, or with no part on, the module runs no test suite: the flag would wait for a
                // later flight.
                if (EngineOptimizations.SuiteRefusal(service.ReadAppliedProfile()?.Profile) is { } suiteRefused) throw new InvalidOperationException(suiteRefused);
                return Reply(id, new { message = EngineOptimizations.StartSuite(suiteOptions, DcsRunning()) });
            case "engineClearShaderCache": return await ClearShaderCache(id);
            case "engineOpen": OpenEngineFile(data); break;
            case "resumeTobii": await ResumeTobii(); break;
            case "openBackups":
                EnsureInteractive(); Directory.CreateDirectory(service.Originals.Directory);
                using (var process = FlightPriority.App.Start(new ProcessStartInfo("explorer.exe") { ArgumentList = { service.Originals.Directory }, UseShellExecute = false })) { } break;
            case "launch": await Launch(in2D: false); break;
            case "launch2d": await Launch(in2D: true); break;
            case "launchCheck":
                var start = await Task.Run(() => service.PrepareLaunchApplied()); _report = "Launch contract verified: " + start.FileName; break;
            case "resetNeural": _profile = RenoSettings.ResetAdvanced(_profile); Invalidate(); _status = "Advanced DLSS 5 image controls reset to their defaults."; break;
            case "browse": return Browse(id, data);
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
            case "endDcs": await EndDcs(data); break;
            case "presetSave": SavePreset(data); break;
            case "presetLoad": LoadPreset(data); break;
            case "presetContents": return await PresetContents(id);
            case "presetRename": RenamePreset(data); break;
            case "presetDuplicate": DuplicatePreset(data); break;
            case "presetDelete": DeletePreset(data); break;
            case "save":
                if (ProfileFile(save: true) is { } save) { service.SaveProfile(_profile, save); _status = "Settings exported."; } break;
            case "import": ImportProfile(); break;
            case "export": await ExportReport(); break;
            case "importSboys": await ImportSboys(); break;
            case "prepareSboys": await PrepareSboys(); break;
            case "openSboys":
                EnsureInteractive(); if (_sboys is null || !File.Exists(_sboys)) throw new InvalidOperationException("Press Download / verify first.");
                if (_sboysHashes is null || _sboysHashes.Any(f => !File.Exists(f.Key) || Hashing.FileSha256(f.Key) != f.Value))
                    throw new InvalidDataException("The Sboys files changed since they were verified. Press Download and verify again.");
                using (var process = FlightPriority.App.Start(new ProcessStartInfo(_sboys) { UseShellExecute = true, WorkingDirectory = Path.GetDirectoryName(_sboys)! })) { } break;
            case "hrtfImport": return await ImportHrtf(id, data);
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
        return null;
    }
    /// <summary>The request's id, for an error reply; null when the message has none.</summary>
    internal static string? RequestId(string json)
    {
        try { using var doc = JsonDocument.Parse(json); return doc.RootElement.TryGetProperty("id", out var id) && id.ValueKind == JsonValueKind.String ? id.GetString() : null; }
        catch (JsonException) { return null; }
    }
    /// <summary>Title-bar buttons answer at once, not after a running command; the window refuses to close while files are written.</summary>
    private string? WindowRequest(string json)
    {
        if (json.Length >= 512 || !json.Contains("\"window\"", StringComparison.Ordinal)) return null;
        string? id = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "window") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            return Reply(id, Window(doc.RootElement.GetProperty("data").GetProperty("op").GetString()));
        }
        catch (Exception e) { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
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
    private void EnsureInteractive() { if (offline) throw new InvalidOperationException("Interactive commands are disabled during offline verification."); }
    private static string Reply(string? id, object data) => JsonData.Serialize(new { id, ok = true, data });
}
