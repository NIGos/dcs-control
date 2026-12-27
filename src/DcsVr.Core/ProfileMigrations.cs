using System.Text.Json;

namespace DcsVr.Core;

/// <summary>
/// One-time changes to the profiles kept on this PC (the draft, the presets and their copies as opened) when a new version changes a default
/// that earlier versions stored explicitly. Each runs once per state folder: state root\migrations.json records it by
/// its id. Nothing in the profile format changes (a key is taken out, or set to a value the earlier versions read), so
/// the files stay readable by the version that wrote them. A value the pilot sets afterwards is kept: a migration never
/// runs again, and it runs at this version's first start, before this version saves anything.
/// The record belongs to the profile files: Go back sets it aside with them and puts back the earlier version's set
/// (<see cref="Rollback"/>), whose record lacks this version's migrations, so after going back and updating again the
/// files the earlier version left are migrated too. A preset that comes back from a set-aside copy gets the migrations
/// that copy's own record does not list (REVIEW_R5 #3): none for the copy this version set aside (it saved them), all
/// of them for the presets an earlier version saved meanwhile (kept when a going back was undone). An imported profile
/// gets the migrations whose change predates the file (<see cref="ForImport"/>).
/// Each migration is written first, as pending, and marked done when every file is handled: a start that cannot write
/// the record changes nothing, and a file that could not be written is tried again at the next start, alone, unless it
/// changed meanwhile (its fingerprint at the failed try is recorded: the app may have saved it in that session, and the
/// pilot's value then stays, REVIEW_R5 #5). A record that cannot be read counts as done (an earlier choice is never
/// undone on a guess); a record that is gone means a new state folder. The applied profile
/// (managed\profiles\&lt;id&gt;\profile.json, part of the install record) is never rewritten: the editor shows it with the
/// migrations of this start (<see cref="Applied"/>, <see cref="StartProfile"/>), keeps that as the draft, and Launch DCS
/// applies it; the CLI's launch runs the same start (<see cref="AtStart"/>) and applies it at once. A number whose meaning
/// changed (<see cref="HorizontalFromAhead"/>) is read by the version that applied it, at every start until it is
/// applied again (<see cref="Shown"/>).
/// </summary>
public static class ProfileMigrations
{
    /// <summary>"Multi-threading without driver support" ([Model] RecordersEmulatedLists) became automatic in 0.7.1: on for
    /// AMD-only graphics (tested on a Radeon, GitHub #27), off elsewhere as before. Profiles saved by 0.7.0 and earlier
    /// store "engineRecordersEmulatedLists": false (every value is written, and false was the default), which would keep
    /// it off on a Radeon: the key is taken out, so the profile is automatic (0.7.0 reads a missing key as false).</summary>
    public const string EmulatedListsOn = "recorders-emulated-lists-on";
    /// <summary>Retired: never runs (pilot, 2026-12-06). The 0.7.5 trial build set a saved "dlssAutoExposure": true to
    /// false when the default went off (26bdfbd). In a night test on Kola the aircraft and canopy trail came back without
    /// it, about 10x worse in the periphery, so auto exposure is on by default again, as in 0.7.4, and this update is no
    /// longer in <see cref="Migrations"/>. A record that lists it as done (a state folder that ran the trial) is read as
    /// before: the id stays in "done", nothing runs for it, and the profiles keep what they have now (a pilot who turned
    /// auto exposure back on keeps it on, one who left it off keeps it off). There is no reverse update: only the trial,
    /// never published, ran it. The id is kept so that it is never reused.</summary>
    public const string DlssAutoExposureOff = "dlss-auto-exposure-off";
    /// <summary>Skip unused effects ([D3D] EarlyShaders) is on by default after 0.7.4 (eb04dda: the same image, small exact
    /// gains). 0.7.0-0.7.4 always wrote "engineIdleEffectSkip" (off by default then): pilot decision 2026-12-05, a false
    /// there becomes true. Earlier versions did not have the key (their profiles load the new default). 0.7.0 reads
    /// true.</summary>
    public const string IdleEffectSkipOn = "idle-effect-skip-on";
    /// <summary>Generate both eyes in parallel (OFXR parallel_eye_synthesis) is shown only with Developer options after 0.7.4
    /// and off: in DCS the two eyes never overlapped on the GPU (0 of 11,120 pairs, one optical-flow engine) and a pair cost
    /// 0.09-0.29 ms more. Pilot decision 2026-12-05: a saved true becomes false (0.7.0-0.7.4 always wrote the key; earlier
    /// versions did not have it). 0.7.0 reads false.</summary>
    public const string ParallelEyesOff = "parallel-eyes-off";
    /// <summary>Foveated Super Resolution (Cheeky in stereo) got its own periphery resolution, "foveatedDlssPeripheralScale"
    /// (default 0.75, c662d89f). Before, it took Quad Views' Peripheral resolution ("peripheralScale", default 0.19), raised
    /// to Cheeky's floor 0.2. A profile with Foveated Super Resolution on, Quad Views off and its own Peripheral resolution
    /// (not 0.19) keeps what it ran: the new key gets that value, clamped to 0.2-1. Every other profile loads 0.75. 0.7.0-0.7.5
    /// refuse unknown keys, so only a value other than 0.75 is written, as the app itself does ([WrittenWhenChanged]).</summary>
    public const string FoveatedSrPeriphery = "foveated-sr-periphery";
    /// <summary>Pimax Play's Fine mode is read at its real size after 0.8.1 (GitHub #85): the focus is what the sliders
    /// leave, where earlier versions rendered their sum. Owner's decision 2026-12-24: no focus grows unasked, so a saved
    /// profile whose real size is larger keeps the focus it had, as its own values (<see cref="PimaxFovea.KeepShown(VrProfile, string?)"/>),
    /// all of them keys and values 0.8.1 reads. A smaller real size is followed. Quick mode and presets are read as before.
    /// With Pimax Play's file missing there is nothing to keep, unless the applied profile flew its values: then the
    /// update waits for the file. The applied profile itself goes by its pimax-fovea.json (<see cref="AtStart"/>).</summary>
    public const string PimaxFineKept = "pimax-fine-size-kept";
    public const string PimaxFineKeptStatus = "Your focus area keeps its size and is now under Set here. For Pimax Play's real size, choose From Pimax Play.";
    /// <summary>The bundled focus area is centred on straight ahead after 0.8.1 (Quad Views 0049), where earlier versions
    /// centred it 2.4 degrees outward. A Horizontal position saved by an earlier version was set by eye from there (GitHub
    /// #58): it gets the number that keeps the focus area in its place, to the step of the slider
    /// (<see cref="PimaxFovea.PimaxCentreOutward"/>). 0 stays 0: nobody placed that one.</summary>
    public const string HorizontalFromAhead = "horizontal-position-from-ahead";
    public const string FileName = "migrations.json";

