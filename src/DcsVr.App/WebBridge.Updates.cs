using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// Updates, going back to the earlier version, What's new, the manual and the support links: answered outside the
// command lock (a check waits up to 10 s, a download longer).
internal sealed partial class WebBridge
{
    private AppSettingsStore Settings => new(service.StateRoot, AppLog.Info);
    private Task<UpdateCheck>? _checking;
    private UpdateCheck? _lastCheck;
    private bool _installing, _cleaned, _handedOff, _rollingBack;
    /// <summary>Set (under the update lock) once a going back is past the point where Cancel still stops it: DCS is
    /// about to be put back to stock. The page then shows "Going back…" instead of Cancel.</summary>
    private bool _committed;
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
        if (json.Length > 1024 || !(json.Contains("\"update", StringComparison.Ordinal) || json.Contains("\"whatsNew\"", StringComparison.Ordinal) || json.Contains("\"support", StringComparison.Ordinal) || json.Contains("\"manual\"", StringComparison.Ordinal))) return null;
        string? id = null, action; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            action = doc.RootElement.GetProperty("action").GetString();
            if (action is not ("updateStatus" or "updateCheck" or "updateSettings" or "updateInstall" or "updateRollback" or "updateCancel" or "updatePage" or "whatsNew" or "support" or "supportOpen" or "supportOff" or "supportLinks" or "supportLink" or "manual")) return null;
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
                        // With the first start's notes, the version's new feature the page names (catalog.js, introduction), once.
                        var feature = data.ValueKind == JsonValueKind.Object && data.TryGetProperty("feature", out var f) && f.ValueKind == JsonValueKind.String && f.GetString() is { Length: > 0 and <= 40 } named ? named : null;
                        var introduce = false;
                        var show = !Flag("startup") || (notes is not null && Settings.TakeWhatsNew(ProductInfo.Version, UsedBefore(), feature, out introduce));
                        return Reply(id, new { show, introduce, version = ProductInfo.Version, @short = ReleaseVersion.Parse(ProductInfo.Version)?.Short ?? ProductInfo.Version, notes });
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
                    case "manual":
                        // The manual shipped with the app, at the section of the page it was asked from; without the file,
                        // the guide on GitHub.
                        var section = data.ValueKind == JsonValueKind.Object && data.TryGetProperty("section", out var s) && s.ValueKind == JsonValueKind.String ? s.GetString() : null;
                        var folder = Path.Combine(AppContext.BaseDirectory, "ui", "manual");
                        if (ManualPages.Read(folder) is not { } manual)
                        {
                            var online = SupportLinks.Url(Links(), "manual") ?? throw new InvalidOperationException("The manual is missing from this installation. Install DCS Control again.");
                            EnsureInteractive();
                            using (FlightPriority.App.Start(new ProcessStartInfo(online) { UseShellExecute = true })) { }
                            return Reply(id, new { });
                        }
                        // The offline verification only reads which page it would be.
                        if (!offline && openManual is not null) await openManual(folder, manual.PageOf(section));
                        return Reply(id, new { page = manual.PageOf(section), manual.Version });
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
            if (!offline && Updates.SetupOpen()) throw new InvalidOperationException(Updates.SetupOpenMessage);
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
            if (!offline && Updates.SetupOpen()) throw new InvalidOperationException(Updates.SetupOpenMessage);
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
}
