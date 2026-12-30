namespace DcsVr.Core;

/// <summary>
/// What Launch DCS and Live mode compare: the record of the applied profile (<see cref="TransactionJournal"/>) with a new
/// plan, with the files on disk and with the headset and the OpenXR layers as they are now. Nothing here writes, and
/// nothing needs the service: every answer comes from the arguments and the files they name.
/// </summary>
internal static class InstalledComparison
{
    /// <summary>The planned files Live mode never writes, each with what decides it (the owned options.lua settings, a
    /// component's owned INI values, otherwise the bytes): profile.json and pimax-fovea.json are left out (Launch DCS
    /// writes them anyway), as are the live files. <paramref name="ignoreCap"/>: DCS's frame limit (graphics.maxFPS) is
    /// left out (<see cref="FrameCapHolds"/>).</summary>
    internal static Dictionary<string, string> NonLiveSignature(ApplyPlan plan, IReadOnlySet<string> blocked, bool ignoreCap = false) =>
        Signature(plan.Files.Select(f => (f.Path, f.LuaChanges, f.IniValues, IsLaunchFile(f.Path) ? WithoutPanelKeyNames(f.Content) ?? f.Source.Sha256 : f.Source.Sha256)), blocked, ignoreCap);
    internal static Dictionary<string, string> InstalledSignature(TransactionJournal journal, IReadOnlySet<string> blocked, bool ignoreCap = false) =>
        Signature(journal.Entries.Select(e => (e.Path, e.LuaChanges, e.IniValues, IsLaunchFile(e.Path) ? InstalledLaunchFile(e) : e.InstalledSha256)), blocked, ignoreCap);
    private static bool IsLaunchFile(string path) => Path.GetFileName(path).Equals("launch.json", StringComparison.OrdinalIgnoreCase);
    /// <summary>launch.json as Live mode compares it: everything but the panel's names of the in-flight keys
    /// (<see cref="LiveSettings.PanelKeyNames"/>). Null when it does not read.</summary>
    private static string? WithoutPanelKeyNames(byte[] content)
    {
        try
        {
            var launch = JsonData.Deserialize<LaunchConfiguration>(System.Text.Encoding.UTF8.GetString(content));
            return JsonData.Serialize(launch with { Environment = launch.Environment.Where(v => !LiveSettings.PanelKeyNames.Contains(v.Key, StringComparer.OrdinalIgnoreCase)).ToDictionary() });
        }
        catch (Exception e) when (e is System.Text.Json.JsonException or InvalidDataException) { return null; }
    }
    /// <summary>The installed one, read back; its record's hash when the file is gone or was changed.</summary>
    private static string InstalledLaunchFile(JournalEntry entry)
    {
        try { var bytes = File.ReadAllBytes(entry.Path); return Hashing.BytesSha256(bytes) == entry.InstalledSha256 ? WithoutPanelKeyNames(bytes) ?? entry.InstalledSha256 : entry.InstalledSha256; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return entry.InstalledSha256; }
    }