    /// <param name="Key">The profile key (JSON name; any casing, every occurrence in a hand-edited file).</param>
    /// <param name="From">The value that is changed.</param>
    /// <param name="To">The value it gets; null: the key is taken out.</param>
    /// <param name="Requires">A key the profile must have for the change (any value); null: none.</param>
    /// <param name="Log">What app.log says, the files after it.</param>
    /// <param name="Status">The editor's line when it changes what runs (<see cref="Effect"/>).</param>
    /// <param name="Effect">What the pilot gets from the setting: the status line names it only when this changes.</param>
    /// <param name="Since">When the first version with the change was released (UTC, its tag): a profile file last written
    /// before it was written by an earlier version (<see cref="ForImport"/>). Not the time of the commit: the earlier
    /// version stayed the current one until the release, and what it wrote in between needs the change too.</param>
    /// <param name="NewKeys">Profile keys only the version with the change, or a later one, writes: an imported file that
    /// has one was written by it, whatever its date, and is left alone.</param>
    /// <param name="Set">Instead of From/To: the number <see cref="Key"/> gets in this profile (its JSON object), or null to
    /// leave it alone; the key is added, or replaced when present.</param>
    /// <param name="SetAll">Instead of From/To: the keys that change in this profile and their values (null: taken out), or
    /// null to leave it alone. The second argument: the applied profile flew Pimax Play's values.</param>
    private sealed record Migration(string Id, string Key, JsonValueKind From, JsonValueKind? To, string? Requires, string Log, string Status, Func<VrProfile, object> Effect, DateTime Since,
        Func<JsonElement, double?>? Set = null, string[]? NewKeys = null,
        Func<JsonElement, bool, Dictionary<string, object?>?>? SetAll = null);

    /// <summary>Release times (UTC). scripts/release-gates.ps1 (Get-MigrationDateProblems) reads this statement and stops a
    /// signed build while a time is wrong: Released076 is the time of the tag v0.7.6-preview; ReleasedAfter081 is for the
    /// version being made after 0.8.1, and is the hour of its signed build. After that release it is renamed to
    /// Released and its version, with its tag's time.</summary>
    private static readonly DateTime Released071 = new(2026, 11, 27, 0, 21, 39, DateTimeKind.Utc), Released075 = new(2026, 12, 7, 13, 42, 59, DateTimeKind.Utc),
        Released076 = new(2026, 12, 12, 10, 27, 25, DateTimeKind.Utc),
        ReleasedAfter081 = new(2026, 12, 27, 0, 40, 0, DateTimeKind.Utc);

    private static readonly string[] KeysAfter081 =
        ["evenLightsCity", "evenLightsStars", "evenLightsSun", "quadHeadFocus", "quadHeadYawGain", "quadHeadPitchGain", "quadHeadYawDeadzone", "quadHeadPitchDeadzone",
            "neuralModel", "frameGenLowMemory", "headTurnCompensation"];

