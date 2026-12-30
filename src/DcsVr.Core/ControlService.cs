using System.Diagnostics;

namespace DcsVr.Core;

/// <summary>What the app and the CLI do to DCS. This file: the folders, the plan, Apply, profiles. ControlService.Launch.cs:
/// Launch DCS. ControlService.Live.cs: Live mode. ControlService.Restore.cs: Back to stock DCS. ControlService.DcsGuard.cs:
/// refusing while DCS runs. Fields whose initialiser does something stay in this file: across files their order is not
/// fixed.</summary>
public sealed partial class ControlService(string distributionRoot, string stateRoot)
{
    public string DistributionRoot { get; } = Path.GetFullPath(distributionRoot);
    public string StateRoot { get; } = Path.GetFullPath(stateRoot);
    /// <summary>Originals of every path DCS Control wrote, and the applied profile. Journals of earlier versions
    /// (state root\transactions, and copies Windows kept for the app when it ran inside another app's package) are
    /// converted on first use.</summary>
    public OriginalsStore Originals => new(Path.Combine(StateRoot, "originals"), LegacyJournalFolders, OwnHashes);
    /// <summary>The folder DCS's OpenXR loader reads: every profile's layer manifests, layer DLLs and their settings
    /// and logs. State root\managed, unless that path is not plain ASCII (<see cref="LayerLocation"/>).</summary>
    public string ManagedRoot => LayerFolder.Path;
    /// <summary>Where <see cref="ManagedRoot"/> is and why (<see cref="LayerLocation.For"/>); decided once per service.
    /// Settable for tests.</summary>
    public LayerFolder LayerFolder { get => layerFolder ??= LayerLocation.For(StateRoot); init => layerFolder = value; }
    private LayerFolder? layerFolder;
    public string PackageRoot => Path.Combine(DistributionRoot, "packages");
    /// <summary>A file of this name in <see cref="DistributionRoot"/> marks a development distribution: only there may a
    /// frame generation profile fall back to the upstream OFXR package when the fork's DLL is missing. A release never
    /// carries it.</summary>
    public const string DevelopmentMarker = "DCSC_DEV";
    /// <summary>%LOCALAPPDATA%\DcsControl; an installation that already keeps its state in the folder of the app's earlier
    /// name (%LOCALAPPDATA%\DcsVrControl, before it was renamed DCS Control) goes on using it, so its record of original
    /// files and its applied profile stay exactly where Back to stock DCS expects them. A DcsControl folder without a state
    /// of its own does not count then: the engine module makes one in flight for the addresses it found (resolve\).
    /// The same rule stands in native/setup/setup.cpp (StateFolders) and scripts/installer.ps1.</summary>
    public static string DefaultStateRoot => StateRootIn(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData));
    public static string StateRootIn(string localAppData)
    {
        var current = Path.Combine(localAppData, "DcsControl"); var earlier = Path.Combine(localAppData, LegacyStateFolder);
        return Directory.Exists(earlier) && !HoldsState(current) ? earlier : current;
    }
    private static bool HoldsState(string folder)
    {
        try { return Directory.Exists(folder) && Directory.EnumerateFileSystemEntries(folder).Any(e => !Path.GetFileName(e).Equals("resolve", StringComparison.OrdinalIgnoreCase)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return true; }
    }
    /// <summary>The state folder's name before the app was renamed DCS Control.</summary>
    public const string LegacyStateFolder = "DcsVrControl";
    /// <summary>The app's saved copy of the user's DLSS 5 runtime (state root\runtimes).</summary>
    public NeuralRuntimeStore SavedRuntime => new(Path.Combine(StateRoot, "runtimes"));
    /// <summary>The pilot's own HRTF sets for 3D headphone audio (state root\hrtf), imported from SOFA files.</summary>
    public HrtfLibrary Hrtf => new(StateRoot);
    /// <summary>The engine module this installation deploys (its generic HRTF set is a resource in it).</summary>
    public string EnginePayloadPath => Path.Combine(DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
    /// <summary>3D audio has a set to render with: the generic one in this build's engine module, or one of the pilot's own
    /// (<see cref="Binaural.Usable"/>).</summary>
    public bool BinauralAudioUsable() => AssumeGenericHrtf || Binaural.Usable(EnginePayloadPath, Hrtf.List().Count);
    /// <summary>The interface's offline verification: its distribution is the app's build folder, whose engine module may
    /// lack the generic set; it stands for a release, which scripts/build-release.ps1 only builds with the set.</summary>
    public bool AssumeGenericHrtf { get; set; }

    /// <summary>
    /// Journal folders of earlier versions: state root\transactions and, for the default state root, the private copies
    /// Windows keeps when the app was started from inside a packaged app (MSIX virtualizes %LOCALAPPDATA% writes to
    /// %LOCALAPPDATA%\Packages\&lt;package&gt;\LocalCache\Local). Such a copy is a second, divergent set of journals
    /// for the same DCS files, the cause of files "already existing" that no visible journal owned.
    /// </summary>
    private IEnumerable<string> LegacyJournalFolders()
    {
        yield return Path.Combine(StateRoot, "transactions");
        if (!StateRoot.Equals(Path.GetFullPath(DefaultStateRoot), StringComparison.OrdinalIgnoreCase)) yield break;
        var packages = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Packages");
        string[] candidates;
        try { candidates = Directory.Exists(packages) ? Directory.GetDirectories(packages) : []; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { yield break; }
        foreach (var package in candidates)
        {
            foreach (var name in new[] { "DcsControl", LegacyStateFolder })
            {
                var copy = Path.Combine(package, "LocalCache", "Local", name, "transactions");
                if (Directory.Exists(copy)) yield return copy;
            }
        }
    }

    /// <summary>Hashes of the components this distribution installs and of the saved DLSS 5 runtime: an existing file
    /// with these bytes is DCS Control's own, never another program's.</summary>
    private IReadOnlySet<string> OwnHashes()
    {
        var hashes = new HashSet<string>(ComponentHashes(), StringComparer.OrdinalIgnoreCase);
        if (SavedRuntime.Read()?.Sha256 is { } saved) hashes.Add(saved);
        return hashes;
    }
    /// <summary>The distribution's component hashes (its .sha256 files) and every component an earlier version shipped,
    /// read once: the distribution does not change while the app runs (an update starts a new process).</summary>
    private IReadOnlySet<string> ComponentHashes()
    {
        if (componentHashes is { } known) return known;
        var hashes = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var complete = true;
        try
        {
            var components = Path.Combine(DistributionRoot, "components");
            if (Directory.Exists(components))
                foreach (var file in Directory.EnumerateFiles(components, "*.sha256", SearchOption.AllDirectories))
                    if (File.ReadAllText(file).Trim() is { Length: 64 } hash) hashes.Add(hash.ToLowerInvariant());
        }
        // Not kept when a file could not be read: the next call reads them again.
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { complete = false; }
        // Every component an earlier version shipped: its files are ours too, whichever version left them.
        hashes.UnionWith(Leftovers.KnownComponentHashes);
        if (complete) componentHashes = hashes;
        return hashes;
    }
    private IReadOnlySet<string>? componentHashes;

    /// <summary>True when DLSS 5 is on and the profile names no runtime file that exists, so the saved copy is used.</summary>
    public static bool UsesSavedRuntime(VrProfile profile) => profile.NeuralRendering && NamesNoRuntime(profile);
    private static bool NamesNoRuntime(VrProfile profile) => string.IsNullOrWhiteSpace(profile.NeuralRuntimePath) || !File.Exists(profile.NeuralRuntimePath);

    /// <summary>The profile with the saved runtime copy filled in when it has no runtime path of its own (or one that no
    /// longer exists). Profiles keep a null path, meaning "use the saved copy"; only checks and deployment see it filled.</summary>
    public VrProfile ResolveNeuralRuntime(VrProfile profile) => ResolveNeuralRuntime(profile, out _);
    /// <param name="savedSha256">The recorded hash when the resolved file is the saved copy, so deployment can check it.</param>
    public VrProfile ResolveNeuralRuntime(VrProfile profile, out string? savedSha256)
    {
        savedSha256 = null;
        if (!profile.NeuralRendering) return profile;
        var store = SavedRuntime;
        if (UsesSavedRuntime(profile) && store.Current() is { } saved) profile = profile with { NeuralRuntimePath = saved.Path };
        if (!string.IsNullOrWhiteSpace(profile.NeuralRuntimePath) && Path.GetFullPath(profile.NeuralRuntimePath).Equals(store.DllPath, StringComparison.OrdinalIgnoreCase))
            savedSha256 = store.Read()?.Sha256;
        return profile;
    }

    /// <summary>Verifies and saves the selected DLSS 5 runtime as the app's copy (only the latest is kept).</summary>
    public SavedNeuralRuntime RememberNeuralRuntime(string path) => SavedRuntime.Save(path);

    /// <summary>Forgets the saved copy. When the applied profile was installed from it, the file is kept (no longer used
    /// for new drafts) and removed when that profile is restored. Returns true when the file was kept.</summary>
    public bool ForgetNeuralRuntime()
    {
        var inUse = AppliedUsesSavedRuntime();
        SavedRuntime.Forget(keepFile: inUse);
        return inUse;
    }

    /// <summary>The applied profile installed the saved copy's exact bytes as its DLSS 5 runtime.</summary>
    public bool AppliedUsesSavedRuntime()
    {
        if (SavedRuntime.Read() is not { } saved) return false;
        return (Originals.Read() is { State: "applied", Current: { } current } ? current.Entries : null)?
            .Any(e => Path.GetFileName(e.Path).Equals(NeuralRuntimeStore.FileName, StringComparison.OrdinalIgnoreCase) && e.InstalledSha256 == saved.Sha256) == true;
    }

    /// <summary>
    /// Another program's dxgi.dll in DCS's bin folder (ReShade, an overlay) that the profile's loader would set aside
    /// while it is applied: not one of this app's loaders and not the one the applied profile installed. Null when the
    /// profile needs no loader or the file is ours. The pilot is told before Launch, not after.
    /// </summary>
    public ForeignDxgi? ForeignDxgi(VrProfile profile, InventorySnapshot inventory)
    {
        var launch = profile.ForLaunch();
        if (!launch.UsesCheeky || inventory.DcsExecutable is not { } exe || Path.GetDirectoryName(exe) is not { } bin) return null;
        var path = Path.Combine(bin, "dxgi.dll");
        try
        {
            if (!File.Exists(path)) return null;
            var hash = Hashing.FileSha256Cached(path);
            if (IsOurLoader(path, hash)) return null;
            var info = FileVersionInfo.GetVersionInfo(path);
            var product = new[] { info.ProductName, info.FileDescription, info.CompanyName }.FirstOrDefault(n => !string.IsNullOrWhiteSpace(n))?.Trim();
            return new(path, product, hash);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The file the applied profile installed at <paramref name="path"/>, or a component of this version or an earlier
    /// one (its loader outlives a lost record). Not Cheeky's own release loader, ours up to 0.7.8: without a record it may be a
    /// Cheeky the pilot installed by hand.</summary>
    private bool IsOurLoader(string path, string hash) =>
        ReadAppliedProfile()?.Journal.Entries.Any(e => string.Equals(e.Path, path, StringComparison.OrdinalIgnoreCase) && e.InstalledSha256 == hash) == true
        || !Leftovers.UpstreamHashes.Contains(hash) && OwnHashes().Contains(hash);

    /// <summary>ReShade or another program that wraps DCS's graphics from DCS's bin folder (GitHub #50), whatever the
    /// profile: this app's own loader is not one, the pilot's dxgi.dll it chained as dxgi2.dll is. Null when none.</summary>
    public GraphicsAddon? GraphicsAddon(InventorySnapshot inventory)
    {
        if (inventory.DcsExecutable is not { } exe || Path.GetDirectoryName(exe) is not { } bin) return null;
        return GraphicsAddons.Detect(bin, path =>
        {
            try { return IsOurLoader(path, Hashing.FileSha256Cached(path)); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { return false; }
        });
    }

    /// <summary>The one of <see cref="GraphicsAddon"/> that DCS loads with this profile: not a dxgi.dll that Launch DCS sets aside.</summary>
    public GraphicsAddon? LoadedGraphicsAddon(VrProfile profile, InventorySnapshot inventory)
    {
        if (GraphicsAddon(inventory) is not { } addon) return null;
        if (!profile.KeepOtherDxgi && ForeignDxgi(profile, inventory) is { } aside)
            addon = addon with { Files = [.. addon.Files.Where(f => !string.Equals(f, Path.GetFileName(aside.Path), StringComparison.OrdinalIgnoreCase))] };
        return addon.Loads ? addon : null;
    }

    /// <summary>
    /// The pilot's own dxgi.dll to chain after the DLSS 5 loader as bin\dxgi2.dll: the one in bin now, or the one an
    /// earlier apply set aside (its backup). Null when there is none, when chaining is off, or when bin\dxgi2.dll
    /// belongs to another program (it is never replaced for this).
    /// </summary>
    public byte[]? ChainedDxgi(VrProfile profile, InventorySnapshot inventory)
    {
        if (!profile.KeepOtherDxgi || !profile.ForLaunch().UsesCheeky || inventory.DcsExecutable is not { } exe || Path.GetDirectoryName(exe) is not { } bin) return null;
        try
        {
            var originals = Originals.Read().Files;
            OriginalFile? Recorded(string name) => originals.FirstOrDefault(f => string.Equals(Path.GetFullPath(f.Path), Path.GetFullPath(Path.Combine(bin, name)), StringComparison.OrdinalIgnoreCase));
            var second = Path.Combine(bin, "dxgi2.dll");
            if (File.Exists(second) && Recorded("dxgi2.dll") is not { Foreign: false }) return null;
            if (ForeignDxgi(profile, inventory) is { } now) return File.ReadAllBytes(now.Path);
            return Recorded("dxgi.dll") is { Foreign: true, BackupFile: { } backup } ? File.ReadAllBytes(PathPolicy.UnderRoot(Originals.Directory, backup)) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { return null; }
    }

    /// <summary>The plan Launch DCS (or Apply without launching) writes for <paramref name="profile"/>. Read-only. An
    /// applied profile, its files or another program's files never stop it: Apply overwrites them (originals are
    /// backed up the first time a path is written).</summary>
    /// <param name="fovea">Pimax Play's values as already read by the caller (so a stamp it keeps matches the plan);
    /// read now when omitted.</param>
    /// <param name="live">Only for Live mode (<see cref="ApplyLive"/> and its signatures): the copied files are planned
    /// without reading them (<see cref="DeploymentPlanner.Build"/>'s live). The profile, path and reparse-point checks
    /// are the same; Launch, Apply and Preview keep the full verification.</param>
    public ApplyPlan Preview(VrProfile profile, InventorySnapshot inventory, FoveaResolution? fovea = null, bool live = false)
    {
        // A focus area that follows Pimax Play is read now, so the plan holds exactly the values that will be written.
        // profile.json keeps the user's own draft; the converted values go to the provider configuration and pimax-fovea.json.
        var draft = profile;
        // Optimizations only runs none of the VR settings the draft keeps (profile.json still holds them); the refresh
        // rate is the headset's own when it can be read.
        profile = HeadsetRefresh.Resolve(profile.ForLaunch());
        fovea ??= PimaxFovea.ResolveSettled(profile);
        // A fovea the caller resolved from the raw draft carries the draft's other settings: they are made launch-ready
        // again (both steps change nothing a second time).
        profile = HeadsetRefresh.Resolve(fovea.Profile.ForLaunch());
        // Checked and deployed with the saved runtime copy when the draft has no runtime file of its own; profile.json
        // keeps the draft's own (empty) path.
        profile = ResolveNeuralRuntime(profile, out var savedNeuralSha);
        // Off, DLSS 5 is loaded with DCS all the same where that changes nothing else, so it can be turned on in flight.
        if (!profile.NeuralRendering) profile = WithNeuralReady(profile, inventory, live, out savedNeuralSha);
        // Live mode plans the saved copy with its recorded length and hash (SavedRuntime.Read checked the length).
        var savedNeuralLength = live && savedNeuralSha is not null ? SavedRuntime.Read()?.Bytes : null;
        // 3D audio needs a set to render with (the generic one in this build's engine module, or the pilot's own): without
        // one nothing of it is deployed (no Stereo speaker layout, no head pose, no [Audio]). A release always has the generic
        // one; only a -LocalOnly build may lack it. profile.json keeps the pilot's choice.
        if (profile.BinauralAudio && !BinauralAudioUsable()) profile = profile with { BinauralAudio = false };
        var appliedFovea = fovea.Applies ? AppliedFovea.From(profile, fovea.Pimax?.Stamp) : null;
        var errors = ProfileValidation.Validate(profile, inventory).Where(i => i.Severity == IssueSeverity.Error).ToArray();
        if (errors.Length > 0) throw new InvalidDataException(string.Join(Environment.NewLine, errors.Select(i => i.Message)));
        var ownedSettings = inventory.OptionsPath is { } optionsPath ? Originals.OwnedSettings(optionsPath) : null;
        var cache = new ComponentCache(Path.Combine(StateRoot, "cache"));
        cache.RemoveStaleStaging(TimeSpan.FromHours(1));
        var staged = new List<string>();
        try
        {
            var built = Build();
            if (staged.Count == 0) return built;
            // Copied files are read when Apply writes them (FileContent), but a staged extraction goes away below: what the
            // plan copies from one is read into the plan now (and checked against the planned hash).
            bool Staged(string? source) => source is not null && staged.Any(d => source.StartsWith(Path.GetFullPath(d).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase));
            return built with { Files = [.. built.Files.Select(f => Staged(f.Source.SourcePath) ? f with { Source = f.Source.Loaded() } : f)] };
        }
        // Payload bytes from a staged package are copied into the plan, so the verified extraction is no longer needed.
        finally { foreach (var directory in staged) cache.RemoveStaging(directory); }

        ApplyPlan Build()
        {
            string? ofxr = null, cheeky = null, layer = null;
            if (profile.UsesCheeky)
            {
                cheeky = Path.Combine(DistributionRoot, "components/cheeky-focus");
                foreach (var filename in CheekyFiles)
                {
                    var path = PathPolicy.UnderRoot(cheeky, filename);
                    if (!File.Exists(path) || !Matches(path))
                        throw new InvalidDataException("The DLSS 5 and Foveated Super Resolution components are modified or incomplete.");
                }
                layer = Path.Combine(DistributionRoot, "components/CheekyOpenXRLayer.dll");
                if (!Matches(layer)) throw new InvalidDataException("Cheeky layer is modified or incomplete.");
            }
            var quad = Path.Combine(DistributionRoot, "components/quadviews");
            if (profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory))
            {
                foreach (var filename in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
                {
                    var path = Path.Combine(quad, filename);
                    if (!Matches(path)) throw new InvalidDataException("Quad Views provider is modified or incomplete.");
                }
            }
            string? ofxrLayer = null;
            // OFXR for frame generation, or for the in-headset panel or Fast head-turn compensation alone (the fork does both; the upstream package neither).
            if (DeploymentPlanner.LoadsOfxr(profile))
            {
                // OFXR from the djules75 fork (DCS-compatible); see ComponentLocations.
                ofxrLayer = Path.Combine(DistributionRoot, "components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll");
                // Development distributions without the fork build (marked by a DevelopmentMarker file): upstream package for
                // stereo profiles only. Anywhere else a missing fork DLL is an incomplete installation, never a reason to
                // deploy upstream 0.2.1, which deadlocks DCS on its second-thread xrWaitFrame.
                if (!File.Exists(ofxrLayer) && File.Exists(Path.Combine(DistributionRoot, DevelopmentMarker)) && profile.FrameGen != FrameGeneration.Off && profile.QuadViews != QuadProvider.QuadViewsFoveated && File.Exists(Path.Combine(PackageRoot, PackageCatalog.Get("ofxr").ArchiveName)))
                {
                    ofxrLayer = null; ofxr = Import("ofxr");
                }
                else if (!File.Exists(ofxrLayer) || !Matches(ofxrLayer))
                    throw new InvalidDataException("The OFXR layer is modified or incomplete.");
            }
            string? engine = null;
            // Frame generation's cockpit exports or Even lights alone: optional (a distribution without the module flies without them).
            if (profile.UsesEngineModule && (profile.EngineModuleRequired || Directory.Exists(Path.Combine(DistributionRoot, "components/dcsqvcull"))))
            {
                // DCS engine optimizations (native/dcsqvcull), copied to Saved Games\DCS\Scripts.
                engine = Path.Combine(DistributionRoot, "components/dcsqvcull");
                foreach (var filename in profile.UsesCpuOpt ? EngineFiles.Append(ConfigurationWriters.CpuOptDll) : EngineFiles)
                {
                    var path = Path.Combine(engine, filename);
                    if (!File.Exists(path) || !File.Exists(path + ".sha256") || !Matches(path))
                        throw new InvalidDataException("The DCS engine optimizations are modified or incomplete.");
                }
            }
            string? pupilShift = null;
            // 3D audio's head pose alone: optional (a distribution without the layer flies 3D audio without it).
            if (profile.ForLaunch().UsesPerceptionLayer && (profile.ForLaunch().PerceptionLayerRequired || PerceptionLayerPresent))
            {
                pupilShift = Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll");
                if (!File.Exists(pupilShift) || !File.Exists(pupilShift + ".sha256") || !Matches(pupilShift))
                    throw new InvalidDataException("The pupil shift layer is modified or incomplete.");
            }
            return new DeploymentPlanner(new(ofxr, cheeky, layer, quad, ofxrLayer, engine, pupilShift)).Build(profile, inventory, ManagedRoot, draft, appliedFovea, ownedSettings, savedNeuralSha, ChainedDxgi(profile, inventory), ShaderCacheDirectoryFor(inventory.OptionsPath),
                profile.UsesBinauralAudio ? Hrtf.ForDeployment() : null, live, savedNeuralLength);
        }
        // A component is the file its .sha256 names. Live mode writes no component: it takes the .sha256 as it is and
        // reads the component only to plan it (no re-hash of the distribution); Launch and Apply hash it (cached by size
        // and times) as before.
        bool Matches(string path) => live
            ? File.Exists(path) && File.Exists(path + ".sha256")
            : Hashing.FileSha256Cached(path) == File.ReadAllText(path + ".sha256").Trim();
        string Import(string id)
        {
            var package = PackageCatalog.Get(id);
            var directory = cache.Import(package, Path.Combine(PackageRoot, package.ArchiveName));
            staged.Add(directory); return directory;
        }
    }

    internal static readonly string[] EngineFiles = ["DcsQvCull.dll", "DcsQvCullPayload.dll", "DcsQvCull.lua"];

    /// <summary>Writes the plan over whatever is installed (see <see cref="OriginalsStore.Apply"/>). Refused only while a
    /// running DCS could use the files.</summary>
    public OriginalsApply Apply(ApplyPlan plan)
    {
        using var hashes = Hashing.Scope();
        var originals = Originals;
        var recorded = originals.Read().Files.Select(f => f.Path).ToArray();
        EnsureDcsClosed(plan.Files.Select(f => f.Path).Append(plan.Executable).Concat(recorded), ManagedRoot, writes: () => Writes(plan, recorded));
        // An ASCII folder for the layers (LayerLocation): made with its restricted permissions before anything is written
        // into it, and said once in the log of this apply.
        if (LayerFolder.Moved && plan.Files.Any(f => SystemPaths.IsUnderOrSame(Path.GetFullPath(f.Path), ManagedRoot)))
        {
            LayerLocation.Prepare(LayerFolder);
            originals.AppendLog(LayerFolder.Note!);
        }
        KeepMonitorChanges();
        var flightOnly = plan.Files.Any(f => f.LuaChanges?.Any(c => FlightOnlySettings.Contains(c.Path)) == true);
        KeepFlightOnlyChanges(flightOnly);
        var applied = originals.Apply(plan);
        if (!flightOnly) TryDelete(FlightOnlyFlagPath);
        // The engine module's shader cache moved to the state folder: entries an earlier version left in the module's
        // folder follow it, so this update does not start with an empty cache (DCS is closed here).
        // The folder is the one the ini names (this Saved Games variant's own). Not while the module's latest start
        // refused that folder: it then keeps the cache in its own folder, and moving the entries away would lose them.
        if (plan.Files.FirstOrDefault(f => Path.GetFileName(f.Path).Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase)) is { } engineIni
            && IniFile.Parse(IniFile.Decode(engineIni.Content)).GetValueOrDefault("Model.ShaderCacheDir") is { Length: > 0 } cacheDirectory)
        {
            var moduleDirectory = Path.GetDirectoryName(Path.GetFullPath(engineIni.Path))!;
            if (EngineShaderCache.ModuleRefusedIn(moduleDirectory, cacheDirectory) is { } refused)
                originals.AppendLog($"The engine module did not use {cacheDirectory} at its last start ({refused}); its shader variants stay in {EngineShaderCache.ModuleCache(moduleDirectory)}.");
            else
            {
                // Entries of the module's folder, and those a pre-release build kept directly in the shared root (each
                // variant's folder takes them once; the module rechecks every entry's sources before use).
                var moved = EngineShaderCache.Adopt(EngineShaderCache.ModuleCache(moduleDirectory), cacheDirectory)
                    + EngineShaderCache.Adopt(ShaderCacheRoot, cacheDirectory);
                if (moved > 0) originals.AppendLog($"Moved {moved} compiled shader variants of the engine module to {cacheDirectory}.");
            }
        }
        return applied;
    }
    /// <summary>The paths <see cref="Apply"/> changes (<see cref="OriginalsStore.Apply"/>): planned files that do not hold
    /// their bytes already (options.lua is always written) and recorded paths this plan no longer uses (put back).</summary>
    internal static IEnumerable<string> Writes(ApplyPlan plan, IEnumerable<string> recorded)
    {
        var planned = plan.Files.Select(f => Path.GetFullPath(f.Path)).ToHashSet(StringComparer.OrdinalIgnoreCase);
        return plan.Files.Where(f => f.LuaChanges is not null || !OriginalsStore.HoldsAlready(Path.GetFullPath(f.Path), f.Source.Length, f.Source.Sha256)).Select(f => f.Path)
            .Concat(recorded.Where(p => !planned.Contains(Path.GetFullPath(p))));
    }
    /// <summary>The folder that holds the engine module's shader caches (<see cref="EngineShaderCache"/>): in the state
    /// folder, kept by Back to stock DCS.</summary>
    public string ShaderCacheRoot => EngineShaderCache.RootIn(StateRoot);
    /// <summary>The shader cache of the DCS whose options.lua is <paramref name="optionsPath"/>: one folder per Saved
    /// Games variant (DCS, DCS.openbeta), null without one.</summary>
    public string? ShaderCacheDirectoryFor(string? optionsPath) => EngineShaderCache.DirectoryIn(StateRoot, optionsPath);

    public string Describe(ApplyPlan plan) => string.Join(Environment.NewLine, new[]
    {
        plan.Description, $"Launch: {plan.Executable}", "", "Files to apply (originals will be backed up):"
    }.Concat(plan.Files.Select(f => $"{(f.ExpectedSha256 is null ? "+" : "~")} {f.Path}\n    {f.Purpose} · {f.Source.Length.ToString("N0", System.Globalization.CultureInfo.InvariantCulture)} byte"))
     .Concat(new[] { "", "DCS settings to apply:" }).Concat(plan.Files.SelectMany(f => f.LuaChanges ?? []).Select(c => $"{c.Path}: {c.PreviousRaw ?? "absent"} -> {c.InstalledRaw}"))
     .Concat(new[] { "", "Environment for the DCS process only:" }).Concat(plan.LaunchEnvironment.Select(p => $"{p.Key}={p.Value}")));

    /// <param name="profileSource">Where <paramref name="profile"/> came from ("--profile", "applied", "default"), for the reader.</param>
    public string ExportDiagnostic(InventorySnapshot inventory, VrProfile profile, string output, string? profileSource = null)
    {
        var resolved = HeadsetRefresh.Resolve(profile); var pacing = PacingInventory(resolved, inventory);
        var report = new { schemaVersion = 1, version = ProductInfo.Version, inventory, profileSource, profile, cadence = FramePacing.Describe(resolved, pacing), pacingChecks = FramePacing.Checks(resolved, pacing), pipeline = profile.UsesQuadFocus ? "DCS quad views -> mapped focus processing -> software stereo composition -> optional OFXR -> selected runtime" : "Standard profile", issues = ProfileValidation.Validate(ResolveNeuralRuntime(profile), inventory), originals = Originals.Status(), packages = PackageCatalog.All };
        Diagnostics.WriteReport(output, JsonData.Serialize(report), StateRoot, Diagnostics.SavedGamesFromOptions(inventory.OptionsPath));
        return Path.GetFullPath(output);
    }

    /// <summary>The profiles folder of the applied profile, where the record puts it (the layer folder can move in a later
    /// session, LayerLocation); this session's managed root\profiles without one.</summary>
    public string ProfilesFolder()
    {
        try
        {
            if (Originals.ReadCurrent()?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("profile.json", StringComparison.OrdinalIgnoreCase)) is { } saved
                && Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(saved.Path))) is { } folder) return folder;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or System.Text.Json.JsonException or ArgumentException) { }
        return Path.Combine(ManagedRoot, "profiles");
    }

    /// <summary>The applied profile's saved draft (profile.json), the DCS paths it was applied to and the Pimax Play
    /// values written with it. Null when no single profile is applied or its files cannot be read.</summary>
    public AppliedProfile? ReadAppliedProfile()
    {
        try
        {
            if (Originals.Read() is not { State: "applied", Current: { } journal }) return null;
            var live = journal.Entries;
            JournalEntry? Entry(string name) => live.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            if (Entry("profile.json") is not { } saved || !File.Exists(saved.Path)) return null;
            var profile = JsonData.Deserialize<VrProfile>(File.ReadAllText(saved.Path));
            string? executable = null;
            if (Entry("launch.json") is { } launch && File.Exists(launch.Path))
                executable = JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(launch.Path)).Executable;
            var options = live.FirstOrDefault(e => e.LuaChanges is not null && Path.GetFileName(e.Path).Equals("options.lua", StringComparison.OrdinalIgnoreCase))?.Path;
            if (!profile.NeuralRendering && Entry(NeuralRuntimeStore.FileName) is not null) profile = profile with { NeuralStandby = true };
            return new(journal, profile, saved.Path, string.IsNullOrWhiteSpace(executable) ? null : executable, options, PimaxFovea.ReadApplied(saved.Path));
        }
        catch (Exception e) when (e is IOException or System.Text.Json.JsonException or UnauthorizedAccessException or InvalidDataException) { return null; }
    }

    /// <summary>Same settings as the applied draft: id and name only follow the features, as in the interface.</summary>
    public static bool SameDraft(VrProfile draft, VrProfile applied) =>
        JsonData.Serialize(draft with { Id = "", Name = "", NeuralStandby = false }) == JsonData.Serialize(applied with { Id = "", Name = "", NeuralStandby = false });

    /// <summary>The profile properties (camelCase) in which <paramref name="draft"/> differs from <paramref name="applied"/>;
    /// id, name and the values derived from others are left out, as in <see cref="SameDraft"/> and the interface.</summary>
    public static IReadOnlyList<string> ChangedSettings(VrProfile draft, VrProfile applied)
    {
        var a = JsonData.ProfileNode(draft);
        var b = JsonData.ProfileNode(applied);
        string[] derived = ["id", "name", "quadSaccadeLeadMs", "quadSaccadeHoldMs", "quadSaccadeMaxExtend", "depthBoostActiveMax", "neuralEdgeFeather", "boostHelperElevated", "quadFocusAdapter"];
        return [.. a.Select(p => p.Key).Union(b.Select(p => p.Key))
            .Where(k => !derived.Contains(k) && !(k.StartsWith("uses", StringComparison.Ordinal) && k.Length > 4 && char.IsUpper(k[4])))
            .Where(k => !System.Text.Json.Nodes.JsonNode.DeepEquals(a[k], b[k]))];
    }
    /// <summary>The inventory <see cref="FramePacing"/> judges <paramref name="resolved"/> by: with the pilot's own frame limit
    /// while the refresh rate is not known (<see cref="WithOwnFrameCap"/>).</summary>
    public InventorySnapshot PacingInventory(VrProfile resolved, InventorySnapshot inventory) => resolved.RefreshUnknown ? WithOwnFrameCap(inventory) : inventory;
    /// <summary>The inventory with the pilot's own DCS frame limit instead of the one DCS Control installed: what DCS gets
    /// when a profile writes none (<see cref="VrProfile.RefreshUnknown"/>).</summary>
    public InventorySnapshot WithOwnFrameCap(InventorySnapshot inventory)
    {
        if (inventory.OptionsPath is not { } options || Originals.RecordedSettings(options) is not { } owned || !owned.TryGetValue(InstalledComparison.FrameCapPath, out var own)) return inventory;
        var settings = new Dictionary<string, string>(inventory.DcsSettings);
        if (own is null) settings.Remove(InstalledComparison.FrameCapPath); else settings[InstalledComparison.FrameCapPath] = own;
        return inventory with { DcsSettings = settings };
    }

    /// <summary>The Engine page's facts for a draft, from the profile's own rule (GitHub #34): Runs, Engine Optimizations run
    /// in DCS (<see cref="VrProfile.EngineRuns"/>); NothingToRun, on with no part on; ModuleUsed, Launch DCS installs the
    /// module (the planner's condition: frame generation's exports or Even lights alone need the bundled component).</summary>
    public static (bool Runs, bool NothingToRun, bool ModuleUsed) EngineFacts(VrProfile draft, string distributionRoot)
    {
        var launch = draft.ForLaunch();
        return (launch.EngineOptimizations, draft.EngineNothingToRun,
            launch.UsesEngineModule && (launch.EngineModuleRequired || Directory.Exists(Path.Combine(distributionRoot, "components/dcsqvcull"))));
    }
    /// <summary>This copy of DCS Control has the pupil shift layer, which also gives 3D audio the head pose.</summary>
    public bool PerceptionLayerPresent => File.Exists(Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll"));
    /// <summary>For the Quad Views summary on the page (GitHub #65): whether Launch DCS turns off the pilot's own Quad
    /// Views for DCS with this draft (<see cref="DeploymentPlanner.OwnQuadViewsOff(VrProfile, InventorySnapshot, bool)"/>),
    /// and whether one is registered and on in Windows. Cheap: no plan is built.</summary>
    public (bool Off, bool Installed) OwnQuadViews(VrProfile draft, InventorySnapshot inventory) =>
        (DeploymentPlanner.OwnQuadViewsOff(draft, inventory, PerceptionLayerPresent),
         inventory.Layers.Any(l => l.Enabled && l.LibraryExists && string.Equals(l.Name, DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase)));

    private static bool SamePaths(InventorySnapshot inventory, AppliedProfile applied) =>
        SamePath(inventory.DcsExecutable, applied.Executable) && SamePath(inventory.OptionsPath, applied.OptionsPath);

    /// <summary>The same file; an empty side (detected automatically, or a profile that leaves options.lua untouched)
    /// matches anything. The interface compares the DCS paths the same way.</summary>
    public static bool SamePath(string? selected, string? used)
    {
        if (string.IsNullOrWhiteSpace(selected) || string.IsNullOrWhiteSpace(used)) return true;
        try { return Path.GetFullPath(selected.Trim()).TrimEnd('\\').Equals(Path.GetFullPath(used.Trim()).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase); }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException) { return false; }
    }
    public void SaveProfile(VrProfile profile, string path) => AtomicFile.WriteText(path, JsonData.Serialize(profile));
    /// <param name="keepDeveloper">False for a file the interface opens while the current profile has no Developer
    /// options: they and the developer paths are left out (<see cref="VrProfile.ForImport"/>). The CLI keeps them.</param>
    /// <param name="imported">The app's Import: a file an earlier version wrote gets the one-time profile updates
    /// (<see cref="ProfileMigrations.ForImport"/>), said in <paramref name="log"/>.</param>
    /// <param name="current">With <paramref name="imported"/>: the pilot's profile on screen. The file's OpenXR runtime
    /// file, DLSS 5 runtime file, alternative Quad Views provider and developer payload stay only where this profile has
    /// the same path (<see cref="VrProfile.WithoutForeignPaths"/>); the names of the ones left out go to
    /// <paramref name="left"/> and <paramref name="log"/>.</param>
    /// <param name="keepErrors">A preset of the pilot's: opened with the errors Checks lists, as the draft is
    /// (<see cref="DraftStore.Load"/>), so they can be put right. Launch DCS has its own check.</param>
    public VrProfile LoadProfile(string path, bool keepDeveloper = true, bool imported = false, Action<string>? log = null, VrProfile? current = null, ICollection<string>? left = null, bool keepErrors = false)
    {
        // Settled exactly like the interface's feature checklist, so a combination it fixes by itself is not an error here.
        VrProfile loaded;
        var text = File.ReadAllText(path);
        if (imported) text = ProfileMigrations.ForImport(text, File.GetLastWriteTimeUtc(path), log);
        try { loaded = JsonData.Deserialize<VrProfile>(text); }
        // A report, another app's JSON or a profile from a newer version: say so instead of a serializer message.
        catch (System.Text.Json.JsonException e) { throw new InvalidDataException($"This is not a DCS Control profile, or it was saved by a newer version of DCS Control. ({e.Message})", e); }
        if (imported)
        {
            var leftOut = new List<string>();
            loaded = loaded.WithoutForeignPaths(current, leftOut);
            foreach (var name in leftOut) left?.Add(name);
            if (leftOut.Count > 0) log?.Invoke("Import: not taken from the file, to be selected on this PC: " + string.Join(", ", leftOut));
        }
        var p = ProfileValidation.ResolveFeatures(loaded.ForImport(keepDeveloper));
        if (keepErrors) return p.SchemaVersion == 1 ? p : throw new InvalidDataException("Unsupported profile version.");
        // A missing or wrong DLSS 5 runtime file is shown on the Checks list instead of blocking the load, so the profile
        // can be opened and the file chosen again on the DLSS page.
        var errors = ProfileValidation.Validate(p, checkRuntimeIdentity: false).Where(i => i.Severity == IssueSeverity.Error && i.Code is not ("neural-runtime" or "neural-runtime-identity")).ToArray();
        if (errors.Length > 0) throw new InvalidDataException(string.Join("\n", errors.Select(e => e.Message)));
        return p;
    }
}
