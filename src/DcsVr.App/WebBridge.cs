using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

/// <summary>One serialized command channel. Web content never owns an approved deployment plan. This file: what the bridge
/// keeps, <see cref="Handle"/> and the commands; the other parts of the class are WebBridge.&lt;Part&gt;.cs.</summary>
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
                    // DCS's own settings too: the pilot can change them while DCS runs (GitHub #87).
                    await RereadDcsSettings();
                    // The census's line too, which lands after the scan that started it.
                    return Reply(statusId, new { dcsRunning = runningNow, dcsStuck = stuckFor, dcsStuckIds = DcsStuckIds(stuckFor), vramLine = runningNow ? null : _vramLine, launchNotice = LaunchNoticeNow(runningNow), dcsSettings = capture is null ? _inventory.DcsSettings : null });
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
                    var draftNow = _profile; await RereadDcsSettings();
                    var (issues, foreignDxgi, headsetRefresh, ownQuadViews, addOns) = await Task.Run(() => (Issues(), service.ForeignDxgi(draftNow, CurrentInventory), HeadsetRefresh.Detect(draftNow.Runtime), OwnQuadViewsView(draftNow), OtherLayers.AddOns(draftNow, CurrentInventory)));
                    return Reply(id, new { invalidated = true, issues, foreignDxgi, headsetRefresh, ownQuadViews, addOns, engine = EngineView(draftNow), dcsSettings = _inventory.DcsSettings });
                case "detect":
                    EnsureInteractive();
                    // Proposes a profile from the running headset route and existing tool settings. Nothing is applied
                    // until the user accepts it and previews.
                    await Capture();
                    var detection = await Task.Run(() => SetupDetection.Detect(_profile, CurrentInventory, new DetectionSources { SavedRuntimes = service.SavedRuntime }));
                    _activeRoute = (DateTime.UtcNow, detection.Active);
                    var detectedRefresh = await Task.Run(() => HeadsetRefresh.Detect(detection.Profile.Runtime));
                    return Reply(id, new { profile = JsonData.ProfileNode(detection.Profile), detected = detection.Detected, notes = detection.Notes, active = detection.Active.Summary,
                        activeRoute = new { route = detection.Active.Id, summary = detection.Active.Summary }, headsetRefresh = detectedRefresh });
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
                        "sboys" => "https://github.com/sboys3/CustomHeadsetOpenVR/releases/tag/" + PackageCatalog.Get("sboys").Version,
                        "gaze" => "https://github.com/mbucchia/Quad-Views-Foveated/wiki/Pimax-Crystal",
                        "pimax" => "https://pimax.com/pages/downloads",
                        "steamvr" => "https://store.steampowered.com/app/250820/SteamVR/",
                        "virtualdesktop" => "https://www.vrdesktop.net/",
                        "metalink" => "https://www.meta.com/help/quest/140991407990979/",
                        "eyetracking" => "https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking",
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
                        + (fovea.Pimax is { } pimax ? " " + PimaxFovea.Summary(pimax) : fovea.Applies ? " " + fovea.Notes[0] : ""); break;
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
                        packageOptions, packageDcs, _profile.Runtime, SteamVrSettings: HeadsetRefresh.SteamVrSettings, SteamVrHeadset: _profile.OnSteamVrHeadset);
                    var packageFocus = await Task.Run(() => Diagnostics.DiagnoseDlssFocus(packageDcs is null ? null : Path.GetDirectoryName(packageDcs)));
                    var packageRefresh = await Task.Run(() => HeadsetRefresh.Detect(_profile.Runtime));
                    var packageHeadset = await Task.Run(() => HeadsetRuntime.Read(CurrentInventory.PimaxVersion, CurrentInventory.ActiveRuntime, HeadsetRefresh.PimaxRuntimeFolder, service.StateRoot, _profile.Runtime, _profile.OnSteamVrHeadset));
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
                    EnsureInteractive(); var sboysImport = new OpenFileDialog { Title = "Import official Sboys " + PackageCatalog.Get("sboys").Version + " ZIP", Filter = "Official Sboys archive|*.zip" };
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
                        sboysCache.RemoveStaleStaging(TimeSpan.FromHours(1));
                        // Always the same folder: SteamVR runs the driver from it.
                        var folder = sboysCache.Unpack(sboysPackage, archive, PackageCatalog.SboysFolder(service.StateRoot));
                        _sboysHashes = Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).ToDictionary(p => p, Hashing.FileSha256, StringComparer.OrdinalIgnoreCase);
                        return Directory.EnumerateFiles(folder, "custom-headset-gui.exe", SearchOption.AllDirectories).Single();
                    });
                    _report = "Verified Sboys configuration tool:\n" + _sboys; _status = "Sboys " + sboysPackage.Version + " is ready. Open the Sboys tool, choose About → Install driver, set up tracking, then press Check this PC."; break;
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
    private void EnsureInteractive() { if (offline) throw new InvalidOperationException("Interactive commands are disabled during offline verification."); }
    private static string Reply(string? id, object data) => JsonData.Serialize(new { id, ok = true, data });
}