    /// <summary>In the order they run (and are applied to the applied profile).</summary>
    private static readonly Migration[] Migrations =
    [
        new(EmulatedListsOn, "engineRecordersEmulatedLists", JsonValueKind.False, null, null,
            "Multi-threading without driver support is now automatic (on for AMD-only graphics)",
            "Multi-threading without driver support is now on for AMD graphics", p => p.RecordersEmulatedListsOn,
            Released071),
        // dlss-auto-exposure-off (DlssAutoExposureOff) was here in the 0.7.5 trial: retired, see its id.
        new(IdleEffectSkipOn, "engineIdleEffectSkip", JsonValueKind.False, JsonValueKind.True, null,
            "Skip unused effects is now on (the new default)",
            "Skip unused effects is now on", p => p.UsesIdleEffectSkip, Released075),
        new(ParallelEyesOff, "frameGenParallelEyes", JsonValueKind.True, JsonValueKind.False, null,
            "Generate both eyes in parallel is now off (slower in DCS)",
            "Generate both eyes in parallel is now off", p => p.FrameGenParallelEyes && p.FrameGen != FrameGeneration.Off,
            Released075),
        new(FoveatedSrPeriphery, "foveatedDlssPeripheralScale", JsonValueKind.Undefined, null, null,
            "Foveated Super Resolution keeps your periphery resolution",
            "Foveated Super Resolution keeps your periphery resolution", p => p.UsesFoveatedDlss && p.FoveatedDlssPeripheralScale != new VrProfile().FoveatedDlssPeripheralScale,
            Released076, StereoPeriphery,
            // New in 0.7.6 and written only when changed: 0.7.5 refuses them, so a file with one is 0.7.6's.
            ["foveatedDlssPeripheralScale", "foveatedDlssCenterPreset", "foveatedDlssPeripheryPreset", "neuralTransportWorker", "frameGenSharpComposition"]),
        new(PimaxFineKept, "foveaSource", JsonValueKind.Undefined, null, null,
            "The focus size from Pimax Play's Fine mode is kept as the profile's own (Set here)",
            PimaxFineKeptStatus, p => PimaxFovea.UsesPimaxPlay(p), ReleasedAfter081, SetAll: KeepPimaxFine,
            // New after 0.8.1 and written only when changed: 0.8.1 refuses them.
            NewKeys: KeysAfter081),
        new(HorizontalFromAhead, "quadHorizontalOffset", JsonValueKind.Undefined, null, null,
            "Horizontal position now counts from straight ahead: the number changes, the focus area stays in its place",
            "Horizontal position now counts from straight ahead, so its number changed and your focus area stays in its place",
            p => p.UsesBundledQuadViews && p.Gaze == GazeMode.Fixed && !PimaxFovea.UsesPimaxPlay(p) ? p.QuadHorizontalOffset : 0d, ReleasedAfter081, FromAhead, KeysAfter081),
    ];

    /// <summary><see cref="FoveatedSrPeriphery"/>: the pilot's own Peripheral resolution for a stereo Foveated Super
    /// Resolution profile that has no value of its own yet; null for every other profile.</summary>
    private static double? StereoPeriphery(JsonElement profile)
    {
        if (profile.EnumerateObject().Any(p => p.Name.Equals("foveatedDlssPeripheralScale", StringComparison.OrdinalIgnoreCase))) return null;
        if (Read(profile) is not { } read) return null;
        var defaults = new VrProfile();
        if (!read.FoveatedDlss || read.QuadViews != QuadProvider.None || !double.IsFinite(read.PeripheralScale) || read.PeripheralScale == defaults.PeripheralScale) return null;
        var scale = Math.Clamp(read.PeripheralScale, .2, 1);
        return scale == defaults.FoveatedDlssPeripheralScale ? null : scale;
    }
    /// <summary><see cref="PimaxFineKept"/>. Throws IOException while Pimax Play's file cannot be read (locked, or half written): tried again at the next start.</summary>
    private static Dictionary<string, object?>? KeepPimaxFine(JsonElement profile, bool flown)
    {
        if (Read(profile) is not { } read || !PimaxFovea.UsesPimaxPlay(read)) return null;
        if (!File.Exists(PimaxFovea.SettingsPath)) return flown ? throw new IOException("Pimax Play's settings were not found") : null;
        // Pimax Play writes the file in moments: half a second more, so that a launch in this session has the size too.
        for (var attempt = 1; ; attempt++)
        {
            try { using (JsonDocument.Parse(SharedFile.ReadText(PimaxFovea.SettingsPath))) { } break; }
            catch (Exception e) when (e is JsonException or IOException)
            {
                if (attempt == 6) throw e as IOException ?? new IOException("Pimax Play's settings are not complete", e);
                Thread.Sleep(100);
            }
        }
        if (PimaxFovea.KeepShown(read) is not { } kept) return null;
        return new(StringComparer.OrdinalIgnoreCase)
        {
            ["foveaSource"] = nameof(FoveaSource.Profile), ["foveaWidth"] = kept.FoveaWidth, ["foveaHeight"] = kept.FoveaHeight,
            ["quadFocusScale"] = kept.QuadFocusScale, ["peripheralScale"] = kept.PeripheralScale, ["quadEdgeBlend"] = kept.QuadEdgeBlend,
            // 0, their default: left out, as the app writes them.
            ["quadVerticalOffset"] = null, ["quadHorizontalOffset"] = null,
        };
    }
    /// <summary><see cref="HorizontalFromAhead"/>.</summary>
    private static double? FromAhead(JsonElement profile) =>
        Read(profile) is { QuadHorizontalOffset: var old } && double.IsFinite(old) && old != 0 && Math.Abs(old) <= .5
            ? Math.Round(Math.Min(old + PimaxFovea.PimaxCentreOutward, .5) * 200) / 200 + 0.0 : null; // + 0.0: never -0
    private static bool OnMonitor(string text)
    {
        try { using var document = JsonDocument.Parse(text); return Read(document.RootElement) is { Desktop: true }; }
        catch (JsonException) { return false; }
    }
    private static VrProfile? Read(JsonElement profile)
    {
        try { return JsonData.Deserialize<VrProfile>(profile.GetRawText()); }
        catch (Exception e) when (e is JsonException or InvalidDataException or NotSupportedException) { return null; }
    }
    /// <summary>Every migration's id, in the order they run.</summary>
    public static IReadOnlyList<string> All { get; } = [.. Migrations.Select(m => m.Id)];