    /// <summary>A live file that could not be written live (<paramref name="blocked"/>) counts like any other file: a
    /// setting that changes it waits (Quad Views' edge blend that also turns Cheeky's edge fade on, for example).</summary>
    private static Dictionary<string, string> Signature(IEnumerable<(string Path, IReadOnlyList<LuaValueChange>? Lua, IReadOnlyDictionary<string, string>? Ini, string Sha)> files, IReadOnlySet<string> blocked, bool ignoreCap = false)
    {
        var skip = new HashSet<string>(LiveSettings.Files.Where(f => !blocked.Contains(f)).Append("profile.json").Append(AppliedFovea.FileName), StringComparer.OrdinalIgnoreCase);
        var result = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (path, lua, ini, sha) in files)
        {
            if (skip.Contains(Path.GetFileName(path))) continue;
            result[Path.GetFullPath(path)] = lua is not null ? string.Join("\n", lua.Where(c => !ignoreCap || c.Path != FrameCapPath).Select(c => c.Path + "=" + LuaLiteral(c.InstalledRaw)).Order(StringComparer.Ordinal))
                : ini is not null ? string.Join("\n", ini.Select(p => p.Key.ToLowerInvariant() + "=" + p.Value).Order(StringComparer.Ordinal)) : sha;
        }
        return result;
    }

    internal static bool SameSignature(Dictionary<string, string> a, Dictionary<string, string> b) => a.Count == b.Count && a.All(p => b.TryGetValue(p.Key, out var v) && v == p.Value);

    /// <summary>An options.lua value as it is compared (<see cref="LuaOptions.NormalizeLiteral"/>); unchanged when it does not read.</summary>
    private static string? LuaLiteral(string raw) { try { return LuaOptions.NormalizeLiteral(raw); } catch (InvalidDataException) { return raw; } }

    /// <summary>The owned options.lua values of DCS's custom IPD (VR.custom_IPD_enable, VR.custom_IPD), planned or installed.</summary>
    internal static string CustomIpdChanges(IEnumerable<IReadOnlyList<LuaValueChange>?> changes) => string.Join("\n", changes.SelectMany(c => c ?? [])
        .Where(c => c.Path.StartsWith("VR.custom_IPD", StringComparison.Ordinal)).Select(c => c.Path + "=" + LuaLiteral(c.InstalledRaw)).Distinct().Order(StringComparer.Ordinal));

    internal const string FrameCapPath = "graphics.maxFPS";

    /// <summary>DCS's frame limit as it started (what the applied profile wrote, else what options.lua has) lets DCS
    /// render what <paramref name="launchDraft"/>'s generated-frame mode asks of it: the refresh rate divided by
    /// <see cref="FramePacing.CapDivider"/>. No limit holds any mode. A lower limit (3X's third of the refresh rate, then
    /// 2X) would hold DCS under the new mode until the next launch, so the mode waits. A refresh rate not known now counts
    /// as the highest one (240 Hz).</summary>
    internal static bool FrameCapHolds(VrProfile launchDraft, TransactionJournal journal, InventorySnapshot inventory)
    {
        var raw = journal.Entries.Where(e => e.LuaChanges is not null).SelectMany(e => e.LuaChanges!).LastOrDefault(c => c.Path == FrameCapPath)?.InstalledRaw
            ?? inventory.DcsSettings.GetValueOrDefault(FrameCapPath);
        if (raw is null) return true;
        if (FramePacing.PositiveNumber(raw) is not { } cap) return false;
        var resolved = HeadsetRefresh.Resolve(launchDraft);
        var needs = (resolved.RefreshUnknown ? 240 : resolved.HeadsetRefreshHz) / FramePacing.CapDivider(launchDraft);
        return cap + 0.01 >= needs;
    }

    /// <summary>DCS's frame limit follows the headset's refresh rate (Match refresh, read from the headset). Why the applied
    /// limit is out of date, or null: the rate changed since, it is known now and was not then, or it is not known now and
    /// the limit of an earlier reading would hold DCS below a headset switched to a higher rate since (DCS then gets the
    /// pilot's own limit back).</summary>
    internal static string? FrameCapOutOfDate(VrProfile draft, TransactionJournal journal, InventorySnapshot inventory)
    {
        if (draft.Desktop) return null;
        var resolved = HeadsetRefresh.Resolve(draft.ForLaunch());
        var set = journal.Entries.Where(e => e.LuaChanges is not null).SelectMany(e => e.LuaChanges!).LastOrDefault(c => c.Path == FrameCapPath)?.InstalledRaw;
        if (FramePacing.RequestedCap(resolved) is not { } wanted) return resolved.RefreshUnknown && set is not null ? "the headset's refresh rate is not known now, so DCS keeps your own frame limit" : null;
        // What the profile wrote, or (when it wrote none) what DCS has now.
        if (FramePacing.PositiveNumber(set ?? inventory.DcsSettings.GetValueOrDefault(FrameCapPath)) is { } had && Math.Abs(had - wanted) <= 0.01) return null;
        return set is null ? "the headset's refresh rate is known now" : "the headset's refresh rate changed";
    }

    /// <summary>The component settings DCS Control generates (not copied files): OFXR, the engine module, Cheeky, the
    /// pupil shift layer and Quad Views.</summary>
    private static readonly string[] GeneratedConfigs = ["ofxr_bridge.ini", "DcsQvCull.ini", "CheekyFoveatedDLSS.ini", "PupilShift.ini", LiveSettings.QuadFile];
    /// <summary>Quad Views' settings hold Pimax Play's focus and cannot be compared with the plan's: Pimax Play's values
    /// cannot be read now (the plan then has the profile's own, and the applied ones stay), or they are newer than the
    /// installed ones (<see cref="ControlService.SyncApplied"/> writes those at launch).</summary>
    private static bool KeepsPimaxFocus(VrProfile draft, TransactionJournal journal)
    {
        if (!PimaxFovea.UsesPimaxPlay(draft)) return false;
        if (PimaxFovea.Resolve(draft) is not { Pimax: not null } now) return true;
        return journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("profile.json", StringComparison.OrdinalIgnoreCase)) is { } profile
            && PimaxFovea.ReadApplied(profile.Path) is { } written && !PimaxFovea.SameFovea(now.Profile, written);
    }

    /// <summary>OFXR's file differs only in the size of the composed picture, which follows Pimax Play's Center Resolution, and
    /// Pimax Play cannot be read now: the installed size stays, as Quad Views' focus does (<see cref="KeepsPimaxFocus"/>).</summary>
    private static bool OnlyUnknownPictureSize(VrProfile draft, FileMutation? wanted, JournalEntry? installed)
    {
        if (wanted is null || installed is null || !PimaxFovea.UsesPimaxPlay(draft) || PimaxFovea.Resolve(draft).Pimax is not null) return false;
        try
        {
            var bytes = File.ReadAllBytes(installed.Path);
            return Hashing.BytesSha256(bytes) == installed.InstalledSha256
                && ConfigurationWriters.WithoutPictureSize(IniFile.Decode(bytes)) == ConfigurationWriters.WithoutPictureSize(IniFile.Decode(wanted.Content));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>
    /// This version's writers would install other component settings for the applied draft than the applied record
    /// holds: an earlier version wrote them, or a new setting's default (read into the older profile.json) reaches the
    /// files. Compared with the hash each journal entry recorded of the bytes it installed, records of 0.5.10 included
    /// (new journal fields would make 0.5.10 refuse baseline.json, and Back to stock DCS after a downgrade must work).
    /// The writers hold no timestamps and their machine-specific content (the DCS folder, the CPU count) is the same at
    /// every launch, so the re-apply happens once: it records the new hashes. The same holds for the component files the
    /// draft copies into place (.dll, and the engine hook .lua): after an app update that changed only those (a fixed OFXR,
    /// Quad Views or engine module build with the same settings), the earlier version's files would otherwise stay in use
    /// until a setting changed. DCS's pixel density, which the engine module's file names, is the pilot's to change in DCS
    /// between two launches. Returns which of them it was; null when <paramref name="plan"/>, the draft planned by this
    /// version, installs what the record holds.
    /// </summary>
    internal static string? WritersReason(VrProfile draft, ApplyPlan plan, TransactionJournal journal)
    {
        var density = false;
        foreach (var name in GeneratedConfigs)
        {
            var wanted = plan.Files.FirstOrDefault(f => Path.GetFileName(f.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            var installed = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            if (wanted is null && installed is null) continue;
            if (name == LiveSettings.QuadFile && KeepsPimaxFocus(draft, journal)) continue;
            if (name == LiveSettings.FlowFile && OnlyUnknownPictureSize(draft, wanted, installed)) continue;
            // Cheeky rewrites its own INI (formatting, calibration): its owned values count there, not the bytes.
            var differs = wanted is null || installed is null || (LiveSettings.SelfWritten(name) && wanted.IniValues is { } want && installed.IniValues is { } have
                ? !LiveSettings.SameNeuralValues(want, have) : wanted.Source.Sha256 != installed.InstalledSha256);
            if (differs || !Path.GetFullPath(wanted!.Path).Equals(Path.GetFullPath(installed!.Path), StringComparison.OrdinalIgnoreCase))
            {
                if (name != LiveSettings.EngineFile || !OnlyDcsPixelDensity(wanted, installed, journal)) return "this version of DCS Control writes updated settings";
                density = true;
            }
        }
        // Copied components, compared by path with what the record says was installed there.
        foreach (var wanted in plan.Files.Where(f => !f.Delete && f.LuaChanges is null && f.IniValues is null
            && (Path.GetExtension(f.Path).Equals(".dll", StringComparison.OrdinalIgnoreCase) || Path.GetExtension(f.Path).Equals(".lua", StringComparison.OrdinalIgnoreCase))))
        {
            var installed = journal.Entries.FirstOrDefault(e => Path.GetFullPath(e.Path).Equals(Path.GetFullPath(wanted.Path), StringComparison.OrdinalIgnoreCase));
            if (installed is null || wanted.Source.Sha256 != installed.InstalledSha256)
                return "this version of DCS Control installs updated components";
        }
        // The pilot's HRTF sets next to the engine module: a set imported, replaced or deleted since the launch.
        static bool IsHrtf(string path) => path.EndsWith(Binaural.HrtfExtension, StringComparison.OrdinalIgnoreCase);
        var wantedSets = plan.Files.Where(f => !f.Delete && IsHrtf(f.Path)).ToArray();
        if (wantedSets.Any(w => journal.Entries.FirstOrDefault(e => !e.Deleted && Path.GetFullPath(e.Path).Equals(Path.GetFullPath(w.Path), StringComparison.OrdinalIgnoreCase)) is not { } set || set.InstalledSha256 != w.Source.Sha256)
            || journal.Entries.Any(e => !e.Deleted && IsHrtf(e.Path) && !wantedSets.Any(w => Path.GetFullPath(w.Path).Equals(Path.GetFullPath(e.Path), StringComparison.OrdinalIgnoreCase))))
            return "your ear profiles changed";
        return density ? "DCS's pixel density was changed in DCS" : null;
    }
    /// <summary>The engine module's file as this version installed it differs from the planned one in [DLSS] DcsPixelDensity
    /// alone (options.lua, VR.pixel_density).</summary>
    private static bool OnlyDcsPixelDensity(FileMutation? wanted, JournalEntry? installed, TransactionJournal journal)
    {
        if (wanted is null || installed is null || journal.AppVersion != ProductInfo.Version || !Path.GetFullPath(wanted.Path).Equals(Path.GetFullPath(installed.Path), StringComparison.OrdinalIgnoreCase)) return false;
        try
        {
            var bytes = File.ReadAllBytes(installed.Path); var plan = IniFile.Decode(wanted.Content);
            return Hashing.BytesSha256(bytes) == installed.InstalledSha256
                && ConfigurationWriters.WithDcsPixelDensity(IniFile.Decode(bytes), IniFile.Parse(plan).GetValueOrDefault(ConfigurationWriters.DcsPixelDensityKey)) == plan;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The DCS environment the applied launch.json holds; null when it cannot be read.</summary>
    internal static IReadOnlyDictionary<string, string>? InstalledEnvironment(TransactionJournal journal)
    {
        try
        {
            return journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("launch.json", StringComparison.OrdinalIgnoreCase)) is { } entry && File.Exists(entry.Path)
                ? new Dictionary<string, string>(JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(entry.Path)).Environment, StringComparer.OrdinalIgnoreCase) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }
    internal static string[] LayerList(IReadOnlyDictionary<string, string>? environment) =>
        environment?.GetValueOrDefault("XR_ENABLE_API_LAYERS") is { Length: > 0 } list ? list.Split(';', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries) : [];

    /// <summary>
    /// Why the OpenXR layers DCS would load differ from the applied launch: which layers, their order, and which registered
    /// layers are turned off for DCS (XR_ENABLE_API_LAYERS, XR_API_LAYER_PATH, every DISABLE_ variable and those in
    /// <paramref name="disableVariables"/>, which a manifest may name as it likes). Null when they are the same. A
    /// registered layer turned on or off in Windows is named; anything else reads as a changed layer list.
    /// </summary>
    internal static string? LayerChange(IReadOnlyDictionary<string, string>? installed, IReadOnlyDictionary<string, string> wanted, IReadOnlyCollection<string>? disableVariables = null)
    {
        static string Value(IReadOnlyDictionary<string, string>? environment, string key) => environment?.GetValueOrDefault(key) ?? "";
        var keys = (installed?.Keys ?? []).Concat(wanted.Keys)
            .Where(k => k.Equals("XR_ENABLE_API_LAYERS", StringComparison.OrdinalIgnoreCase) || k.Equals("XR_API_LAYER_PATH", StringComparison.OrdinalIgnoreCase) || k.StartsWith("DISABLE_", StringComparison.OrdinalIgnoreCase)
                || disableVariables?.Contains(k, StringComparer.OrdinalIgnoreCase) == true)
            .Distinct(StringComparer.OrdinalIgnoreCase);
        if (keys.All(k => Value(installed, k) == Value(wanted, k))) return null;
        var before = LayerList(installed); var after = LayerList(wanted);
        return DescribeRegisteredChange(after.Except(before, StringComparer.OrdinalIgnoreCase), before.Except(after, StringComparer.OrdinalIgnoreCase))
            ?? "the OpenXR layers registered in Windows changed";
    }

    /// <summary>The variables that turn off the registered Quad-Views-Foveated installs, as their manifests name them.</summary>
    internal static string[] OwnQuadViewsVariables(InventorySnapshot inventory) => [.. inventory.Layers.Select(DeploymentPlanner.OwnQuadViewsDisable).OfType<string>()];
    /// <summary>The plan and the record differ in what they write into one of DCS's options (null: they leave it alone).</summary>
    internal static bool OptionDiffers(string option, ApplyPlan plan, TransactionJournal journal)
    {
        string? Written(IEnumerable<IReadOnlyList<LuaValueChange>?> changes) => changes.SelectMany(c => c ?? []).LastOrDefault(c => c.Path == option)?.InstalledRaw.Trim();
        return Written(plan.Files.Select(f => f.LuaChanges)) != Written(journal.Entries.Select(e => e.LuaChanges));
    }

    /// <summary>"Ultraleap hand tracking was turned on in Windows" for the registered layers among <paramref name="on"/> and
    /// <paramref name="off"/> (<see cref="DeploymentPlanner.RegisteredLayerTitle"/>); null when none is one.</summary>
    internal static string? DescribeRegisteredChange(IEnumerable<string> on, IEnumerable<string> off)
    {
        var parts = on.Select(DeploymentPlanner.RegisteredLayerTitle).OfType<string>().Select(t => t + " was turned on in Windows")
            .Concat(off.Select(DeploymentPlanner.RegisteredLayerTitle).OfType<string>().Select(t => t + " was turned off in Windows")).ToArray();
        return parts.Length == 0 ? null : string.Join(" and ", parts);
    }

    /// <summary>The installed profile differs only in owned DCS settings of options.lua: every other check of
    /// <see cref="VerifyInstalled"/> passes.</summary>
    internal static bool LuaDriftOnly(TransactionJournal journal)
    {
        try { VerifyInstalled(journal, ignoreLuaValues: true); return true; }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Text.Json.JsonException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>Every installed file still holds what the profile installed and every external dependency is unchanged;
    /// returns the saved launch configuration. Throws <see cref="IOException"/> naming what changed.</summary>
    /// <param name="ignoreLuaValues">Skip the owned DCS settings of options.lua (the file must still exist).</param>
    internal static LaunchConfiguration VerifyInstalled(TransactionJournal journal, bool ignoreLuaValues = false)
    {
        foreach (var entry in journal.Entries)
        {
            if (!File.Exists(entry.Path)) throw new IOException("An installed file is missing: " + entry.Path + ". If an antivirus removed it (check its quarantine), restore it there and add an exclusion for that folder; Launch DCS writes it again otherwise.");
            if (entry.LuaChanges is { Count: > 0 })
            {
                if (ignoreLuaValues) continue;
                var lua = new LuaOptions(File.ReadAllText(entry.Path));
                if (entry.LuaChanges.Any(change => LuaOptions.NormalizeLiteral(lua.Get(change.Path.Split('.'))) != LuaOptions.NormalizeLiteral(change.InstalledRaw)))
                    throw new IOException("DCS changed the profile's settings in options.lua");
            }
            else if (entry.IniValues is { Count: > 0 })
            {
                // Cheeky rewrites its INI on first start (defaults, float formatting); only owned values matter.
                if (!IniFile.Matches(File.ReadAllText(entry.Path), entry.IniValues))
                    throw new IOException("The profile's component settings changed: " + entry.Path);
            }
            else if (Hashing.FileSha256(entry.Path) != entry.InstalledSha256) throw new IOException("An installed file changed: " + entry.Path);
        }
        var launchEntry = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("launch.json", StringComparison.OrdinalIgnoreCase))
            ?? throw new IOException("The applied profile has no launch.json.");
        var launch = JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(launchEntry.Path));
        foreach (var dependency in launch.Dependencies ?? [])
            if (!File.Exists(dependency.Key) || Hashing.FileSha256(dependency.Key) != dependency.Value)
                throw new IOException("An external runtime, provider or pacing configuration changed: " + dependency.Key);
        foreach (var absent in launch.AbsentDependencies ?? [])
            if (File.Exists(absent)) throw new IOException("A new pacing configuration appeared: " + absent);
        return launch;
    }
}
