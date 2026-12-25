namespace DcsVr.Core;

/// <summary>What Live mode wrote since the launch (live.json in <paramref name="stateRoot"/>): which settings are in effect
/// in the running DCS although the applied profile.json does not have them.</summary>
internal sealed class LiveRecordStore(string stateRoot)
{
    /// <summary>Live mode's record of what it wrote (live.json in the state folder): the live settings whose values in
    /// effect differ from the applied profile.json, for that apply's journal, with each live file's record as it was then
    /// (<see cref="LiveStamps"/>). Launch DCS (a new journal) or anything else that rewrites a live file makes its
    /// values void for that file: then profile.json's values count, as before the record existed.</summary>
    public sealed record LiveRecord(string JournalId, Dictionary<string, string> Values, Dictionary<string, string> Stamps);
    private string FilePath => Path.Combine(stateRoot, "live.json");

    /// <summary>A live file's record in the journal: its installed hash, or for a file its component also writes
    /// (Cheeky), its owned values (Cheeky's own saves change the hash, not those).</summary>
    private static Dictionary<string, string> LiveStamps(TransactionJournal journal)
    {
        var stamps = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var name in LiveSettings.Files)
            if (journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase)) is { } entry)
                stamps[name] = LiveSettings.SelfWritten(name) && entry.IniValues is { } owned
                    ? "ini:" + string.Join("\n", owned.Select(p => p.Key.ToLowerInvariant() + "=" + p.Value).Order(StringComparer.Ordinal)) : entry.InstalledSha256;
        return stamps;
    }

    /// <summary>The settings in effect in the running DCS (as profile JSON): the applied profile.json with the live
    /// settings written since (<see cref="LiveRecord"/>), each only while its files' records are still those it was
    /// written with.</summary>
    public System.Text.Json.Nodes.JsonObject InEffect(AppliedProfile applied)
    {
        var effective = JsonData.ProfileNode(applied.Profile);
        LiveRecord? record;
        try { record = File.Exists(FilePath) ? JsonData.Deserialize<LiveRecord>(File.ReadAllText(FilePath)) : null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidDataException or NotSupportedException) { record = null; }
        if (record?.Values is null || record.Stamps is null || record.JournalId != applied.Journal.Id) return effective;
        var stamps = LiveStamps(applied.Journal);
        foreach (var (name, raw) in record.Values)
        {
            if (LiveSettings.Find(name) is not { } field || !effective.ContainsKey(name)) continue;
            if (!field.In.All(f => record.Stamps.TryGetValue(f, out var then) && stamps.TryGetValue(f, out var now) && then == now)) continue;
            try { effective[name] = System.Text.Json.Nodes.JsonNode.Parse(raw); }
            catch (System.Text.Json.JsonException) { }
        }
        // A record that does not make a valid profile (a setting's type changed in an update) counts for nothing.
        try { JsonData.Deserialize<VrProfile>(effective.ToJsonString()); }
        catch (Exception e) when (e is System.Text.Json.JsonException or InvalidDataException or NotSupportedException) { return JsonData.ProfileNode(applied.Profile); }
        return effective;
    }

    /// <summary>Settings written live since the launch are still in effect (<see cref="InEffect"/> differs from profile.json).</summary>
    public bool ChangesInEffect(AppliedProfile applied) =>
        !System.Text.Json.Nodes.JsonNode.DeepEquals(InEffect(applied), JsonData.ProfileNode(applied.Profile));

    /// <summary>Records <paramref name="effective"/>'s live settings that differ from <paramref name="applied"/>, with the
    /// live files' records of <paramref name="journal"/>.</summary>
    public void Save(VrProfile applied, TransactionJournal journal, System.Text.Json.Nodes.JsonObject effective)
    {
        var profile = JsonData.ProfileNode(applied);
        var values = LiveSettings.Fields.Select(f => f.Name).Where(n => effective.ContainsKey(n) && !System.Text.Json.Nodes.JsonNode.DeepEquals(effective[n], profile[n]))
            .ToDictionary(n => n, n => effective[n]?.ToJsonString() ?? "null", StringComparer.Ordinal);
        try { AtomicFile.WriteText(FilePath, JsonData.Serialize(new LiveRecord(journal.Id, values, LiveStamps(journal)))); }
        // The record only sharpens what the result lists; without it they are counted against profile.json, as before.
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