    public static string MarkerPath(string stateRoot) => Path.Combine(stateRoot, FileName);

    /// <summary>Runs the migrations not done in <paramref name="stateRoot"/>, in order; returns those that completed now.
    /// <paramref name="returned"/>: the presets Go back returned at this start, each with the migrations the record of the
    /// copy it came from lists as done (<see cref="RollbackReconciled.ReturnedDone"/>): those are left out for it, the
    /// others run on it, also a migration done here before. Never throws for one file: a file that cannot be read as JSON
    /// is left as it is (the app reports it when it loads it).</summary>
    public static IReadOnlyList<string> Run(string stateRoot, Action<string>? log = null, IReadOnlyDictionary<string, IReadOnlyCollection<string>>? returned = null, bool flownPimax = false)
    {
        var record = Read(stateRoot, log);
        var ran = new List<string>();
        foreach (var migration in Migrations)
        {
            if (record is null) break;
            // The returned presets this migration has not seen (their copy's record does not list it).
            var unseen = returned is null ? [] : returned.Where(r => !r.Value.Contains(migration.Id)).SelectMany(r => new[] { Path.Combine("presets", r.Key + ".json"), Path.Combine("presets", "opened", r.Key + ".json") }).ToList();
            var isDone = record.Done.Contains(migration.Id);
            // Relative paths of the files to do: those recorded as pending (then also the returned presets it has not seen);
            // else, done here before, only those returned presets; else every profile file now but the returned presets
            // whose copy had it done.
            List<string> todo;
            if (record.Pending.TryGetValue(migration.Id, out var pending) || isDone)
            {
                todo = pending is null ? [] : [.. pending];
                todo.AddRange(unseen.Where(f => File.Exists(Path.Combine(stateRoot, f)) && !todo.Contains(f, StringComparer.OrdinalIgnoreCase)));
                if (isDone && todo.Count == 0) continue;
            }
            else
            {
                var skip = returned?.Where(r => r.Value.Contains(migration.Id)).Select(r => r.Key).ToList();
                todo = [.. ProfileFiles(stateRoot).Where(f => skip is null || !IsPreset(f, skip))];
            }
            record = RunOne(stateRoot, record, migration, todo, log, flownPimax, out var completed);
            if (completed && !isDone) ran.Add(migration.Id);
        }
        return ran;
    }

    /// <summary>The migrations done in the record of <paramref name="folder"/> (a state folder or a copy of one): none
    /// without a record, every one when it cannot be read (an earlier choice is never undone on a guess).</summary>
    public static IReadOnlyCollection<string> DoneIn(string folder) => Read(folder, null) is { } record ? [.. record.Done] : All;

