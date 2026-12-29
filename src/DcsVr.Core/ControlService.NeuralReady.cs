namespace DcsVr.Core;

/// <summary>DLSS 5 off but loaded with DCS, so the key and the page's switch turn it on in flight.</summary>
public sealed partial class ControlService
{
    private static readonly string[] CheekyFiles = ["dxgi.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll"];

    /// <summary><paramref name="profile"/>, with DLSS 5 off, as it is launched: with DLSS 5 loaded
    /// (<see cref="VrProfile.NeuralStandby"/>) when its file is there and works, and loading it asks nothing else of the
    /// pilot: no other value in DCS's options, no other Quad Views, no other program's file set aside, no new warning.
    /// Never an error: when something is missing, DLSS 5 is just not loaded, as before.</summary>
    private VrProfile WithNeuralReady(VrProfile profile, InventorySnapshot inventory, bool live, out string? savedSha256)
    {
        savedSha256 = null;
        var off = profile with { NeuralStandby = false };
        // Foveated Super Resolution alone runs without DLSS 5's DX12 path: loading that would change how it runs.
        if (off.Desktop || off.UsesFoveatedDlss) return off;
        try
        {
            var on = ProfileValidation.ResolveFeatures(ResolveNeuralRuntime(off with { NeuralRendering = true }, out var saved));
            if (string.IsNullOrWhiteSpace(on.NeuralRuntimePath) || ProfileValidation.IsRemotePath(on.NeuralRuntimePath.Trim()) || on.QuadViews != off.QuadViews
                || !LeavesDcsAsItIs(off, on, inventory) || BringsWarnings(off, on, inventory) || OtherDxgi(on, inventory)
                || !live && ServerHoldsBin() || !CheekyComplete(live) || !live && !Verified(on.NeuralRuntimePath, saved)) return off;
            savedSha256 = saved;
            return off with { NeuralStandby = true, NeuralRuntimePath = on.NeuralRuntimePath };
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return off; }
    }

    /// <summary><paramref name="draft"/> as Live mode plans it while DCS runs with DLSS 5 loaded: on or off as it started. What
    /// the pilot changed since because DLSS 5 is off (its file forgotten, its key given to another feature) stops no other
    /// live change: the file is then the installed one, and a key it does not use now counts for nothing.</summary>
    private VrProfile AsLoaded(VrProfile draft, VrProfile applied, TransactionJournal journal) => ProfileValidation.ResolveFeatures(draft with
    {
        NeuralRendering = applied.NeuralRendering,
        NeuralToggleKey = draft.NeuralRendering ? draft.NeuralToggleKey : "Off",
        NeuralRuntimePath = NamesNoRuntime(draft) && SavedRuntime.Current() is null
            ? journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(NeuralRuntimeStore.FileName, StringComparison.OrdinalIgnoreCase))?.Path ?? draft.NeuralRuntimePath
            : draft.NeuralRuntimePath
    });

    /// <summary>The pilot's own DCS options already are what DLSS 5 needs (one DCS Control set for the applied profile counts
    /// as the pilot's recorded value, so it still goes back), and no other layer is loaded or left out for it.</summary>
    private bool LeavesDcsAsItIs(VrProfile off, VrProfile on, InventorySnapshot inventory)
    {
        var owned = inventory.OptionsPath is { } options ? Originals.OwnedSettings(options) : null;
        string? Own(string key) => (owned is not null && owned.TryGetValue(key, out var original) ? original : inventory.DcsSettings.GetValueOrDefault(key))?.Trim().Trim('"', '\'');
        return "DLSS".Equals(Own("graphics.Upscaling"), StringComparison.OrdinalIgnoreCase)
            && (off.QuadViews != QuadProvider.None || Own("VR.openxr_quadView") != "true" && !VectorXr.RunsQuadViews(off, inventory))
            && GazeBridge.Required(on) == GazeBridge.Required(off);
    }

    /// <summary>The checks say something about this profile with DLSS 5 on that they do not say with it off.</summary>
    private static bool BringsWarnings(VrProfile off, VrProfile on, InventorySnapshot inventory)
    {
        var closed = inventory with { DcsRunning = false };
        var known = ProfileValidation.Validate(off, closed).Select(i => i.Code).ToHashSet(StringComparer.Ordinal);
        return ProfileValidation.Validate(on, closed).Any(i => i.Severity != IssueSeverity.Info && !known.Contains(i.Code));
    }

    /// <summary>Another program's dxgi.dll is in DCS's bin folder, or was set aside for DLSS 5 and goes back.</summary>
    private bool OtherDxgi(VrProfile on, InventorySnapshot inventory) => ForeignDxgi(on, inventory) is not null
        || Originals.Read().Files.Any(f => f.Foreign && Path.GetFileName(f.Path).Equals("dxgi.dll", StringComparison.OrdinalIgnoreCase));

    /// <summary>A DCS server is running and DLSS 5 is not installed yet: writing it into DCS's bin folder would stop the launch
    /// until the server is closed. It is loaded at a launch without the server.</summary>
    private bool ServerHoldsBin() => DcsProcess.RunningHelpers().Count > 0
        && Originals.ReadCurrent()?.Entries.Any(e => Path.GetFileName(e.Path).Equals(NeuralRuntimeStore.FileName, StringComparison.OrdinalIgnoreCase)) != true;

    /// <summary>This distribution has DLSS 5's components. Live mode writes none of them and does not hash them.</summary>
    private bool CheekyComplete(bool live) => CheekyFiles.Select(f => PathPolicy.UnderRoot(Path.Combine(DistributionRoot, "components/cheeky-focus"), f))
        .Append(Path.Combine(DistributionRoot, "components/CheekyOpenXRLayer.dll"))
        .All(path => File.Exists(path) && File.Exists(path + ".sha256") && (live || Hashing.FileSha256Cached(path) == File.ReadAllText(path + ".sha256").Trim()));

    /// <summary>The plan's own checks of the DLSS 5 file (<see cref="DeploymentPlanner.Build"/>), made here first so a file that
    /// fails them never stops a launch with DLSS 5 off. Both are cached by content.</summary>
    private static bool Verified(string path, string? savedSha256) =>
        savedSha256 is null ? NativeBinary.VerifyNeuralRuntimeFile(path, allowModified: true) is not null
            : Hashing.FileSha256Cached(path) == savedSha256 && NativeBinary.VerifyNeuralRuntimeFile(path, allowModified: true).Sha256 == savedSha256;
}
