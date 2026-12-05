using System.Text.Json;

namespace DcsVr.Core;

/// <summary>
/// One-time changes to the profiles kept on this PC (the draft and the presets) when a new version changes a default
/// that earlier versions stored explicitly. Each runs once per state folder: state root\migrations.json records it by
/// its id. Nothing in the profile format changes (a key is taken out, or set to a value the earlier versions read), so
/// the files stay readable by the version that wrote them. A value the pilot sets afterwards is kept: a migration never
/// runs again, and it runs at this version's first start, before this version saves anything.
/// The record belongs to the profile files: Go back sets it aside with them and puts back the earlier version's set
/// (<see cref="Rollback"/>), whose record lacks this version's migrations, so after going back and updating again the
/// files the earlier version left are migrated too; presets that come back from the set-aside copy are skipped (this
/// version saved them).
/// Each migration is written first, as pending, and marked done when every file is handled: a start that cannot write
/// the record changes nothing, and a file that could not be written is tried again at the next start, alone. A record
/// that cannot be read counts as done (an earlier choice is never undone on a guess); a record that is gone means a new
/// state folder. The applied profile (managed\profiles\&lt;id&gt;\profile.json, part of the install record) is never
/// rewritten: the editor shows it with the migrations of this start (<see cref="Applied"/>, <see cref="StartProfile"/>),
/// keeps that as the draft, and Launch DCS applies it.
/// </summary>
public static class ProfileMigrations
{
    /// <summary>"Multi-threading without driver support" ([Model] RecordersEmulatedLists) became automatic in 0.7.1: on for
    /// AMD-only graphics (tested on a Radeon, GitHub #27), off elsewhere as before. Profiles saved by 0.7.0 and earlier
    /// store "engineRecordersEmulatedLists": false (every value is written, and false was the default), which would keep
    /// it off on a Radeon: the key is taken out, so the profile is automatic (0.7.0 reads a missing key as false).</summary>
    public const string EmulatedListsOn = "recorders-emulated-lists-on";
    /// <summary>DLSS auto exposure (a part of DLSS improvements) is off by default after 0.7.4 (26bdfbd: on periphery preset
    /// E it made thin-line flicker 5-7x worse, on M/L it changed nothing). 0.7.4 wrote every part whenever it wrote the
    /// DLSS block, so its true cannot be told from a choice: pilot decision 2026-12-05, a profile with the DLSS switch
    /// ("dlssImprovements" written: 0.7.4 and the preview builds before it) and "dlssAutoExposure": true gets false. A
    /// profile of the first preview builds (separate switches, no "dlssImprovements") is left alone: there a true was
    /// switched on by hand, and false could turn the whole card off. 0.7.4 reads false.</summary>
    public const string DlssAutoExposureOff = "dlss-auto-exposure-off";
    /// <summary>Skip unused effects ([D3D] EarlyShaders) is on by default after 0.7.4 (eb04dda: the same image, small exact
    /// gains). 0.7.0-0.7.4 always wrote "engineIdleEffectSkip" (off by default then): pilot decision 2026-12-05, a false
    /// there becomes true. Earlier versions did not have the key (their profiles load the new default). 0.7.0 reads
    /// true.</summary>
    public const string IdleEffectSkipOn = "idle-effect-skip-on";
    public const string FileName = "migrations.json";

    /// <param name="Key">The profile key (JSON name; any casing, every occurrence in a hand-edited file).</param>
    /// <param name="From">The value that is changed.</param>
    /// <param name="To">The value it gets; null: the key is taken out.</param>
    /// <param name="Requires">A key the profile must have for the change (any value); null: none.</param>
    /// <param name="Log">What app.log says, the files after it.</param>
    /// <param name="Status">The editor's line when it changes what runs (<see cref="Effect"/>).</param>
    /// <param name="Effect">What the pilot gets from the setting: the status line names it only when this changes.</param>
    private sealed record Migration(string Id, string Key, JsonValueKind From, JsonValueKind? To, string? Requires, string Log, string Status, Func<VrProfile, bool> Effect);