    /// <summary>The migrations done here that run at a start (the app's editor, the CLI's launch), then the applied
    /// profile with those of this start (null: they change nothing in it, or it could not be read). The record says what
    /// ran, so a later start (the app after a CLI launch) finds them done. <paramref name="appliedBy"/>: the version that
    /// applied it (<see cref="TransactionJournal.AppVersion"/>), which alone decides <see cref="HorizontalFromAhead"/>
    /// for it: at a later start its number still has the old meaning, and after going back and updating again a number
    /// this version applied already has the new one. Null: not known, so with the updates of this start.</summary>
    public static (IReadOnlyList<string> Ran, VrProfile? MigratedApplied) AtStart(string stateRoot, string? appliedProfilePath, Action<string>? log, IReadOnlyDictionary<string, IReadOnlyCollection<string>>? returned = null, string? appliedBy = null)
    {
        var fovea = appliedProfilePath is null ? null : PimaxFovea.ReadApplied(appliedProfilePath);
        var ran = Run(stateRoot, log, returned, fovea is { AsShown: true });
        if (appliedProfilePath is null) return (ran, null);
        try
        {
            var text = File.ReadAllText(appliedProfilePath);
            // On the monitor nothing of Pimax Play's is written, so no record says which version applied the profile: its
            // focus is kept at the start this update runs, and never again (From Pimax Play chosen later stays).
            var ids = ran.Where(id => id != PimaxFineKept || OnMonitor(text)).ToList();
            if (ReleaseVersion.Parse(appliedBy) is not null) { ids.Remove(HorizontalFromAhead); if (CountsFromOldCentre(appliedBy)) ids.Add(HorizontalFromAhead); }
            var migrated = ids.Count == 0 ? null : Applied(text, ids);
            // Until it is applied again it is shown with the size it flies, at every start.
            try { migrated = PimaxFovea.KeepShown(migrated ?? JsonData.Deserialize<VrProfile>(text), fovea) ?? migrated; }
            catch (Exception e) when (e is JsonException or InvalidDataException or NotSupportedException) { }
            if (migrated is not null && ran.Count > 0) log?.Invoke($"Profile update: the applied profile is shown with {string.Join(", ", ran)}; Launch DCS applies it.");
            return (ran, migrated);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log?.Invoke($"Profile update: the applied profile could not be read ({e.Message}); it is shown as it is.");
            return (ran, null);
        }
    }

    /// <summary>The first version whose Horizontal position counts from straight ahead (0.8.2-beta1 and -beta2 did not yet).</summary>
    private static readonly ReleaseVersion FromAheadSince = ReleaseVersion.Parse("0.8.2-beta3")!;
    private static bool CountsFromOldCentre(string? appliedBy) =>
        appliedBy != ProductInfo.Version && ReleaseVersion.Parse(appliedBy) is { } version && version.CompareTo(FromAheadSince) < 0;

    /// <summary>The applied profile as the settings in effect read in this version: what "Undo changes" brings back. Its
    /// file keeps what the version that applied it wrote; until it is applied again, the focus from Pimax Play's Fine mode
    /// (<see cref="PimaxFovea.KeepShown(VrProfile, AppliedFovea?)"/>) and Horizontal position are read as that version did.</summary>
    public static VrProfile Shown(AppliedProfile applied)
    {
        var shown = PimaxFovea.KeepShown(applied.Profile, applied.Fovea) ?? applied.Profile;
        return CountsFromOldCentre(applied.Journal.AppVersion) ? Applied(JsonData.Serialize(shown), [HorizontalFromAhead]) ?? shown : shown;
    }

    /// <summary>An imported profile file (Import): the migrations whose change was released after the file was last
    /// written (<paramref name="writtenUtc"/> before <see cref="Migration.Since"/>: an earlier version wrote it), as if
    /// it had been a saved profile here. A profile file does not say which version wrote it, so the date decides: a file
    /// written after the release is left as it is (it may hold the pilot's own choice, saved by the new version), and so
    /// is one with a key only the new version writes. A copy that got a new date on the way (a download) is not
    /// recognised as old, nor is one the earlier version wrote after the release.</summary>
    public static string ForImport(string profileJson, DateTime writtenUtc, Action<string>? log = null)
    {
        var text = profileJson;
        var keys = Keys(profileJson);
        foreach (var migration in Migrations.Where(m => writtenUtc.ToUniversalTime() < m.Since && !(m.NewKeys?.Any(keys.Contains) ?? false)))
            if (TransformImport(text, migration) is { } bytes)
            {
                text = System.Text.Encoding.UTF8.GetString(bytes);
                log?.Invoke($"Profile update ({migration.Id}): {migration.Log} in the imported profile (written before the change).");
            }
        return text;
    }

