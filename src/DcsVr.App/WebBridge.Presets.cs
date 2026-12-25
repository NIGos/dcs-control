using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

// The draft on screen and the presets.
internal sealed partial class WebBridge
{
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
        VrProfile? migratedApplied = null; var keptPimaxFine = false;
        lock (_draftLock)
            if (!_stateFrozen)
                try { (var ran, migratedApplied) = ProfileMigrations.AtStart(service.StateRoot, applied?.ProfilePath, AppLog.Info, _start.ReturnedDone, applied?.Journal.AppVersion); keptPimaxFine = ran.Contains(ProfileMigrations.PimaxFineKept); }
                catch (Exception e) when (e is not OutOfMemoryException) { AppLog.Error("Profile update at start", e); }
        // A draft that cannot be used: the active preset instead, after the updates above and before the page can save.
        SavedDraft? draft; string? fromPreset = null;
        lock (_draftLock) draft = _stateFrozen ? Drafts.Load(AppLog.Info) : Drafts.AtStart(Presets, applied?.Executable, applied?.OptionsPath, AppLog.Info, out fromPreset, out _presetHeld);
        if (StartProfile.Choose(applied?.Profile, applied?.Executable, applied?.OptionsPath, draft, migratedApplied) is not { } start) return;
        _profile = start.Profile;
        if (start.Dcs is { } dcs) _dcs = dcs;
        if (start.Options is { } options) _options = options;
        _status = fromPreset is not null && start.Status != StartProfile.AppliedStatus ? $"Your last draft could not be read, so your preset {fromPreset} is shown." : start.Status;
        // Another draft than the applied one, or none applied: said here too when its focus was kept at this start.
        if (keptPimaxFine && _profile.FoveaSource == FoveaSource.Profile && !_status.Contains(ProfileMigrations.PimaxFineKeptStatus, StringComparison.Ordinal)
            && PimaxFovea.ShowsKept(_profile)) _status += " " + ProfileMigrations.PimaxFineKeptStatus;
        if (start.SaveDraft) lock (_draftLock) if (!_stateFrozen) Drafts.Save(_profile, _dcs, _options);
    }
    private DraftStore Drafts => new(service.StateRoot);
    private PresetStore Presets => new(service.StateRoot);
    /// <summary>At start neither the draft nor the active preset could be read, and the preset could not be deselected
    /// (<see cref="DraftStore.AtStart"/>): edits stay out of it until the pilot picks or saves a preset.</summary>
    private bool _presetHeld;
    /// <summary>The user's presets and the one edits are saved into (null: none).</summary>
    private object PresetsView() { var presets = Presets; return new { items = presets.List(), active = _presetHeld ? null : presets.Active, details = presets.Details() }; }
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
    // The hidden WebView exercises both commands without opening a native dialog.
    // Its only file is inside the fixture. The page never supplies a path.
    private string? ProfileFile(bool save)
    {
        if (offline) return Path.Combine(service.StateRoot, "offline-profile.json");
        FileDialog dialog = save ? new SaveFileDialog { FileName = "dcs-control-profile.json" } : new OpenFileDialog();
        dialog.Filter = "DCS Control profile|*.json";
        return dialog.ShowDialog(owner) == true ? dialog.FileName : null;
    }
}