    /// <summary>In the order they run (and are applied to the applied profile).</summary>
    private static readonly Migration[] Migrations =
    [
        new(EmulatedListsOn, "engineRecordersEmulatedLists", JsonValueKind.False, null, null,
            "Multi-threading without driver support is now automatic (on for AMD-only graphics)",
            "Multi-threading without driver support is now on for AMD graphics", p => p.RecordersEmulatedListsOn),
        new(DlssAutoExposureOff, "dlssAutoExposure", JsonValueKind.True, JsonValueKind.False, "dlssImprovements",
            "DLSS auto exposure is now off (the new default)",
            "DLSS auto exposure is now off", p => p.UsesDlssAutoExposure),
        new(IdleEffectSkipOn, "engineIdleEffectSkip", JsonValueKind.False, JsonValueKind.True, null,
            "Skip unused effects is now on (the new default)",
            "Skip unused effects is now on", p => p.UsesIdleEffectSkip),
    ];
    /// <summary>Every migration's id, in the order they run.</summary>
    public static IReadOnlyList<string> All { get; } = [.. Migrations.Select(m => m.Id)];

    public static string MarkerPath(string stateRoot) => Path.Combine(stateRoot, FileName);

    /// <summary>Runs the migrations not done in <paramref name="stateRoot"/>, in order; returns those that completed now.
    /// <paramref name="skipPresets"/>: preset names Go back returned at this start (saved by this version). Never throws
    /// for one file: a file that cannot be read as JSON is left as it is (the app reports it when it loads it).</summary>
    public static IReadOnlyList<string> Run(string stateRoot, Action<string>? log = null, IReadOnlyCollection<string>? skipPresets = null)
    {
        var record = Read(stateRoot, log);
        var ran = new List<string>();
        foreach (var migration in Migrations)
        {
            if (record is null) break;
            if (record.Done.Contains(migration.Id)) continue;
            record = RunOne(stateRoot, record, migration, log, skipPresets, out var completed);
            if (completed) ran.Add(migration.Id);
        }
        return ran;
    }

    /// <summary>One migration; the record after it, or null when the record could not be written (nothing more runs this
    /// start).</summary>
    private static Record? RunOne(string stateRoot, Record record, Migration migration, Action<string>? log, IReadOnlyCollection<string>? skipPresets, out bool completed)
    {
        completed = false;
        // Relative paths of the files still to do: those recorded as pending, else every profile file now.
        List<string> todo = record.Pending.TryGetValue(migration.Id, out var pending) ? pending
            : [.. ProfileFiles(stateRoot).Where(f => skipPresets is null || !IsPreset(f, skipPresets))];
        if (!Write(stateRoot, record with { Pending = new(record.Pending) { [migration.Id] = todo } }, log)) return null;
        var left = new List<string>(); var changed = new List<string>();
        foreach (var file in todo)
        {
            try { if (Rewrite(Path.Combine(stateRoot, file), file == "draft.json", migration)) changed.Add(file); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                left.Add(file);
                log?.Invoke($"Profile update ({migration.Id}): {file} could not be written now ({e.Message}); it is tried again at the next start.");
            }
        }
        if (changed.Count > 0) log?.Invoke($"Profile update ({migration.Id}): {migration.Log} in {changed.Count} saved profile file(s): {string.Join(", ", changed)}.");
        var rest = new Dictionary<string, List<string>>(record.Pending);
        if (left.Count > 0)
        {
            rest[migration.Id] = left;
            var waiting = record with { Pending = rest };
            return Write(stateRoot, waiting, log) ? waiting : null;
        }
        rest.Remove(migration.Id);
        var done = new Record([.. record.Done, migration.Id], rest);
        if (!Write(stateRoot, done, log)) return null;
        completed = true;
        return done;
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
        var parts = Migrations.Where(m => m.Effect(applied) != m.Effect(migrated)).Select(m => m.Status).ToList();
        return parts.Count == 0 ? null : string.Join("; ", parts) + (parts.Count == 1 ? "; Launch DCS applies it." : "; Launch DCS applies them.");
    }

    private static bool IsPreset(string file, IReadOnlyCollection<string> names) =>
        file.StartsWith("presets" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)
        && names.Contains(Path.GetFileNameWithoutExtension(file), StringComparer.OrdinalIgnoreCase);