    private static byte[]? TransformImport(string text, Migration migration)
    {
        // Pimax Play's file locked just now: the import is read as it is.
        try { return Transform(text, inDraft: false, migration); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The keys of a profile file's root object, any casing; none when it is not one.</summary>
    private static HashSet<string> Keys(string profileJson)
    {
        var keys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using var document = JsonDocument.Parse(profileJson);
            if (document.RootElement.ValueKind == JsonValueKind.Object)
                foreach (var property in document.RootElement.EnumerateObject()) keys.Add(property.Name);
        }
        catch (JsonException) { }
        return keys;
    }

    /// <summary>One migration on <paramref name="todo"/> (relative paths); the record after it, or null when the record
    /// could not be written (nothing more runs this start). Completed: no file left (the migration is marked done).</summary>
    private static Record? RunOne(string stateRoot, Record record, Migration migration, List<string> todo, Action<string>? log, bool flownPimax, out bool completed)
    {
        completed = false;
        if (!Write(stateRoot, record with { Pending = new(record.Pending) { [migration.Id] = todo } }, log)) return null;
        var left = new List<string>(); var changed = new List<string>();
        var seenBefore = record.Seen.TryGetValue(migration.Id, out var s) ? s : [];
        var seen = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in todo)
        {
            var path = Path.Combine(stateRoot, file);
            // Tried before and found locked: changed since (the app saved it in that session), it keeps what it has now.
            // Not the focus size while the applied profile still flies the earlier one: any edit saves the whole file, and
            // one that follows Pimax Play still followed it before.
            if (seenBefore.TryGetValue(file, out var then) && !(flownPimax && migration.Id == PimaxFineKept) && Fingerprint(path, then) is { } now && now != then)
            {
                log?.Invoke($"Profile update ({migration.Id}): {file} was saved after the update could not write it; it is left as it is.");
                continue;
            }
            try { if (Rewrite(path, file == "draft.json", migration, flownPimax)) changed.Add(file); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                left.Add(file);
                var print = then ?? Fingerprint(path, null);
                if (print is not null) seen[file] = print;
                log?.Invoke($"Profile update ({migration.Id}): {file} could not be written now ({e.Message}); it is tried again at the next start.");
            }
        }
        if (changed.Count > 0) log?.Invoke($"Profile update ({migration.Id}): {migration.Log} in {changed.Count} saved profile file(s): {string.Join(", ", changed)}.");
        var rest = new Dictionary<string, List<string>>(record.Pending);
        var restSeen = new Dictionary<string, Dictionary<string, string>>(record.Seen);
        // A file this migration rewrote has a new fingerprint for the others still waiting on it (their own change is
        // not the pilot's).
        foreach (var file in changed)
            foreach (var (id, prints) in restSeen.ToList())
                if (id != migration.Id && prints.TryGetValue(file, out var print) && Fingerprint(Path.Combine(stateRoot, file), print) is { } after)
                    restSeen[id] = new(prints, StringComparer.OrdinalIgnoreCase) { [file] = after };
        if (left.Count > 0)
        {
            rest[migration.Id] = left;
            restSeen[migration.Id] = seen;
            var waiting = record with { Pending = rest, Seen = restSeen };
            return Write(stateRoot, waiting, log) ? waiting : null;
        }
        rest.Remove(migration.Id);
        restSeen.Remove(migration.Id);
        var done = new Record([.. record.Done.Append(migration.Id).Distinct()], rest, restSeen);
        if (!Write(stateRoot, done, log)) return null;
        completed = true;
        return done;
    }

    /// <summary>A file's fingerprint: "sha256:…" of its bytes, or (unreadable, or <paramref name="like"/> is one) "time:…"
    /// of its last write and length. Like another fingerprint: the same kind, null when that kind cannot be taken now
    /// (still locked: the file is tried as before). Null when the file is gone.</summary>
    private static string? Fingerprint(string path, string? like)
    {
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists) return null;
            string Time() => $"time:{info.LastWriteTimeUtc.Ticks}:{info.Length}";
            if (like is not null && like.StartsWith("time:", StringComparison.Ordinal)) return Time();
            try { return "sha256:" + Hashing.BytesSha256(File.ReadAllBytes(path)); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return like is null ? Time() : null; }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The applied profile (its profile.json text) with the migrations <paramref name="ids"/> (those that ran at
    /// this start), as the editor shows it; null when they change nothing (or the text is not a profile).</summary>
    public static VrProfile? Applied(string profileJson, IReadOnlyCollection<string> ids)
    {
        var text = profileJson; var any = false;
        foreach (var migration in Migrations.Where(m => ids.Contains(m.Id)))
            if (Transform(text, inDraft: false, migration) is { } bytes) { text = System.Text.Encoding.UTF8.GetString(bytes); any = true; }
        if (!any) return null;
        try { return JsonData.Deserialize<VrProfile>(text); }
        catch (Exception e) when (e is JsonException or InvalidDataException or NotSupportedException) { return null; }
    }

    /// <summary>The editor's line for <paramref name="migrated"/> (the applied profile with this start's migrations): what
    /// changes in what runs; null when nothing does (a setting that is not in use, or Multi-threading without driver
    /// support on other graphics).</summary>
    public static string? Status(VrProfile applied, VrProfile migrated)
    {
        var parts = Migrations.Where(m => m.Id != PimaxFineKept && !m.Effect(applied).Equals(m.Effect(migrated))).Select(m => m.Status).ToList();
        var status = parts.Count == 0 ? null : string.Join("; ", parts) + (parts.Count == 1 ? "; Launch DCS applies it." : "; Launch DCS applies them.");
        // The same focus as before, so there is nothing to apply: its own sentence.
        if (!PimaxFovea.UsesPimaxPlay(applied) || PimaxFovea.UsesPimaxPlay(migrated)) return status;
        return status is null ? PimaxFineKeptStatus : status + " " + PimaxFineKeptStatus;
    }

    private static bool IsPreset(string file, IReadOnlyCollection<string> names) =>
        file.StartsWith("presets" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)
        && names.Contains(Path.GetFileNameWithoutExtension(file), StringComparer.OrdinalIgnoreCase);

    /// <summary>The draft, every preset file and its copy as opened (<see cref="PresetStore.OpenedPath"/>, which the Presets
    /// page compares with the preset and puts back), relative to the state root.</summary>
    private static IEnumerable<string> ProfileFiles(string stateRoot)
    {
        if (File.Exists(Path.Combine(stateRoot, "draft.json"))) yield return "draft.json";
        foreach (var folder in new[] { "presets", Path.Combine("presets", "opened") })
            if (Directory.Exists(Path.Combine(stateRoot, folder)))
                foreach (var file in Directory.EnumerateFiles(Path.Combine(stateRoot, folder), "*.json"))
                    yield return Path.Combine(folder, Path.GetFileName(file));
    }

    /// <summary>Applies <paramref name="migration"/> to the file (the draft's "profile" object, or a preset's root); true
    /// when it was rewritten. A file that is gone or not JSON, or a profile without the value, is left alone.</summary>
    private static bool Rewrite(string path, bool inDraft, Migration migration, bool flownPimax)
    {
        if (!File.Exists(path)) return false;
        if (Transform(File.ReadAllText(path), inDraft, migration, flownPimax) is not { } bytes) return false;
        AtomicFile.Write(path, bytes);
        return true;
    }

    /// <summary>The profile with every occurrence of the migration's key at its From value changed (taken out, or set to
    /// To), when the profile has the Requires key; nothing else changes. Null: nothing to change, or not JSON.</summary>
    private static byte[]? Transform(string text, bool inDraft, Migration migration, bool flownPimax = false)
    {
        JsonDocument document;
        // JsonDocument keeps repeated keys (JsonNode refuses them), so a hand-edited file is handled like any other.
        try { document = JsonDocument.Parse(text); }
        catch (JsonException) { return null; }
        using (document)
        {
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;
            var profile = inDraft ? root.EnumerateObject().Where(p => p.NameEquals("profile")).Select(p => p.Value).LastOrDefault() : root;
            if (profile.ValueKind != JsonValueKind.Object) return null;
            double? set = null; Dictionary<string, object?>? all = null;
            if (migration.SetAll is { } many) { if ((all = many(profile, flownPimax)) is null) return null; }
            else if (migration.Set is { } compute) { if ((set = compute(profile)) is null) return null; }
            else if (!profile.EnumerateObject().Any(p => Matches(p, migration))) return null;
            if (migration.Requires is { } required && !profile.EnumerateObject().Any(p => p.Name.Equals(required, StringComparison.OrdinalIgnoreCase))) return null;
            using var stream = new MemoryStream();
            using (var writer = new Utf8JsonWriter(stream, new JsonWriterOptions { Indented = true }))
            {
                if (inDraft)
                {
                    writer.WriteStartObject();
                    foreach (var property in root.EnumerateObject())
                        if (property.NameEquals("profile") && property.Value.ValueKind == JsonValueKind.Object) { writer.WritePropertyName(property.Name); WriteProfile(writer, property.Value, migration, set, all); }
                        else property.WriteTo(writer);
                    writer.WriteEndObject();
                }
                else WriteProfile(writer, root, migration, set, all);
            }
            return stream.ToArray();
        }
    }
    private static bool Matches(JsonProperty p, Migration m) => p.Name.Equals(m.Key, StringComparison.OrdinalIgnoreCase) && p.Value.ValueKind == m.From;
    private static void WriteProfile(Utf8JsonWriter writer, JsonElement profile, Migration migration, double? set, Dictionary<string, object?>? all)
    {
        writer.WriteStartObject();
        foreach (var property in profile.EnumerateObject())
            if (all is not null) { if (!all.ContainsKey(property.Name)) property.WriteTo(writer); }
            else if (set is not null) { if (!property.Name.Equals(migration.Key, StringComparison.OrdinalIgnoreCase)) property.WriteTo(writer); }
            else if (!Matches(property, migration)) property.WriteTo(writer);
            else if (migration.To is { } to) writer.WriteBoolean(property.Name, to == JsonValueKind.True);
        if (set is { } value) writer.WriteNumber(migration.Key, value);
        foreach (var (key, to) in all ?? [])
            if (to is double number) writer.WriteNumber(key, number);
            else if (to is string text) writer.WriteString(key, text);
        writer.WriteEndObject();
    }

    /// <param name="Seen">Per migration, the fingerprint of each pending file at the try that could not write it.</param>
    private sealed record Record(IReadOnlyList<string> Done, Dictionary<string, List<string>> Pending, Dictionary<string, Dictionary<string, string>> Seen);

    /// <summary>The record; an empty one when there is none; null when it cannot be read now (locked: nothing runs this
    /// start) or is damaged (counts as done, said in the log).</summary>
    private static Record? Read(string stateRoot, Action<string>? log)
    {
        var path = MarkerPath(stateRoot);
        try
        {
            if (!File.Exists(path)) return new([], [], []);
            using var document = JsonDocument.Parse(File.ReadAllText(path));
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) throw new JsonException("not an object");
            var done = root.TryGetProperty("done", out var d) && d.ValueKind == JsonValueKind.Array
                ? d.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!).ToList() : [];
            var pending = new Dictionary<string, List<string>>(StringComparer.Ordinal);
            if (root.TryGetProperty("pending", out var p) && p.ValueKind == JsonValueKind.Object)
                foreach (var item in p.EnumerateObject().Where(i => i.Value.ValueKind == JsonValueKind.Array))
                    pending[item.Name] = [.. item.Value.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!)];
            var seen = new Dictionary<string, Dictionary<string, string>>(StringComparer.Ordinal);
            if (root.TryGetProperty("seen", out var s) && s.ValueKind == JsonValueKind.Object)
                foreach (var item in s.EnumerateObject().Where(i => i.Value.ValueKind == JsonValueKind.Object))
                    seen[item.Name] = item.Value.EnumerateObject().Where(f => f.Value.ValueKind == JsonValueKind.String)
                        .GroupBy(f => f.Name, StringComparer.OrdinalIgnoreCase).ToDictionary(g => g.Key, g => g.Last().Value.GetString()!, StringComparer.OrdinalIgnoreCase);
            return new(done, pending, seen);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log?.Invoke($"The profile update record ({path}) could not be read now ({e.Message}); the update waits for the next start.");
            return null;
        }
        catch (JsonException e)
        {
            log?.Invoke($"The profile update record ({path}) is damaged ({e.Message}); saved profiles are left as they are.");
            return null;
        }
    }

    private static bool Write(string stateRoot, Record record, Action<string>? log)
    {
        try
        {
            Directory.CreateDirectory(stateRoot);
            AtomicFile.WriteText(MarkerPath(stateRoot), JsonSerializer.Serialize(new { done = record.Done.Distinct().ToArray(), pending = record.Pending, seen = record.Seen }, Indented));
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log?.Invoke($"The profile update record ({MarkerPath(stateRoot)}) could not be written ({e.Message}); the update waits for the next start.");
            return false;
        }
    }
    private static readonly JsonSerializerOptions Indented = new() { WriteIndented = true };
}