    /// <summary>The draft and every preset file, relative to the state root.</summary>
    private static IEnumerable<string> ProfileFiles(string stateRoot)
    {
        if (File.Exists(Path.Combine(stateRoot, "draft.json"))) yield return "draft.json";
        var presets = Path.Combine(stateRoot, "presets");
        if (Directory.Exists(presets))
            foreach (var file in Directory.EnumerateFiles(presets, "*.json"))
                yield return Path.Combine("presets", Path.GetFileName(file));
    }

    /// <summary>Applies <paramref name="migration"/> to the file (the draft's "profile" object, or a preset's root); true
    /// when it was rewritten. A file that is gone or not JSON, or a profile without the value, is left alone.</summary>
    private static bool Rewrite(string path, bool inDraft, Migration migration)
    {
        if (!File.Exists(path)) return false;
        if (Transform(File.ReadAllText(path), inDraft, migration) is not { } bytes) return false;
        AtomicFile.Write(path, bytes);
        return true;
    }

    /// <summary>The profile with every occurrence of the migration's key at its From value changed (taken out, or set to
    /// To), when the profile has the Requires key; nothing else changes. Null: nothing to change, or not JSON.</summary>
    private static byte[]? Transform(string text, bool inDraft, Migration migration)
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
            if (profile.ValueKind != JsonValueKind.Object || !profile.EnumerateObject().Any(p => Matches(p, migration))) return null;
            if (migration.Requires is { } required && !profile.EnumerateObject().Any(p => p.Name.Equals(required, StringComparison.OrdinalIgnoreCase))) return null;
            using var stream = new MemoryStream();
            using (var writer = new Utf8JsonWriter(stream, new JsonWriterOptions { Indented = true }))
            {
                if (inDraft)
                {
                    writer.WriteStartObject();
                    foreach (var property in root.EnumerateObject())
                        if (property.NameEquals("profile") && property.Value.ValueKind == JsonValueKind.Object) { writer.WritePropertyName(property.Name); WriteProfile(writer, property.Value, migration); }
                        else property.WriteTo(writer);
                    writer.WriteEndObject();
                }
                else WriteProfile(writer, root, migration);
            }
            return stream.ToArray();
        }
    }
    private static bool Matches(JsonProperty p, Migration m) => p.Name.Equals(m.Key, StringComparison.OrdinalIgnoreCase) && p.Value.ValueKind == m.From;
    private static void WriteProfile(Utf8JsonWriter writer, JsonElement profile, Migration migration)
    {
        writer.WriteStartObject();
        foreach (var property in profile.EnumerateObject())
            if (!Matches(property, migration)) property.WriteTo(writer);
            else if (migration.To is { } to) writer.WriteBoolean(property.Name, to == JsonValueKind.True);
        writer.WriteEndObject();
    }

    private sealed record Record(IReadOnlyList<string> Done, Dictionary<string, List<string>> Pending);

    /// <summary>The record; an empty one when there is none; null when it cannot be read now (locked: nothing runs this
    /// start) or is damaged (counts as done, said in the log).</summary>
    private static Record? Read(string stateRoot, Action<string>? log)
    {
        var path = MarkerPath(stateRoot);
        try
        {
            if (!File.Exists(path)) return new([], []);
            using var document = JsonDocument.Parse(File.ReadAllText(path));
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) throw new JsonException("not an object");
            var done = root.TryGetProperty("done", out var d) && d.ValueKind == JsonValueKind.Array
                ? d.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!).ToList() : [];
            var pending = new Dictionary<string, List<string>>(StringComparer.Ordinal);
            if (root.TryGetProperty("pending", out var p) && p.ValueKind == JsonValueKind.Object)
                foreach (var item in p.EnumerateObject().Where(i => i.Value.ValueKind == JsonValueKind.Array))
                    pending[item.Name] = [.. item.Value.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!)];
            return new(done, pending);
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
            AtomicFile.WriteText(MarkerPath(stateRoot), JsonSerializer.Serialize(new { done = record.Done.Distinct().ToArray(), pending = record.Pending }, Indented));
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