/// <summary>What the editor shows when the app opens: <see cref="Status"/> for the page; <see cref="Dcs"/> and
/// <see cref="Options"/> replace the selected DCS files when not null; <see cref="SaveDraft"/>: keep it as the draft.</summary>
public sealed record StartProfile(VrProfile Profile, string? Dcs, string? Options, string Status, bool SaveDraft = false)
{
    public const string AppliedStatus = "Showing the applied profile. Launch DCS uses it as it is.";
    public const string EmulatedListsStatus = "Multi-threading without driver support is now on for AMD graphics; Launch DCS applies it.";

    /// <summary>The applied profile (its saved profile.json, with the DCS files it was written for), unless the draft left
    /// on screen last time differs (settings, DCS install or options.lua). <paramref name="migratedApplied"/>: the applied
    /// profile with the one-time updates that ran at this start (<see cref="ProfileMigrations.Applied"/>), null when they
    /// change nothing in it. A draft that differs from the applied profile only by those updates (the draft got them in
    /// its file) says what they change instead of "differs" (the applied line when they change nothing that runs).
    /// Without a usable draft, the updated applied profile is shown and kept as the draft. Null: nothing saved, the
    /// defaults.</summary>
    public static StartProfile? Choose(VrProfile? applied, string? appliedDcs, string? appliedOptions, SavedDraft? draft, VrProfile? migratedApplied)
    {
        if (applied is null)
            return draft is null ? null : new(draft.Profile, draft.Dcs, draft.Options, "Your last draft is back. Launch DCS applies it.");
        var status = migratedApplied is null ? AppliedStatus : ProfileMigrations.Status(applied, migratedApplied) ?? AppliedStatus;
        if (draft is null)
            return migratedApplied is not null
                ? new(migratedApplied, appliedDcs, appliedOptions, status, SaveDraft: true)
                : new(applied, appliedDcs, appliedOptions, AppliedStatus);
        var samePaths = ControlService.SamePath(draft.Dcs, appliedDcs) && ControlService.SamePath(draft.Options, appliedOptions);
        if (samePaths && ControlService.SameDraft(draft.Profile, applied)) return new(applied, appliedDcs, appliedOptions, AppliedStatus);
        var onlyMigrated = samePaths && migratedApplied is not null && ControlService.SameDraft(draft.Profile, migratedApplied);
        return new(draft.Profile, draft.Dcs ?? appliedDcs, draft.Options ?? appliedOptions,
            onlyMigrated ? status : "Your last draft is back; it differs from the applied profile. Undo changes brings it back.");
    }
}
