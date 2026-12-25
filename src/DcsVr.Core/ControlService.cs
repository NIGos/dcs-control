using System.Diagnostics;
using System.Text;

namespace DcsVr.Core;

public sealed class ControlService(string distributionRoot, string stateRoot)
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
    /// files and its applied profile stay exactly where Back to stock DCS expects them.</summary>
    public static string DefaultStateRoot => StateRootIn(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData));
    public static string StateRootIn(string localAppData)
    {
        var current = Path.Combine(localAppData, "DcsControl"); var earlier = Path.Combine(localAppData, LegacyStateFolder);
        return !Directory.Exists(current) && Directory.Exists(earlier) ? earlier : current;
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

    /// <summary>DCS Control's files in DCS's bin folders and in Saved Games that the record of originals does not list (the
    /// record was lost: a reinstalled Windows, a cleaned %LOCALAPPDATA%). Looks only in the DCS of
    /// <paramref name="dcsExecutable"/> (bin and bin-mt) and the Saved Games DCS folder of <paramref name="optionsPath"/>
    /// (…\Config\options.lua), and in those of the applied profile; never in folders found otherwise, so a service on
    /// another state folder (tests, the interface check) cannot touch the pilot's real install. Back to stock DCS removes
    /// them.</summary>
    public IReadOnlyList<LeftoverFile> LeftoverFiles(string? dcsExecutable, string? optionsPath)
    {
        // A damaged record lists nothing: every DCS Control file found by its bytes counts (Back to stock DCS removes them).
        OriginalsBaseline? baseline;
        try { baseline = Originals.Read(); } catch (OriginalsDamagedException) { baseline = null; }
        var applied = baseline?.Current is null ? null : ReadAppliedProfile();
        static string? Up(string? path, int levels)
        {
            if (string.IsNullOrWhiteSpace(path)) return null;
            var result = Path.GetFullPath(path);
            for (var i = 0; i < levels && result is not null; i++) result = Path.GetDirectoryName(result);
            return result;
        }
        var bins = new[] { dcsExecutable, applied?.Executable }.Select(e => Up(e, 2)).OfType<string>()
            .SelectMany(root => new[] { Path.Combine(root, "bin"), Path.Combine(root, "bin-mt") });
        var savedGames = new[] { optionsPath, applied?.OptionsPath }.Select(o => Up(o, 2)).OfType<string>();
        return Leftovers.Find(bins, savedGames, OwnHashes(), baseline?.Files.Select(f => f.Path) ?? []);
    }

    /// <summary>True when DLSS 5 is on and the profile names no runtime file that exists, so the saved copy is used.</summary>
    public static bool UsesSavedRuntime(VrProfile profile) =>
        profile.NeuralRendering && (string.IsNullOrWhiteSpace(profile.NeuralRuntimePath) || !File.Exists(profile.NeuralRuntimePath));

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

    /// <summary>One of this app's DLSS 5 loaders, or the file the applied profile installed at <paramref name="path"/>.</summary>
    private bool IsOurLoader(string path, string hash)
    {
        var ours = new[] { "components/cheeky/dxgi.dll", "components/cheeky-focus/dxgi.dll" }.Select(p => Path.Combine(DistributionRoot, p)).Where(File.Exists).Select(Hashing.FileSha256Cached);
        var installed = ReadAppliedProfile()?.Journal.Entries.Any(e => string.Equals(e.Path, path, StringComparison.OrdinalIgnoreCase) && e.InstalledSha256 == hash) == true;
        return installed || ours.Contains(hash, StringComparer.OrdinalIgnoreCase);
    }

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
                if (!profile.UsesOwnCheeky)
                {
                    // Foveated Super Resolution alone: upstream Cheeky 0.5.4's host, extracted at build time from the pinned
                    // archive, its runtime with one shader corrected (scripts/cheeky-stereo-runtime.py), and DCS Control's
                    // build of its dxgi.dll loader (GitHub #80).
                    cheeky = Path.Combine(DistributionRoot, "components/cheeky");
                    foreach (var filename in new[] { "dxgi.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll" })
                    {
                        var path = PathPolicy.UnderRoot(cheeky, filename);
                        if (!File.Exists(path) || !Matches(path))
                            throw new InvalidDataException("The Cheeky components are modified or incomplete.");
                    }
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
            string? focus = null;
            if (profile.UsesOwnCheeky)
            {
                focus = Path.Combine(DistributionRoot, "components/cheeky-focus");
                foreach (var filename in new[] { "dxgi.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll" })
                {
                    var path = PathPolicy.UnderRoot(focus, filename);
                    if (!Matches(path))
                        throw new InvalidDataException("The DLSS 5 components are modified or incomplete.");
                }
            }
            string? ofxrLayer = null;
            // OFXR for frame generation, or for the in-headset panel alone (the fork draws it; the upstream package has none).
            if (profile.FrameGen != FrameGeneration.Off || profile.UsesHeadsetPanel)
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
            if (profile.ForLaunch().UsesPerceptionLayer && (profile.ForLaunch().PerceptionLayerRequired || File.Exists(Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll"))))
            {
                pupilShift = Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll");
                if (!File.Exists(pupilShift) || !File.Exists(pupilShift + ".sha256") || !Matches(pupilShift))
                    throw new InvalidDataException("The pupil shift layer is modified or incomplete.");
            }
            return new DeploymentPlanner(new(ofxr, cheeky, layer, quad, focus, ofxrLayer, engine, pupilShift)).Build(profile, inventory, ManagedRoot, draft, appliedFovea, ownedSettings, savedNeuralSha, ChainedDxgi(profile, inventory), ShaderCacheDirectoryFor(inventory.OptionsPath),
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
        var applied = originals.Apply(plan);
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
    /// <summary>Back to stock DCS: every path DCS Control changed goes back to what was there before it first wrote
    /// it, whatever it holds now (owned options.lua settings only, other edits kept). Refused only while DCS runs.</summary>
    /// <param name="dcsExecutable">The DCS the app shows (detected or chosen) and <paramref name="optionsPath"/> its
    /// options.lua: that install and Saved Games folder are also searched for DCS Control's files the record does not
    /// list (<see cref="LeftoverFiles"/>), which are removed once every recorded path is back.</param>
    public RestoreResult RestoreOriginals(string? dcsExecutable = null, string? optionsPath = null)
    {
        var originals = Originals;
        OriginalsDamagedException? damaged = null;
        IEnumerable<string> recorded;
        try { recorded = originals.Read().Files.Select(f => f.Path).ToArray(); } catch (OriginalsDamagedException e) { damaged = e; recorded = []; }
        var leftoverPaths = LeftoverFiles(dcsExecutable, optionsPath).Select(f => f.Path).ToArray();
        // Everything recorded and every leftover goes back or away: all of it is written.
        EnsureDcsClosed(recorded.Concat(leftoverPaths).Append(ManagedRoot), ManagedRoot, writes: () => recorded.Concat(leftoverPaths));
        if (damaged is not null) return RestoreWithDamagedRecord(originals, damaged, dcsExecutable, optionsPath);
        // A file held now is reported by the restore below, which then stays incomplete; the flag stays with it.
        try { KeepMonitorChanges(); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { originals.AppendLog("Settings changed during a Launch in 2D could not be read: " + e.Message); }
        // The folders in use now: a recorded path whose own folder was renamed or moved since is looked for there.
        var config = string.IsNullOrWhiteSpace(optionsPath) ? null : Path.GetDirectoryName(Path.GetFullPath(optionsPath));
        var savedGames = config is null ? null : Path.GetDirectoryName(config);
        var result = originals.RestoreOriginals(new[] { string.IsNullOrWhiteSpace(dcsExecutable) ? null : Path.GetDirectoryName(Path.GetFullPath(dcsExecutable)), config, savedGames is null ? null : Path.Combine(savedGames, "Scripts") }.OfType<string>());
        if (result.Complete) TryDelete(MonitorFlagPath);
        if (result.Complete && LeftoverFiles(dcsExecutable, optionsPath) is { Count: > 0 } leftovers)
        {
            RemoveInterruptedWrites(leftovers);
            var problems = Leftovers.Remove(leftovers, originals.AppendLog);
            originals.AppendLog($"Removed {leftovers.Count - problems.Count} of {leftovers.Count} DCS Control files the record did not list.");
            if (problems.Count > 0) result = result with { Complete = false, Conflicts = [.. result.Conflicts, .. problems] };
        }
        // A saved runtime copy forgotten while this profile was applied is deleted once nothing installed uses it.
        if (result.Complete && !AppliedUsesSavedRuntime())
            try { SavedRuntime.RemoveForgotten(); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        // DCS is back to stock either way; a layer folder that could not go is said in the result (still complete).
        if (result.Complete && RemoveUnusedLayerFolder(originals, recorded) is { } kept) result = result with { Conflicts = [.. result.Conflicts, kept] };
        return result;
    }
    /// <summary>The ASCII layer folder in ProgramData goes with Back to stock DCS once the record lists nothing in it (the
    /// usual folder in the state root stays, as always): this session's, and one an earlier session used that the record
    /// named before the restore (<paramref name="recordedBefore"/>; the folder is chosen again in every session). Returns
    /// why a folder stayed when it should have gone (also logged).</summary>
    private string? RemoveUnusedLayerFolder(OriginalsStore originals, IEnumerable<string>? recordedBefore = null)
    {
        IEnumerable<string> recorded;
        try { recorded = originals.Read().Files.Select(f => f.Path).ToArray(); } catch (OriginalsDamagedException) { return null; }
        var folders = new[] { LayerFolder }.Concat(LayerLocation.RecordedProgramData(recordedBefore ?? []))
            .DistinctBy(f => Path.TrimEndingDirectorySeparator(Path.GetFullPath(f.Path)), StringComparer.OrdinalIgnoreCase);
        string? kept = null;
        foreach (var folder in folders)
            if (LayerLocation.RemoveUnused(folder, recorded, why => kept = why)) originals.AppendLog("Removed " + folder.Path + ", the OpenXR layer folder for DCS.");
        if (kept is not null) originals.AppendLog(kept);
        return kept;
    }
    /// <summary>Temporary files of interrupted writes go from the folders of DCS Control's files that are about to be
    /// removed, so the folders it created end up empty.</summary>
    private static void RemoveInterruptedWrites(IEnumerable<LeftoverFile> leftovers)
    {
        foreach (var folder in leftovers.Select(f => Path.GetDirectoryName(f.Path)).OfType<string>().Distinct(StringComparer.OrdinalIgnoreCase)) OriginalsStore.RemoveInterruptedWrites(folder);
    }
    /// <summary>Back to stock DCS when the record of originals cannot be read: nothing is guessed from it. DCS Control's own
    /// files (known by their bytes) are removed from the DCS shown and its Saved Games folder, then the damaged record is
    /// set aside and a new one starts. DCS settings in options.lua and other programs' files it had replaced cannot be put
    /// back; the result says so. A newer version's record is left alone.</summary>
    private RestoreResult RestoreWithDamagedRecord(OriginalsStore originals, OriginalsDamagedException damaged, string? dcsExecutable, string? optionsPath)
    {
        originals.AppendLog("Back to stock DCS with an unreadable record of originals: " + damaged.Detail);
        if (damaged.Newer) return new(false, [damaged.Message]);
        var leftovers = LeftoverFiles(dcsExecutable, optionsPath);
        RemoveInterruptedWrites(leftovers);
        var problems = Leftovers.Remove(leftovers, originals.AppendLog);
        originals.AppendLog($"Removed {leftovers.Count - problems.Count} of {leftovers.Count} DCS Control files found by their contents.");
        if (problems.Count > 0) return new(false, ["The record of original files is damaged. Some of DCS Control's files could not be removed:", .. problems]);
        var kept = originals.SetAsideDamaged();
        var keptLayers = RemoveUnusedLayerFolder(originals);
        return new(true, [$"The record of original files was damaged, so only DCS Control's own files were removed ({(leftovers.Count == 0 ? "none were found in DCS" : leftovers.Count == 1 ? "1 file" : leftovers.Count + " files")}). DCS settings it changed in options.lua and other programs' files it replaced were not put back: check them in DCS.",
            kept is null ? "The record reads again." : "The damaged record and the saved originals are kept in " + Path.GetDirectoryName(kept) + " (" + Path.GetFileName(kept) + "); a new record starts.", .. keptLayers is null ? Array.Empty<string>() : [keptLayers]]);
    }
    /// <summary>Refuses while a running DCS could use the files involved: anything in that DCS's install, in the
    /// Saved Games DCS folders (the known folder, which may be redirected, and the default location), or in the
    /// app's managed folder under %LOCALAPPDATA%. Paths are compared in canonical form, so junctions, symbolic
    /// links, 8.3 names and moved installs are seen through. Without paths, or when a running DCS's location can't be
    /// read, any DCS blocks. <paramref name="binHelpers"/>: DCS_updater.exe of the same install blocks too (an update or
    /// repair is changing that install). DCS_server.exe of the same install blocks only an action that writes into its
    /// bin folder (<paramref name="writes"/>: the paths the action changes, read only while a server runs); launching DCS
    /// next to it, or writing elsewhere, goes ahead. A DCS.exe started as a dedicated server (--server or --norender,
    /// GitHub #62) is such a server, not a running DCS; a write into its Saved Games folder (the -w one, else the install's
    /// default, the pilot's own) waits too.</summary>
    public static void EnsureDcsClosed(IEnumerable<string>? paths = null, string? managedRoot = null, bool binHelpers = true, Func<IEnumerable<string>>? writes = null)
    {
        var running = DcsProcess.Running();
        var helpers = binHelpers ? DcsProcess.RunningHelpers() : [];
        if (running.Count == 0 && helpers.Count == 0) return;
        var targets = paths?.Where(p => !string.IsNullOrEmpty(p)).Select(SystemPaths.Canonical).ToArray();
        string[]? written = null;
        foreach (var helper in helpers)
        {
            string? install = null;
            try { if (helper.ImagePath is { } image) install = Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(image))); }
            catch (Exception e) when (e is ArgumentException or IOException) { }
            if (helper.Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase))
            {
                // An update or repair of the same install: its files are about to change.
                if (targets is null || install is null || targets.Any(t => SystemPaths.IsUnderOrSame(t, install)))
                    throw new InvalidOperationException(DcsProcess.HelperMessage(helper));
                continue;
            }
            // The dedicated server holds files of its bin folder open: only a write there waits for it. Where it runs
            // unknown: any write into a folder named bin.
            written ??= writes is null ? [] : writes().Where(p => !string.IsNullOrEmpty(p)).Select(SystemPaths.Canonical).ToArray();
            if (written.Any(w => install is null ? InBinFolder(w) : SystemPaths.IsUnderOrSame(w, Path.Combine(install, "bin"))))
                throw new InvalidOperationException(DcsProcess.HelperMessage(helper));
            // A DCS.exe server started with -w uses that Saved Games folder (GitHub #62): a write there waits for it too.
            // Another folder (the pilot's own) does not. Without -w it uses the install's default folder (Saved Games\DCS,
            // or DCS.<variant> from dcs_variant.txt), the pilot's own: a write there waits as well.
            var serverFolder = helper.SavedGames is { } folderName ? SavedGamesFolder(folderName)
                : helper.Name.Equals(DcsProcess.ServerName, StringComparison.OrdinalIgnoreCase) ? WindowsInventory.DcsVariantFolder(install) ?? "DCS" : null;
            if (serverFolder is { } name)
            {
                var folders = SystemPaths.SavedGamesCandidates().Select(root => SystemPaths.Canonical(Path.Combine(root, name))).ToArray();
                if (written.Any(w => folders.Any(folder => SystemPaths.IsUnderOrSame(w, folder))))
                    throw new InvalidOperationException(DcsProcess.SavedGamesMessage(helper with { SavedGames = name }));
            }
        }
        if (running.Count == 0) return;
        var savedGames = SystemPaths.SavedGamesCandidates();
        var managed = managedRoot ?? LayerLocation.For(DefaultStateRoot).Path;
        foreach (var dcs in running)
        {
            string? root = null;
            try { if (dcs.ImagePath is { } image) root = Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(image))); }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException or IOException) { }
            if (targets is null || root is null || targets.Any(t => UsedByRunningDcs(t, root, savedGames, managed)))
                throw new InvalidOperationException("Close DCS before applying or restoring the profile.");
        }
    }

    /// <summary>A -w value as one folder name under Saved Games; null when it is not a plain name.</summary>
    private static string? SavedGamesFolder(string value)
    {
        var name = value.Trim().TrimEnd('\\', '/');
        return name.Length == 0 || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || name is "." or ".." ? null : name;
    }

    private static bool InBinFolder(string path) =>
        Path.GetDirectoryName(path)?.Split(Path.DirectorySeparatorChar).Any(part => part.Equals("bin", StringComparison.OrdinalIgnoreCase)) == true;

    /// <summary>True when <paramref name="target"/> may be in use by a DCS installed at <paramref name="dcsRoot"/>: inside
    /// that install, inside a Saved Games\DCS* folder, or inside the managed component folder. Compares canonical paths.</summary>
    internal static bool UsedByRunningDcs(string target, string dcsRoot, IReadOnlyList<string> savedGames, string managedRoot)
    {
        var path = SystemPaths.Canonical(target);
        if (SystemPaths.IsUnderOrSame(path, dcsRoot) || SystemPaths.IsUnderOrSame(path, managedRoot)) return true;
        foreach (var folder in savedGames)
        {
            var canonical = SystemPaths.Canonical(folder);
            if (SystemPaths.IsUnderOrSame(path, canonical) && Path.GetRelativePath(canonical, path).StartsWith("DCS", StringComparison.OrdinalIgnoreCase)) return true;
        }
        return false;
    }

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

    /// <summary>
    /// The launch's bookkeeping, for the app's Launch DCS and the CLI's <c>launch</c> alike: app.log's "DCS launch:" line
    /// (Configured vs ran reads it) and, in VR, the headset software of this flight (the next report flags a new Pimax Play
    /// or runtime). Launch in 2D writes its marked line only: a flight on the monitor says nothing about the headset.
    /// </summary>
    /// <param name="log">Writes one app.log line (the app's AppLog, or <see cref="Diagnostics.AppendAppLog"/>).</param>
    public void RecordLaunch(bool in2D, InventorySnapshot inventory, VrProfile profile, Action<string> log)
    {
        if (in2D) { log("DCS launch: " + Diagnostics.LaunchIn2DNote); return; }
        var now = HeadsetRuntime.Read(inventory.PimaxVersion, inventory.ActiveRuntime, HeadsetRefresh.PimaxRuntimeFolder, StateRoot, profile.Runtime, profile.OnSteamVrHeadset);
        log("DCS launch: " + now.Line);
        HeadsetRuntime.RememberFlight(now, StateRoot);
    }

    private Process Start(ProcessStartInfo start, bool in2D, out string? boostNote)
    {
        // Each DCS start writes a new OFXR flight log (up to twice its size cap); only the latest ones are kept.
        var profiles = ProfilesFolder();
        LastFlight.PruneOfxrLogs(profiles);
        // With the flight log on, the smooth cursor also leaves diagnostic captures next to it at each start.
        LastFlight.PruneCursorCaptures(profiles);
        CheekyTempLogs.Prune();  // Cheeky's per-process startup logs in %TEMP%: the newest 10 stay
        // The NVIDIA driver's profiles (MFAA, the forced DLSS preset) are read now, not while DCS starts: the checks in
        // flight answer from this read.
        // A failed read never stops the launch (closing audit V m3): the checks then read the driver as before.
        try { NvidiaSettings.Prefetch(); }
        catch (Exception e) when (e is not OutOfMemoryException) { Originals.AppendLog("NVIDIA settings not read before the launch: " + e.Message); }
        // A boost helper of the flight before that still waits for its DCS (or for DCS to restart itself, 30 s) stands down
        // before this DCS starts: it would otherwise take it for its own restart and boost it with the last profile.
        BoostRuntime.RequestStandDown();
        // At normal priority even when the app is still lowered from a flight that has just ended (FlightPriority): DCS
        // would otherwise inherit below normal.
        var process = FlightPriority.App.Start(start) ?? throw new IOException("DCS could not be launched.");
        if (start.ArgumentList.Count > 0) Originals.AppendLog("DCS started with " + string.Join(' ', start.ArgumentList) + (in2D ? " (on the monitor)." : " (its Saved Games folder)."));
        boostNote = TryStartCpuBoost(process.Id, in2D);
        return process;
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
            return new(journal, profile, saved.Path, string.IsNullOrWhiteSpace(executable) ? null : executable, options, PimaxFovea.ReadApplied(saved.Path));
        }
        catch (Exception e) when (e is IOException or System.Text.Json.JsonException or UnauthorizedAccessException or InvalidDataException) { return null; }
    }

    /// <summary>Same settings as the applied draft: id and name only follow the features, as in the interface.</summary>
    public static bool SameDraft(VrProfile draft, VrProfile applied) =>
        JsonData.Serialize(draft with { Id = "", Name = "" }) == JsonData.Serialize(applied with { Id = "", Name = "" });

    /// <summary>
    /// Brings the installed configuration in line with <paramref name="draft"/> (the applied profile itself when null),
    /// for Launch DCS and "Apply without launching". Nothing is written when the draft is the applied profile and its
    /// files are intact. When only Pimax Play's Quad View values changed, the bundled Quad Views settings and
    /// pimax-fovea.json are updated in place. When DCS changed only the profile's own settings in options.lua, those
    /// keys are set back in place. Otherwise the draft is written over whatever is installed: no restore first, no
    /// conflicts (originals are backed up the first time a path is written; another program's files are reported).
    /// </summary>
    public LaunchSync SyncApplied(VrProfile? draft, InventorySnapshot inventory)
    {
        using var hashes = Hashing.Scope();
        var originals = Originals;
        var baseline = originals.Read();
        var applied = baseline.State == "applied" ? ReadAppliedProfile() : null;
        draft ??= applied?.Profile ?? throw new InvalidOperationException("No profile is applied yet. Open DCS Control and launch from there once.");
        // Every file involved: everything DCS Control wrote, the selected DCS install and options, the managed folder.
        var leftovers = LeftoverFiles(inventory.DcsExecutable, inventory.OptionsPath);
        // A DCS_server.exe of this install never blocks Launch DCS here: only removing leftovers from its bin folder waits
        // for it, and Apply below checks the files it really writes.
        EnsureDcsClosed(baseline.Files.Select(f => f.Path).Concat(leftovers.Select(f => f.Path)).Concat(new[] { inventory.DcsExecutable, inventory.OptionsPath, ManagedRoot }.OfType<string>()), ManagedRoot,
            writes: () => leftovers.Select(f => f.Path));
        // Launch in 2D set the pilot's own window and frame settings for its start (SyncAndLaunch): whatever this sync does,
        // the profile's values are what is installed afterwards. What the pilot changed in that flight is recorded first.
        var afterMonitor = KeepMonitorChanges();
        // A lost record of originals: DCS Control's own unrecorded files go first (the pilot's dxgi.dll back from
        // dxgi2.dll), so this apply backs up what is really the pilot's instead of taking leftovers for originals.
        if (leftovers.Count > 0)
        {
            var problems = Leftovers.Remove(leftovers, originals.AppendLog);
            if (problems.Count > 0) throw new IOException("DCS Control's files from before could not be removed first: " + string.Join("; ", problems));
            originals.AppendLog($"Before applying: removed {leftovers.Count} DCS Control files the record did not list.");
        }
        string? reason = null;
        ApplyPlan? planned = null;
        if (applied is not null && SameDraft(draft, applied.Profile) && SamePaths(inventory, applied))
        {
            if (!TryUpdatePimaxFovea(applied, out var fovea)) reason = "Pimax Play's focus values could not be updated in place";
            else if (SavedRuntimeReplaced(draft, applied.Journal)) reason = "the saved DLSS 5 runtime copy was replaced";
            // The layer applies DCS's custom IPD itself and the profile turns DCS's option off; DCS turns it on again when the
            // pilot sets another IPD in DCS, so the profile is written again with the new value (not just switched off).
            // Before the writers' check: the new IPD also changes PupilShift.ini.
            else if (draft.ForLaunch() is { Desktop: false, EyeDistance: EyeDistanceSource.DcsCustom, UsesLayerEyeDistance: true }
                     && inventory.DcsSettings.GetValueOrDefault("VR.custom_IPD_enable")?.Trim() == "true") reason = "DCS's custom IPD was changed in DCS";
            // Before the frame limit: a new default (Frame generation only when needed) also changes the Match refresh
            // limit, and that is not the headset's doing. The component settings never depend on the refresh rate.
            // Settings written live and then set back in the draft also differ from the recorded files: said as such, not
            // as an app update.
            else if (WritersChanged(draft, inventory, fovea is null ? applied.Journal : originals.ReadCurrent() ?? applied.Journal, out planned, out var writers, out var preview))
                // A cockpit space listening test left on ([AudioTest] in DcsQvCull.ini) is not a profile setting: the
                // re-apply ends it.
                reason = ReadAudioTest() is not null ? "the listening test left on is ended"
                    : LiveChangesInEffect(applied) ? "settings changed live are set back" : writers;
            // An OpenXR layer registered in Windows (Ultraleap hand tracking, the eye-tracker bridge) was turned on or off
            // since the last launch: the layers DCS loads, and their order, follow it only when the profile is applied
            // again (GitHub #35: turned on afterwards, Ultraleap loaded above Quad Views as in #20).
            else if (preview is not null && LayerChange(InstalledEnvironment(applied.Journal), preview.LaunchEnvironment, [.. OwnQuadViewsVariables(inventory), .. OtherLayers.AllDisableVariables(inventory)]) is { } layers) { planned = preview; reason = layers; }
            // Who gives DCS its quad views changed outside the app (VectorXR's Quadviews module turned on or off, GitHub
            // #82): the layers can stay the same, and only DCS's own option differs.
            else if (preview is not null && QuadViewOption(preview.Files.Select(f => f.LuaChanges)) != QuadViewOption(applied.Journal.Entries.Select(e => e.LuaChanges)))
            { planned = preview; reason = "DCS's quad views option follows your Quad Views layers"; }
            else if (FrameCapOutOfDate(draft, applied.Journal, inventory) is { } cap) reason = cap;
            else
            {
                var journal = originals.ReadCurrent() ?? applied.Journal;
                try
                {
                    VerifyInstalled(journal);
                    return new(fovea is null ? LaunchSyncKind.Unchanged : LaunchSyncKind.FoveaUpdated, fovea ?? "The applied profile is up to date.", journal);
                }
                catch (Exception e) when (e is IOException or InvalidDataException) // InvalidDataException: options.lua no longer parses
                {
                    reason = e.Message.TrimEnd('.');
                    // Only the profile's own DCS settings changed (DCS rewrote Max FPS, for example): they are set back in
                    // options.lua in place, keeping everything else DCS changed.
                    if (e is IOException && LuaDriftOnly(journal) && originals.RealignLuaValues() is { Count: > 0 } realigned)
                    {
                        try
                        {
                            journal = originals.ReadCurrent() ?? journal;
                            VerifyInstalled(journal);
                            var keys = realigned.Select(r => r[(r.IndexOf(": ", StringComparison.Ordinal) + 2)..]).ToArray();
                            var settings = afterMonitor && keys.All(MonitorSettings.Contains)
                                ? "The profile's window and frame settings are back in options.lua (Launch in 2D had set yours for the monitor)."
                                : $"DCS had changed the profile's settings in options.lua ({string.Join(", ", keys)}); they were set back.";
                            return new(LaunchSyncKind.SettingsRealigned, fovea is null ? settings : fovea + " " + settings, journal);
                        }
                        catch (IOException again) { reason = again.Message.TrimEnd('.'); }
                    }
                }
            }
        }
        var plan = planned ?? Preview(draft, inventory);
        var result = Apply(plan);
        var replacedProfile = applied?.Journal.ProfileId ?? baseline.Current?.ProfileId;
        // Pilots read the profile's name; the id stays in LaunchSync for the report's "Written over" line and tests.
        var replacedName = applied?.Profile?.Name ?? replacedProfile;
        var message = reason is not null ? $"Applied {plan.Description} again ({reason})."
            : replacedName is not null ? $"Applied {plan.Description} over {replacedName}." : $"Applied {plan.Description}; the original files are backed up.";
        var notes = result.ReplacedForeign.Select(path => $"Replaced another {Path.GetFileName(path)} ({path}); it is backed up and Back to stock DCS brings it back.").ToArray();
        if (notes.Length > 0) message += " " + string.Join(" ", notes);
        return new(LaunchSyncKind.Applied, message, result.Current, replacedProfile, notes);
    }

    /// <summary><see cref="SyncApplied"/>, then the launch contract check. Starts nothing. <paramref name="in2D"/>: Launch in
    /// 2D, the same checks and files, DCS told to start on the monitor (<see cref="LaunchArguments.ForceDisableVr"/>).</summary>
    public (LaunchSync Sync, ProcessStartInfo Start) SyncAndPrepareLaunch(VrProfile? draft, InventorySnapshot inventory, bool in2D = false)
    {
        // Refused before anything is written: with the launcher kept, the game could not start (see LaunchSafety.CurrentJob).
        if ((draft ?? ReadAppliedProfile()?.Profile)?.KeepDcsLauncher == true && LaunchSafety.LauncherRestartBlocked) throw new InvalidOperationException(LaunchSafety.LauncherBlockedMessage);
        // One launch reads each installed file once: the sync's checks and the launch check share the hashes of files that
        // did not change in between (Hashing.Scope).
        using var hashes = Hashing.Scope();
        var sync = SyncApplied(draft, inventory);
        return (sync, PrepareLaunchApplied(in2D));
    }

    /// <summary>The options.lua settings a VR profile writes for the headset that would spoil a flight on the monitor:
    /// the small DCS window (<see cref="VrProfile.UsesSmallDcsWindow"/>: 1280×720, windowed, its aspect), the frame cap
    /// matched to the headset's refresh rate and vertical sync off. Launch in 2D starts DCS with the pilot's own values
    /// of these (<see cref="OriginalsStore.SetOriginalsForMonitor"/>).</summary>
    public static readonly IReadOnlySet<string> MonitorSettings = new HashSet<string>(StringComparer.Ordinal)
        { "graphics.width", "graphics.height", "graphics.fullScreen", "graphics.aspect", "graphics.maxFPS", "graphics.sync" };
    /// <summary>Written by every Launch in 2D whose profile owns one of <see cref="MonitorSettings"/>, with the ones that hold
    /// the pilot's own value for that start.</summary>
    private string MonitorFlagPath => Path.Combine(Originals.Directory, "monitor-start.flag");
    /// <summary>The first write after a Launch in 2D (DCS is closed): window and frame settings the pilot changed in that
    /// flight become the recorded originals (<see cref="OriginalsStore.KeepMonitorChanges"/>), then the flag goes. It stays
    /// when options.lua cannot be parsed, and when it cannot be deleted nothing else is written: a flag left behind would
    /// take the profile's values for the pilot's. Returns whether there was a flag.</summary>
    private bool KeepMonitorChanges()
    {
        if (!File.Exists(MonitorFlagPath)) return false;
        string[] own = [];
        AtomicFile.Retry(() => own = File.ReadAllLines(MonitorFlagPath));
        if (Originals.KeepMonitorChanges(MonitorSettings, own)) AtomicFile.Retry(() => File.Delete(MonitorFlagPath));
        return true;
    }
    private static void TryDelete(string path)
    {
        try { File.Delete(path); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>Launch DCS: <see cref="SyncApplied"/>, the launch contract check, then DCS and the CPU Boost helper.
    /// <paramref name="in2D"/>: Launch in 2D. The profile is applied exactly as for a VR flight and stays applied (VR.enable
    /// included), so the next Launch DCS needs no rewrite; only DCS's command line differs. The environment (the OpenXR
    /// layer variables) is kept: DCS opens no OpenXR session on the monitor, so the layers are not loaded.</summary>
    public (LaunchSync Sync, Process Process) SyncAndLaunch(VrProfile? draft, InventorySnapshot inventory, bool in2D = false)
    {
        var (sync, start) = SyncAndPrepareLaunch(draft, inventory, in2D);
        if (in2D) PrepareMonitorStart();
        var process = Start(start, in2D, out var boostNote);
        // A CPU Boost helper that did not start (its administrator prompt declined) is said with the launch, as the sync's
        // own notes are.
        if (boostNote is not null) sync = sync with { Message = sync.Message + " " + boostNote, Notes = [.. sync.Notes ?? [], boostNote] };
        return (sync, process);
    }

    /// <summary>Launch in 2D, after the launch contract check and right before DCS starts: options.lua gets the pilot's
    /// own <see cref="MonitorSettings"/> for this start, so DCS opens a normal monitor window with the pilot's frame cap
    /// and vertical sync. The applied profile is not rewritten: the record keeps the profile's values, and the next Launch
    /// DCS sets them back in place (SyncApplied's options.lua realign) before anything else. Back to stock DCS is
    /// unaffected (the originals are already there). DCS started from Steam or a shortcut in between gets the pilot's
    /// values for these settings, like any other change DCS makes to them. Returns the "file: key" pairs written.</summary>
    internal IReadOnlyList<string> PrepareMonitorStart()
    {
        var written = Originals.SetOriginalsForMonitor(MonitorSettings, out var own);
        // Also when nothing had to be written (the pilot's values are the profile's): a change made in this flight counts.
        if (own.Count > 0)
            try { AtomicFile.WriteText(MonitorFlagPath, string.Join("\n", own)); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { Originals.AppendLog("Launch in 2D: settings changed in this flight will not be kept (" + e.Message + ")."); }
        return written;
    }

    /// <summary>
    /// Live mode: writes now, also while DCS runs, the settings its components re-read in flight (<see cref="LiveSettings"/>).
    /// The draft is planned exactly as Launch DCS plans it; of the planned files only the live files are written
    /// (DcsQvCull.ini, PupilShift.ini and, for a profile applied by a current app, Quad Views' settings.cfg, OFXR's
    /// ofxr_bridge.ini and Cheeky's INI), each only when every key that changes in it is applied live by its component.
    /// Everything else waits for the next launch: the applied profile.json stays as it is, so Launch DCS still applies the
    /// remaining changes (and sees a draft set back to the applied values, since the generated files then differ from the
    /// recorded hashes). Cheeky writes its INI itself: there only the owned values count, only the changed keys are set in
    /// the file as it is, and the result lists the write for <see cref="RecheckLive"/>.
    /// Refused without an applied profile of the same id and DCS files.
    /// </summary>
    public LiveApplyResult ApplyLive(VrProfile draft, InventorySnapshot inventory)
    {
        // Every plan below is a Live one (review 04): the copied files (the DLSS 5 runtime, the components) are planned
        // by their recorded hashes without being read; the live files are checked against their record before a write.
        using var hashes = Hashing.Scope();
        var applied = ReadAppliedProfile();
        if (applied is null || applied.Journal.ProfileId != draft.Id || !SamePaths(inventory, applied))
            throw new InvalidOperationException("Launch DCS once to apply this profile; its changes wait for the next launch.");
        var journal = applied.Journal;
        var current = LiveSettings.Current(journal);
        var current07 = LiveSettings.Current07(journal);
        var nvidiaFlow = applied.Profile.ForLaunch().FrameGen == FrameGeneration.Nvidia;
        var audio = LiveSettings.AudioInstalled(journal); var hrtfSets = LiveSettings.InstalledHrtfSets(journal);
        var fgQuality = LiveSettings.FgQualityInstalled(journal);
        // 3D audio turned on in flight starts at once only when nothing else it needs is read at launch: in VR with
        // Follow the head the head pose (PupilShift.ini [HeadPose], read when DCS starts VR), and DCS's speaker layout
        // unless options.lua already has Stereo (none is Auto: Launch DCS writes Stereo into DCS's sound settings, which
        // DCS reads at start). Otherwise Binaural=1 waits with them for the next launch.
        var launchDraft = draft.ForLaunch();
        // Generated frames (Auto, 2X, 3X; GitHub #68): live only where the installed OFXR switches from its live watcher
        // and the session started able to switch. DCS's frame limit (options.lua graphics.maxFPS) follows the mode, and
        // DCS reads it at start: a new mode goes live only while the limit DCS runs with lets it render what the mode
        // asks (FrameCapHolds; OFXR paces DCS below it). Then the limit alone does not hold the mode back (ignoreCap).
        var modeChanges = launchDraft.FrameGenFactor != applied.Profile.ForLaunch().FrameGenFactor;
        // A session that gave up its two-slot ring while running holds its multiplier (LiveSettings.FgMultiplierHeld):
        // the mode waits for the next launch instead of being written and reported as applied.
        // Native (GitHub #68) to or from: only with an OFXR that pauses for it live (LiveSettings.FgNativeInstalled).
        var nativeChanges = modeChanges && (launchDraft.StartsNative || applied.Profile.ForLaunch().StartsNative);
        var fgMode = LiveSettings.FgModeInstalled(journal) && LiveSettings.FgModeSwitchable(applied.Profile.ForLaunch())
            && !LiveSettings.FgMultiplierHeld()
            && (!nativeChanges || LiveSettings.FgNativeInstalled(journal))
            && (!modeChanges || FrameCapHolds(launchDraft, journal, inventory));
        var ignoreCap = fgMode && modeChanges;
        var audioOnLive = !applied.Profile.ForLaunch().UsesCpuOptSoundCull && (launchDraft.Desktop || !launchDraft.BinauralLateHeadTracking)
            && inventory.DcsSettings.TryGetValue("sound.main_layout", out var audioLayout) && Binaural.LayoutValue(audioLayout).Equals(Binaural.StereoLayout, StringComparison.OrdinalIgnoreCase);
        // DCS may run: the plan is built as for Launch, without the "close DCS" check (nothing outside the live files is written).
        var live = inventory with { DcsRunning = false };
        // Keep the Lua hook as deployed. Switching head focus live changes only the Quad Views settings.
        var liveDraft = draft with { QuadHeadFocus = applied.Profile.QuadHeadFocus };
        var plan = Preview(liveDraft, live, live: !FullLivePlans);
        var atStart = IniFile.Parse(ConfigurationWriters.DcsQvCull(applied.Profile.ForLaunch(), ShaderCacheDirectoryFor(inventory.OptionsPath),
            EngineOptimizations.EmulatedListsMatter(inventory.OptionsPath is null ? null : EngineOptimizations.ModuleDirectory(inventory.OptionsPath))));
        var blocked = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var updates = new List<LiveFileUpdate>();
        var rechecks = new List<LiveRecheck>();
        // What is in effect now (before this write): the applied profile with the settings written live since (R148: not
        // profile.json alone, which keeps the launched values, so a setting written live earlier is not "waiting" when
        // another change in its file waits, and one held back is "waiting" even when the draft is profile.json again).
        var effective = InEffect(applied);
        var effectLaunch = JsonData.Deserialize<VrProfile>(effective.ToJsonString()).ForLaunch();
        var available = LiveSettings.AvailableFields(applied.Profile, journal, inventory.DcsSettings).ToHashSet(StringComparer.Ordinal);
        // The frame generation Fine-tune options run while the engine module does not run Canopy frame and aircraft trails
        // (VrProfile.UsesFrameGenFineTune). The module runs the draft's choice once DcsQvCull.ini is written live (it comes
        // first in LiveSettings.Files), otherwise the one in effect; OFXR's keys follow that.
        bool FineTuneRuns() => launchDraft.DeveloperOptions || !(!blocked.Contains(LiveSettings.EngineFile) && available.Contains("dlssEdgeRepair")
            ? launchDraft.UsesDlssEdgeRepair : effectLaunch.UsesDlssEdgeRepair);
        foreach (var name in LiveSettings.Files)
        {
            var wanted = plan.Files.FirstOrDefault(f => Path.GetFileName(f.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            var entry = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            if (wanted is null && entry is null) continue;
            // The component is turned on or off, or moved: only a launch can do that.
            if (wanted is null || entry is null || !Path.GetFullPath(wanted.Path).Equals(Path.GetFullPath(entry.Path), StringComparison.OrdinalIgnoreCase)) { blocked.Add(name); continue; }
            byte[] bytes;
            try { bytes = File.ReadAllBytes(entry.Path); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { blocked.Add(name); continue; }
            var selfWritten = LiveSettings.SelfWritten(name) && entry.IniValues is not null && wanted.IniValues is not null;
            var content = wanted.Content;
            if (name == LiveSettings.QuadFile && launchDraft.SupportsHeadFocus)
            {
                var plannedHead = ConfigurationWriters.HeadFocusLines(liveDraft.ForLaunch());
                var liveHead = available.Contains("quadHeadFocus") ? ConfigurationWriters.HeadFocusLines(launchDraft) : "";
                if (plannedHead != liveHead)
                    content = IniFile.Encode(IniFile.Decode(content).Replace(plannedHead, liveHead), content);
            }
            // PupilShift.ini's Ipd is DCS's custom IPD, which the layer applies while DCS's own option is off. That option
            // (options.lua) changes only at the next launch: until then the layer keeps the eye distance in effect, so a
            // Pupil shift or Depth boost turned off in flight does not drop the pilot's custom IPD (the rest still applies).
            if (!selfWritten && name.Equals(LiveSettings.PupilFile, StringComparison.OrdinalIgnoreCase)
                && CustomIpdChanges(plan.Files.Select(f => f.LuaChanges)) != CustomIpdChanges(journal.Entries.Select(e => e.LuaChanges))
                && IniFile.Parse(IniFile.Decode(bytes)).TryGetValue(PupilIpdKey, out var ipdInEffect))
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [PupilIpdKey] = ipdInEffect }), content);
            // OFXR's Fine-tune keys as the engine module runs the edge repair. One that changes only because that rule
            // flipped (the pilot's own choice is the one in effect) and that OFXR reads only at start (dcs_motion_cover)
            // keeps its installed value: OFXR takes it at the next start anyway, and it does not hold back the file.
            if (!selfWritten && name.Equals(LiveSettings.FlowFile, StringComparison.OrdinalIgnoreCase))
            {
                var fineTune = ConfigurationWriters.FineTuneValues(launchDraft, FineTuneRuns());
                var installedValues = IniFile.Parse(IniFile.Decode(bytes));
                foreach (var (key, _, get) in ConfigurationWriters.FineTuneKeys)
                    if (get(launchDraft) == get(effectLaunch) && installedValues.TryGetValue(key, out var held) && held != fineTune[key]
                        && !LiveSettings.IsLiveKey(name, key, fineTune[key], null, current, current07, nvidiaFlow, audio, hrtfSets, audioOnLive, fgQuality, fgMode))
                        fineTune[key] = held;
                // A fixed 2X or 3X written live: Only when needed and Stop generating (read at start) keep their installed
                // values. OFXR runs adaptive cadence only with adaptive control, which the fixed mode turns off, and starts
                // it again when Auto comes back; so the keys do not hold back the file (GitHub #68).
                if (fgMode && launchDraft.FrameGenFactor != VrProfile.FrameGenAuto)
                    foreach (var key in LiveSettings.CadenceStartKeys)
                        if (installedValues.TryGetValue(key, out var started)) fineTune[key] = started;
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), fineTune), content);
            }
            // [D3D] BillboardPack=272 (K16 also in the flat shadow pass) only to a payload that takes it: an earlier one
            // (DCS started by an earlier app version) refuses 272 whole and would pack nothing; it gets 16 (REVIEW_R10 #7).
            if (!selfWritten && name.Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase) && !LiveSettings.FlatPackInstalled(journal))
                content = IniFile.Encode(LiveSettings.EngineIniForPayload(IniFile.Decode(content), false), content);
            // [D3D] ComputeCull=2 counts only from DCS's start (LiveSettings.IsLiveKey): written now as 0, so it does not hold
            // back the file (State filter turned on again would bring it along); the setting waits for the next launch.
            if (!selfWritten && name.Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase) && IniFile.Parse(IniFile.Decode(content)).TryGetValue("D3D.ComputeCull", out var cull)
                && cull != atStart.GetValueOrDefault("D3D.ComputeCull"))
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["D3D.ComputeCull"] = "0" }), content);
            Dictionary<string, string> before, after;
            if (selfWritten)
            {
                // Cheeky rewrites its INI (its own keys, float formatting): it is still ours while the owned values hold.
                if (!IniFile.Matches(IniFile.Decode(bytes), entry.IniValues!)) { blocked.Add(name); continue; }
                before = new(entry.IniValues!, StringComparer.OrdinalIgnoreCase); after = new(wanted.IniValues!, StringComparer.OrdinalIgnoreCase);
                LiveSettings.KeepNeuralModel(after, before);
            }
            else
            {
                // Changed outside DCS Control: left to Launch DCS, which writes it again.
                if (Hashing.BytesSha256(bytes) != entry.InstalledSha256) { blocked.Add(name); continue; }
                if (bytes.AsSpan().SequenceEqual(content)) continue;
                before = IniFile.Parse(IniFile.Decode(bytes)); after = IniFile.Parse(IniFile.Decode(content));
            }
            var changed = LiveSettings.ProfileChanges(name, before.Keys.Union(after.Keys, StringComparer.OrdinalIgnoreCase).Where(k => before.GetValueOrDefault(k) != after.GetValueOrDefault(k)), draft, applied.Profile);
            // Only comments differ: the values are the same, the text is Launch DCS's to rewrite.
            if (changed.Length == 0) continue;
            // An installed Cheeky from before the model setting reads that key only at start.
            if (selfWritten && changed.Contains(LiveSettings.NeuralModelKey, StringComparer.OrdinalIgnoreCase) && !available.Contains("neuralModel")) { blocked.Add(name); continue; }
            if (!LiveSettings.Reloads(name, applied.Profile, journal)
                || changed.Any(k => !LiveSettings.IsLiveKey(name, k, after.GetValueOrDefault(k), name == LiveSettings.EngineFile ? atStart.GetValueOrDefault(k) : null, current, current07, nvidiaFlow, audio, hrtfSets, audioOnLive, fgQuality, fgMode))) { blocked.Add(name); continue; }
            if (!selfWritten) { updates.Add(new(entry.Path, content, entry.InstalledSha256)); continue; }
            // Only the changed keys, in the file as it is now (Cheeky's learned calibration and formatting stay).
            var values = changed.Where(after.ContainsKey).ToDictionary(k => k, k => after[k], StringComparer.OrdinalIgnoreCase);
            // A file that does not decode exactly (saved in ANSI by hand) is left as it is for Launch DCS (audit 2026-12-13).
            if (IniFile.Rewrite(bytes, values) is not { } rewritten) { blocked.Add(name); continue; }
            updates.Add(new(entry.Path, rewritten, Hashing.BytesSha256(bytes), after));
            rechecks.Add(new(journal.Id, entry.Path, values));
        }
        if (updates.Count > 0) Originals.UpdateInstalledLive(journal.Id, updates);

        // The draft's settings that differ from profile.json and are already in effect stay so (their files are either
        // written with the draft or untouched). Of those that differ from what is in effect, the live ones whose files
        // are in line with the draft are in effect now, unless they also change a file that is not written live (then
        // they wait, at least in part). Every other one waits: a file or key that waits, a one-way key held back
        // (Diagnostic hooks off), a setting read at launch.
        var fromApplied = ChangedSettings(draft, applied.Profile);
        var fromEffect = ChangedSettings(draft, JsonData.Deserialize<VrProfile>(effective.ToJsonString()));
        // The Fine-tune options do not run while the engine module runs Canopy frame and aircraft trails: a change to one
        // is then neither in effect nor already so; it waits (it runs once the repair is off).
        string[] dormant = FineTuneRuns() ? [] : ConfigurationWriters.FineTuneKeys.Select(k => k.Field).Where(fromApplied.Union(fromEffect).Contains).ToArray();
        var already = fromApplied.Where(p => !fromEffect.Contains(p) && !dormant.Contains(p)).ToList();
        var fresh = fromEffect.Where(p => available.Contains(p) && !dormant.Contains(p) && LiveSettings.Find(p)!.In.All(f => !blocked.Contains(f))).ToList();
        var planned = NonLiveSignature(plan, blocked, ignoreCap);
        if (fresh.Count > 0 && !SameSignature(planned, InstalledSignature(journal, blocked, ignoreCap)))
        {
            var all = already.Concat(fresh).ToList();
            var without = TryNonLiveSignature(Revert(liveDraft, applied.Profile, all), live, blocked, ignoreCap);
            if (without is null) fresh.Clear();
            else if (!SameSignature(without, planned))
                fresh = [.. fresh.Where(p => TryNonLiveSignature(Revert(liveDraft, applied.Profile, all.Where(o => o != p)), live, blocked, ignoreCap) is { } one && SameSignature(one, without))];
        }
        var inEffect = fromApplied.Union(fromEffect).Where(p => already.Contains(p) || fresh.Contains(p)).ToArray();
        var waiting = fromEffect.Where(p => !fresh.Contains(p)).Union(dormant).ToArray();
        // Of those, the live ones apply as soon as the repair is off, not at the next launch; only while the draft keeps
        // the repair on (a draft that turns it off but cannot go live waits for the launch like the rest).
        var heldLive = launchDraft.UsesDlssEdgeRepair ? dormant.Where(available.Contains).ToArray() : [];
        var atLaunch = waiting.Length - heldLive.Length;
        if (fresh.Count > 0 || updates.Count > 0)
        {
            var draftNode = JsonData.ProfileNode(draft);
            foreach (var name in fresh) effective[name] = draftNode[name]?.DeepClone();
            SaveInEffect(applied.Profile, Originals.ReadCurrent() ?? journal, effective);
        }
        var written = updates.Select(u => u.Path).ToArray();
        var message = (written.Length > 0 ? "Applied live: " + string.Join(" and ", written.Select(Path.GetFileName)) + " updated." : inEffect.Length > 0 ? "Already in effect." : "Nothing applied live.")
            + (atLaunch > 0 ? $" {atLaunch} {(atLaunch == 1 ? "setting waits" : "settings wait")} for the next launch." : "")
            + (heldLive.Length > 0 ? $" {heldLive.Length} {(heldLive.Length == 1 ? "setting applies" : "settings apply")} when Canopy frame and aircraft trails is off." : "");
        // Not a setting of the draft: a registered OpenXR layer turned on or off in Windows while DCS runs.
        if (RegisteredLayerChange(inventory) is { } layers) message += " " + layers;
        return new(inEffect, waiting, written, message, rechecks, heldLive);
    }

    /// <summary>
    /// The cockpit space listening test (DcsVr.Cli audio-test, docs/COCKPIT_SPACE.md section 11): writes [AudioTest] into
    /// the applied profile's DcsQvCull.ini (null: removes it), as a live write, so the file stays DCS Control's and the
    /// module takes it within a second. Nothing else in the file changes. Refused without an applied profile with 3D
    /// audio on, or when the file was changed outside DCS Control. Launch DCS and Back to stock DCS write or restore the
    /// whole file, which ends a test left on.
    /// </summary>
    public string SetAudioTest(AudioTestSettings? test)
    {
        var applied = ReadAppliedProfile() ?? throw new InvalidOperationException("No profile is applied. Launch DCS once with 3D headphone audio on.");
        if (!applied.Profile.ForLaunch().UsesBinauralAudio && test is not null)
            throw new InvalidOperationException("3D headphone audio is off in the applied profile. Turn it on and Launch DCS once.");
        var entry = applied.Journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase) && !e.Deleted)
            ?? throw new InvalidOperationException("The engine module is not installed. Launch DCS once with 3D headphone audio on.");
        var bytes = File.ReadAllBytes(entry.Path);
        if (Hashing.BytesSha256(bytes) != entry.InstalledSha256)
            throw new InvalidOperationException("DcsQvCull.ini was changed outside DCS Control. Launch DCS once, then start the test again.");
        var text = IniFile.Decode(bytes);
        var next = CockpitSpaceTest.WithSection(text, test);
        if (next == text) return test is null ? "No listening test was on." : "Already set.";
        Originals.UpdateInstalledLive(applied.Journal.Id, [new LiveFileUpdate(entry.Path, IniFile.Encode(next, bytes), entry.InstalledSha256)]);
        return test is null ? "Listening test stopped: your own cockpit space setting plays again." : "Listening test set.";
    }

    /// <summary>The [AudioTest] now in the applied DcsQvCull.ini; null when none or no profile is applied.</summary>
    public AudioTestSettings? ReadAudioTest()
    {
        var entry = ReadAppliedProfile()?.Journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase) && !e.Deleted);
        try { return entry is null || !File.Exists(entry.Path) ? null : CockpitSpaceTest.Read(IniFile.Decode(File.ReadAllBytes(entry.Path))); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Live mode's record of what it wrote (live.json in the state folder): the live settings whose values in
    /// effect differ from the applied profile.json, for that apply's journal, with each live file's record as it was then
    /// (<see cref="LiveStamps"/>). Launch DCS (a new journal) or anything else that rewrites a live file makes its
    /// values void for that file: then profile.json's values count, as before the record existed.</summary>
    public sealed record LiveRecord(string JournalId, Dictionary<string, string> Values, Dictionary<string, string> Stamps);
    private string LiveRecordPath => Path.Combine(StateRoot, "live.json");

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
    private System.Text.Json.Nodes.JsonObject InEffect(AppliedProfile applied)
    {
        var effective = JsonData.ProfileNode(applied.Profile);
        LiveRecord? record;
        try { record = File.Exists(LiveRecordPath) ? JsonData.Deserialize<LiveRecord>(File.ReadAllText(LiveRecordPath)) : null; }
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
    private bool LiveChangesInEffect(AppliedProfile applied) =>
        !System.Text.Json.Nodes.JsonNode.DeepEquals(InEffect(applied), JsonData.ProfileNode(applied.Profile));

    private void SaveInEffect(VrProfile applied, TransactionJournal journal, System.Text.Json.Nodes.JsonObject effective)
    {
        var profile = JsonData.ProfileNode(applied);
        var values = LiveSettings.Fields.Select(f => f.Name).Where(n => effective.ContainsKey(n) && !System.Text.Json.Nodes.JsonNode.DeepEquals(effective[n], profile[n]))
            .ToDictionary(n => n, n => effective[n]?.ToJsonString() ?? "null", StringComparer.Ordinal);
        try { AtomicFile.WriteText(LiveRecordPath, JsonData.Serialize(new LiveRecord(journal.Id, values, LiveStamps(journal)))); }
        // The record only sharpens what the result lists; without it they are counted against profile.json, as before.
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>
    /// Live mode, <see cref="LiveSettings.RecheckDelay"/> after a write to Cheeky's INI (<see cref="LiveApplyResult.Rechecks"/>):
    /// Cheeky saves its INI itself, and a save that raced the write drops a value. Kept: the values are there, the record
    /// follows the file. Otherwise they are written once more (<paramref name="rewrite"/>) and the caller checks once
    /// again without rewriting; a value lost twice is left to the next launch. Never a loop against Cheeky.
    /// </summary>
    public LiveRecheckOutcome RecheckLive(LiveRecheck check, bool rewrite = true) => Originals.RecheckInstalledLive(check, rewrite);

    /// <summary>Runs <see cref="RecheckLive"/> for each write after <see cref="LiveSettings.RecheckDelay"/>, and once more
    /// without rewriting after a rewrite. <paramref name="delay"/> waits (tests pass one that does not).</summary>
    public async Task<IReadOnlyList<LiveRecheckOutcome>> RecheckLiveAsync(IReadOnlyList<LiveRecheck>? checks, Func<TimeSpan, Task>? delay = null)
    {
        var outcomes = new List<LiveRecheckOutcome>();
        if (checks is not { Count: > 0 }) return outcomes;
        delay ??= Task.Delay;
        await delay(LiveSettings.RecheckDelay).ConfigureAwait(false);
        foreach (var check in checks)
        {
            var outcome = RecheckLive(check);
            if (outcome == LiveRecheckOutcome.Rewritten)
            {
                await delay(LiveSettings.RecheckDelay).ConfigureAwait(false);
                if (RecheckLive(check, rewrite: false) == LiveRecheckOutcome.Lost) outcome = LiveRecheckOutcome.Lost;
            }
            outcomes.Add(outcome);
        }
        return outcomes;
    }

    /// <summary>The profile properties (camelCase) in which <paramref name="draft"/> differs from <paramref name="applied"/>;
    /// id, name and the values derived from others are left out, as in <see cref="SameDraft"/> and the interface.</summary>
    public static IReadOnlyList<string> ChangedSettings(VrProfile draft, VrProfile applied)
    {
        var a = JsonData.ProfileNode(draft);
        var b = JsonData.ProfileNode(applied);
        string[] derived = ["id", "name", "quadSaccadeLeadMs", "quadSaccadeHoldMs", "quadSaccadeMaxExtend", "depthBoostActiveMax", "neuralEdgeFeather", "boostHelperElevated"];
        return [.. a.Select(p => p.Key).Union(b.Select(p => p.Key))
            .Where(k => !derived.Contains(k) && !(k.StartsWith("uses", StringComparison.Ordinal) && k.Length > 4 && char.IsUpper(k[4])))
            .Where(k => !System.Text.Json.Nodes.JsonNode.DeepEquals(a[k], b[k]))];
    }

    /// <summary><paramref name="draft"/> with <paramref name="settings"/> set back to the applied profile's values.</summary>
    private static VrProfile Revert(VrProfile draft, VrProfile applied, IEnumerable<string> settings)
    {
        var a = JsonData.ProfileNode(draft);
        var b = JsonData.ProfileNode(applied);
        foreach (var name in settings) a[name] = b[name]?.DeepClone();
        return JsonData.Deserialize<VrProfile>(a.ToJsonString());
    }

    /// <summary>The planned files Live mode never writes, each with what decides it (the owned options.lua settings, a
    /// component's owned INI values, otherwise the bytes): profile.json and pimax-fovea.json are left out (Launch DCS
    /// writes them anyway), as are the live files. <paramref name="ignoreCap"/>: DCS's frame limit (graphics.maxFPS) is
    /// left out (<see cref="FrameCapHolds"/>).</summary>
    private static Dictionary<string, string> NonLiveSignature(ApplyPlan plan, IReadOnlySet<string> blocked, bool ignoreCap = false) =>
        Signature(plan.Files.Select(f => (f.Path, f.LuaChanges, f.IniValues, IsLaunchFile(f.Path) ? WithoutPanelKeyNames(f.Content) ?? f.Source.Sha256 : f.Source.Sha256)), blocked, ignoreCap);
    private static Dictionary<string, string> InstalledSignature(TransactionJournal journal, IReadOnlySet<string> blocked, bool ignoreCap = false) =>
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
    private const string FrameCapPath = "graphics.maxFPS";
    /// <summary>The inventory <see cref="FramePacing"/> judges <paramref name="resolved"/> by: with the pilot's own frame limit
    /// while the refresh rate is not known (<see cref="WithOwnFrameCap"/>).</summary>
    public InventorySnapshot PacingInventory(VrProfile resolved, InventorySnapshot inventory) => resolved.RefreshUnknown ? WithOwnFrameCap(inventory) : inventory;
    /// <summary>The inventory with the pilot's own DCS frame limit instead of the one DCS Control installed: what DCS gets
    /// when a profile writes none (<see cref="VrProfile.RefreshUnknown"/>).</summary>
    public InventorySnapshot WithOwnFrameCap(InventorySnapshot inventory)
    {
        if (inventory.OptionsPath is not { } options || Originals.RecordedSettings(options) is not { } owned || !owned.TryGetValue(FrameCapPath, out var own)) return inventory;
        var settings = new Dictionary<string, string>(inventory.DcsSettings);
        if (own is null) settings.Remove(FrameCapPath); else settings[FrameCapPath] = own;
        return inventory with { DcsSettings = settings };
    }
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
    private const string PupilIpdKey = "PupilShift.Ipd";
    /// <summary>The owned options.lua values of DCS's custom IPD (VR.custom_IPD_enable, VR.custom_IPD), planned or installed.</summary>
    private static string CustomIpdChanges(IEnumerable<IReadOnlyList<LuaValueChange>?> changes) => string.Join("\n", changes.SelectMany(c => c ?? [])
        .Where(c => c.Path.StartsWith("VR.custom_IPD", StringComparison.Ordinal)).Select(c => c.Path + "=" + LuaLiteral(c.InstalledRaw)).Distinct().Order(StringComparer.Ordinal));
    /// <summary>An options.lua value as it is compared (<see cref="LuaOptions.NormalizeLiteral"/>); unchanged when it does not read.</summary>
    private static string? LuaLiteral(string raw) { try { return LuaOptions.NormalizeLiteral(raw); } catch (InvalidDataException) { return raw; } }
    private static bool SameSignature(Dictionary<string, string> a, Dictionary<string, string> b) => a.Count == b.Count && a.All(p => b.TryGetValue(p.Key, out var v) && v == p.Value);
    /// <summary>Tests: Live mode plans as Launch does (every file read and verified), to compare its outcome with the
    /// light plans.</summary>
    internal bool FullLivePlans { get; set; }
    private Dictionary<string, string>? TryNonLiveSignature(VrProfile profile, InventorySnapshot inventory, IReadOnlySet<string> blocked, bool ignoreCap = false)
    {
        try { return NonLiveSignature(Preview(profile, inventory, live: !FullLivePlans), blocked, ignoreCap); }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }

    /// <summary>DCS's frame limit follows the headset's refresh rate (Match refresh, read from the headset). Why the applied
    /// limit is out of date, or null: the rate changed since, it is known now and was not then, or it is not known now and
    /// the limit of an earlier reading would hold DCS below a headset switched to a higher rate since (DCS then gets the
    /// pilot's own limit back).</summary>
    private static string? FrameCapOutOfDate(VrProfile draft, TransactionJournal journal, InventorySnapshot inventory)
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
    /// installed ones (<see cref="TryUpdatePimaxFovea"/> writes those at launch).</summary>
    private static bool KeepsPimaxFocus(VrProfile draft, TransactionJournal journal)
    {
        if (!PimaxFovea.UsesPimaxPlay(draft)) return false;
        if (PimaxFovea.Resolve(draft) is not { Pimax: not null } now) return true;
        return journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("profile.json", StringComparison.OrdinalIgnoreCase)) is { } profile
            && PimaxFovea.ReadApplied(profile.Path) is { } written && !PimaxFovea.SameFovea(now.Profile, written);
    }

    private (string Key, bool Pending) _updatePending = ("", false);
    /// <summary>The applied profile's files were installed by an earlier DCS Control and this version would install other
    /// ones (<see cref="WritersChanged"/>): until the next Launch DCS or Apply, a DCS started any other way runs the
    /// earlier version's engine and layers (GitHub #72: updated, then DCS started from its own shortcut a minute later).
    /// Checked only when the record names another version, once per record and version (the plan hashes the bundled
    /// components). False while DCS runs, when nothing is applied, or when the paths changed (that is a re-apply anyway).</summary>
    public bool UpdateNotInstalled(AppliedProfile? applied, InventorySnapshot inventory)
    {
        if (applied is null || inventory.DcsRunning || string.Equals(applied.Journal.AppVersion, ProductInfo.Version, StringComparison.Ordinal)
            || !SamePaths(inventory, applied)) return false;
        var key = applied.Journal.Id + "|" + applied.Journal.AppVersion + "|" + ProductInfo.Version;
        lock (this)
        {
            if (_updatePending.Key == key) return _updatePending.Pending;
        }
        bool pending;
        try
        {
            using var hashes = Hashing.Scope();
            pending = WritersChanged(applied.Profile, inventory, applied.Journal, out _, out _, out _);
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or InvalidOperationException) { return false; }
        lock (this) _updatePending = (key, pending);
        return pending;
    }

    /// <summary>
    /// This version's writers would install other component settings for the applied draft than the applied record
    /// holds: an earlier version wrote them, or a new setting's default (read into the older profile.json) reaches the
    /// files. Compared with the hash each journal entry recorded of the bytes it installed, records of 0.5.10 included
    /// (new journal fields would make 0.5.10 refuse baseline.json, and Back to stock DCS after a downgrade must work).
    /// The writers hold no timestamps and their machine-specific content (the DCS folder, the CPU count) is the same at
    /// every launch, so the re-apply happens once: it records the new hashes. <paramref name="plan"/> is the plan when
    /// it differs, for that re-apply. The same holds for the component files the draft copies into place (.dll, and the
    /// engine hook .lua): after an app update that changed only those (a fixed OFXR, Quad Views or engine module build
    /// with the same settings), the earlier version's files would otherwise stay in use until a setting changed.
    /// <paramref name="reason"/> says which of the two it was.
    /// </summary>
    /// <param name="preview">The plan built for the check, also when nothing differs; null when it could not be built.</param>
    private bool WritersChanged(VrProfile draft, InventorySnapshot inventory, TransactionJournal journal, out ApplyPlan? plan, out string? reason, out ApplyPlan? preview)
    {
        plan = null; reason = null; preview = null;
        ApplyPlan next;
        try { next = preview = Preview(draft, inventory); }
        // A plan that cannot be built now (a component missing) is not this check's to report: the intact applied profile
        // still launches, as before.
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { return false; }
        foreach (var name in GeneratedConfigs)
        {
            var wanted = next.Files.FirstOrDefault(f => Path.GetFileName(f.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            var installed = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
            if (wanted is null && installed is null) continue;
            if (name == LiveSettings.QuadFile && KeepsPimaxFocus(draft, journal)) continue;
            // Cheeky rewrites its own INI (formatting, calibration): its owned values count there, not the bytes.
            var differs = wanted is null || installed is null || (LiveSettings.SelfWritten(name) && wanted.IniValues is { } want && installed.IniValues is { } have
                ? !LiveSettings.SameNeuralValues(want, have) : wanted.Source.Sha256 != installed.InstalledSha256);
            if (differs || !Path.GetFullPath(wanted!.Path).Equals(Path.GetFullPath(installed!.Path), StringComparison.OrdinalIgnoreCase))
            {
                plan = next; reason = "this version of DCS Control writes updated settings";
                return true;
            }
        }
        // Copied components, compared by path with what the record says was installed there.
        foreach (var wanted in next.Files.Where(f => !f.Delete && f.LuaChanges is null && f.IniValues is null
            && (Path.GetExtension(f.Path).Equals(".dll", StringComparison.OrdinalIgnoreCase) || Path.GetExtension(f.Path).Equals(".lua", StringComparison.OrdinalIgnoreCase))))
        {
            var installed = journal.Entries.FirstOrDefault(e => Path.GetFullPath(e.Path).Equals(Path.GetFullPath(wanted.Path), StringComparison.OrdinalIgnoreCase));
            if (installed is null || wanted.Source.Sha256 != installed.InstalledSha256)
            {
                plan = next; reason = "this version of DCS Control installs updated components";
                return true;
            }
        }
        // The pilot's HRTF sets next to the engine module: a set imported, replaced or deleted since the launch.
        static bool IsHrtf(string path) => path.EndsWith(Binaural.HrtfExtension, StringComparison.OrdinalIgnoreCase);
        var wantedSets = next.Files.Where(f => !f.Delete && IsHrtf(f.Path)).ToArray();
        if (wantedSets.Any(w => journal.Entries.FirstOrDefault(e => !e.Deleted && Path.GetFullPath(e.Path).Equals(Path.GetFullPath(w.Path), StringComparison.OrdinalIgnoreCase)) is not { } set || set.InstalledSha256 != w.Source.Sha256)
            || journal.Entries.Any(e => !e.Deleted && IsHrtf(e.Path) && !wantedSets.Any(w => Path.GetFullPath(w.Path).Equals(Path.GetFullPath(e.Path), StringComparison.OrdinalIgnoreCase))))
        {
            plan = next; reason = "your ear profiles changed";
            return true;
        }
        return false;
    }

    /// <summary>The installed profile differs only in owned DCS settings of options.lua: every other check of
    /// <see cref="VerifyInstalled"/> passes.</summary>
    private static bool LuaDriftOnly(TransactionJournal journal)
    {
        try { VerifyInstalled(journal, ignoreLuaValues: true); return true; }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Text.Json.JsonException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The DCS environment the applied launch.json holds; null when it cannot be read.</summary>
    private static IReadOnlyDictionary<string, string>? InstalledEnvironment(TransactionJournal journal)
    {
        try
        {
            return journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("launch.json", StringComparison.OrdinalIgnoreCase)) is { } entry && File.Exists(entry.Path)
                ? new Dictionary<string, string>(JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(entry.Path)).Environment, StringComparer.OrdinalIgnoreCase) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }

    private static string[] LayerList(IReadOnlyDictionary<string, string>? environment) =>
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
    private static string[] OwnQuadViewsVariables(InventorySnapshot inventory) => [.. inventory.Layers.Select(DeploymentPlanner.OwnQuadViewsDisable).OfType<string>()];
    /// <summary>The value a plan or a record writes into DCS's quad views option; null when it leaves the option alone.</summary>
    private static string? QuadViewOption(IEnumerable<IReadOnlyList<LuaValueChange>?> changes) =>
        changes.SelectMany(c => c ?? []).LastOrDefault(c => c.Path == "VR.openxr_quadView")?.InstalledRaw.Trim();

    /// <summary>"Ultraleap hand tracking was turned on in Windows" for the registered layers among <paramref name="on"/> and
    /// <paramref name="off"/> (<see cref="DeploymentPlanner.RegisteredLayerTitle"/>); null when none is one.</summary>
    private static string? DescribeRegisteredChange(IEnumerable<string> on, IEnumerable<string> off)
    {
        var parts = on.Select(DeploymentPlanner.RegisteredLayerTitle).OfType<string>().Select(t => t + " was turned on in Windows")
            .Concat(off.Select(DeploymentPlanner.RegisteredLayerTitle).OfType<string>().Select(t => t + " was turned off in Windows")).ToArray();
        return parts.Length == 0 ? null : string.Join(" and ", parts);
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
    /// <summary>For the Quad Views summary on the page (GitHub #65): whether Launch DCS turns off the pilot's own Quad
    /// Views for DCS with this draft (<see cref="DeploymentPlanner.OwnQuadViewsOff(VrProfile, InventorySnapshot, bool)"/>),
    /// and whether one is registered and on in Windows. Cheap: no plan is built.</summary>
    public (bool Off, bool Installed) OwnQuadViews(VrProfile draft, InventorySnapshot inventory) =>
        (DeploymentPlanner.OwnQuadViewsOff(draft, inventory, File.Exists(Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll"))),
         inventory.Layers.Any(l => l.Enabled && l.LibraryExists && string.Equals(l.Name, DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase)));

    /// <summary>
    /// For the Checks and Live mode: a registered OpenXR layer the applied profile moves (Ultraleap hand tracking below Quad
    /// Views, the eye-tracker bridge below the add-ons) was turned on or off in Windows after the last launch, so the
    /// applied launch no longer matches it. Cheap (no plan is built): only the registered layers count; Launch DCS compares
    /// the whole layer environment (<see cref="LayerChange"/>). Null when nothing changed or no profile is applied.
    /// </summary>
    public string? RegisteredLayerChange(InventorySnapshot inventory)
    {
        if (ReadAppliedProfile() is not { } applied || InstalledEnvironment(applied.Journal) is not { } installed) return null;
        var launchProfile = applied.Profile.ForLaunch();
        // A profile on the bundled Quad Views records that copy under the same layer name as the pilot's own: not theirs.
        // An earlier version recorded the launch without the pilot's own Quad Views in the chain (moved there in 0.7.7,
        // #65): until Launch DCS applies again, wanting it is the update's doing, not a change in Windows.
        var bundledQuad = launchProfile.QuadViews == QuadProvider.QuadViewsFoveated
            || !string.Equals(applied.Journal.AppVersion, ProductInfo.Version, StringComparison.Ordinal);
        var recorded = LayerList(installed).Where(n => DeploymentPlanner.RegisteredLayerTitle(n) is not null
            && !(bundledQuad && n.Equals(DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase))).ToArray();
        var wanted = DeploymentPlanner.RegisteredLayersLoaded(launchProfile, inventory, File.Exists(Path.Combine(DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll")))
            .Where(n => !(bundledQuad && n.Equals(DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase))).ToArray();
        var change = DescribeRegisteredChange(wanted.Except(recorded, StringComparer.OrdinalIgnoreCase), recorded.Except(wanted, StringComparer.OrdinalIgnoreCase));
        if (change is null) return null;
        change = char.ToUpperInvariant(change[0]) + change[1..];
        return inventory.DcsRunning
            ? change + " after DCS was started. DCS reads its OpenXR layers only when it starts: this takes effect at the next Launch DCS."
            : change + " after the last launch. Launch DCS applies the profile again with it.";
    }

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

    /// <summary>The draft uses the app's saved DLSS 5 runtime copy and that copy is no longer the installed one.</summary>
    private bool SavedRuntimeReplaced(VrProfile draft, TransactionJournal journal)
    {
        if (!UsesSavedRuntime(draft) || SavedRuntime.Current() is not { } saved) return false;
        var installed = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(NeuralRuntimeStore.FileName, StringComparison.OrdinalIgnoreCase));
        return installed is not null && installed.InstalledSha256 != saved.Sha256;
    }

    /// <summary>
    /// Pimax Play's Quad View values changed since Apply: rewrites only the bundled Quad Views settings.cfg and
    /// pimax-fovea.json of the applied profile, through <see cref="OriginalsStore.UpdateInstalled"/>. Returns false when a full apply is needed instead: the profile was applied without pimax-fovea.json, other
    /// installed files depend on the values (Cheeky's INI), the installed settings are not exactly what Apply wrote, or
    /// a file changed. <paramref name="message"/> says what was updated; null when nothing changed.
    /// </summary>
    private bool TryUpdatePimaxFovea(AppliedProfile applied, out string? message)
    {
        message = null;
        var profile = applied.Profile;
        // On the monitor nothing of Pimax Play's is written: there is nothing to update.
        if (profile.Desktop || !PimaxFovea.UsesPimaxPlay(profile)) return true;
        var resolved = PimaxFovea.ResolveSettled(profile);
        // Pimax Play's settings cannot be read now: the applied values stay.
        if (resolved.Pimax is not { } pimax) return true;
        if (applied.Fovea is not { } written) return PimaxFovea.ChangedSinceApply(profile) is null;
        var now = resolved.Profile;
        if (PimaxFovea.SameFovea(now, written)) return true;
        var before = profile with { FoveaWidth = written.FoveaWidth, FoveaHeight = written.FoveaHeight, QuadFocusScale = written.QuadFocusScale, PeripheralScale = written.PeripheralScale, QuadEdgeBlend = written.QuadEdgeBlend, QuadVerticalOffset = written.QuadVerticalOffset, QuadHorizontalOffset = written.QuadHorizontalOffset,
            QuadGazeSideOffset = written.QuadGazeSideOffset, QuadRightSideOffset = written.QuadRightSideOffset };
        if (profile.UsesCheeky && ConfigurationWriters.Cheeky(before) != ConfigurationWriters.Cheeky(now)) return false;
        if (ProfileValidation.Validate(ResolveNeuralRuntime(now)).Any(i => i.Severity == IssueSeverity.Error)) return false;
        var source = Path.Combine(DistributionRoot, "components/quadviews/settings.cfg");
        if (!File.Exists(source) || !File.Exists(source + ".sha256") || Hashing.FileSha256(source) != File.ReadAllText(source + ".sha256").Trim()) return false;
        var folder = Path.GetDirectoryName(applied.ProfilePath)!;
        var settings = Path.Combine(folder, "quadviews", "settings.cfg"); var foveaFile = Path.Combine(folder, AppliedFovea.FileName);
        var utf8 = new UTF8Encoding(false); var provider = File.ReadAllText(source);
        // Exactly what Apply wrote for the old values, so the update changes nothing but the focus values.
        if (!File.Exists(settings) || !File.ReadAllBytes(settings).AsSpan().SequenceEqual(utf8.GetBytes(provider + "\n" + ConfigurationWriters.QuadViews(before)))) return false;
        EnsureDcsClosed([settings, foveaFile], ManagedRoot);
        try
        {
            Originals.UpdateInstalled([(settings, utf8.GetBytes(provider + "\n" + ConfigurationWriters.QuadViews(now))),
                (foveaFile, utf8.GetBytes(JsonData.Serialize(AppliedFovea.From(now, pimax.Stamp))))]);
        }
        catch (Exception e) when (e is IOException or InvalidOperationException or InvalidDataException or UnauthorizedAccessException) { return false; }
        message = PimaxFovea.Updated(pimax, profile.Gaze, written);
        return true;
    }

    /// <summary>Starts the CPU Boost helper as its own process (so it survives the app closing) when the applied
    /// profile asks for it. Failure to start it never fails the launch. Returns a line for the launch's status when the
    /// pilot should know (the administrator prompt was declined), else null; every failure goes to app.log.</summary>
    private string? TryStartCpuBoost(int dcsPid, bool in2D = false)
    {
        try
        {
            var start = BuildCpuBoostStart(dcsPid, in2D: in2D);
            if (start is not null) FlightPriority.App.Start(start)?.Dispose();
            // No helper for this launch: one from the flight before must not take over this DCS with its settings.
            else BoostRuntime.RequestStandDown();
            return null;
        }
        catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) // ERROR_CANCELLED: the UAC prompt was declined
        {
            BoostRuntime.RequestStandDown();
            const string declined = "CPU Boost did not start: the administrator prompt was declined. This flight runs without it.";
            AppendAppLog("CPU Boost helper not started: the administrator (UAC) prompt was declined.");
            return declined;
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or System.Text.Json.JsonException or System.ComponentModel.Win32Exception)
        {
            AppendAppLog("CPU Boost helper not started: " + e.Message);
            return null;
        }
    }

    /// <summary>One app.log line from the launch; a log that cannot be written never fails it.</summary>
    private void AppendAppLog(string line)
    {
        try { Diagnostics.AppendAppLog(Path.Combine(StateRoot, "app.log"), line); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>The boost helper command for the applied profile, or null when the profile uses neither CPU Boost, Free VRAM before flight nor the flight monitor mode, or the
    /// helper is missing. Passes the launched DCS PID (a hint: the Steam edition restarts itself), the launched
    /// executable (to find DCS again after such a restart) and the dcs.log next to the applied options.lua. Starts
    /// nothing.</summary>
    /// <param name="in2D">Launch in 2D: the helper runs as for a monitor profile (<see cref="VrProfile.Desktop"/>, its
    /// <c>--monitor</c> option). CPU Boost and Free VRAM before flight are the pilot's choice for any flight and stay; the
    /// flight monitor mode (it would shrink the game's own screen), the desktop Tobii pause (the monitor flight may use
    /// that tracker) and confining the VR runtime are VR-only and are left out. The helper never waits for a headset.</param>
    internal ProcessStartInfo? BuildCpuBoostStart(int dcsPid, string? cliDirectory = null, bool in2D = false)
    {
        var journal = Originals.ReadCurrent();
        JournalEntry? Entry(string file) => journal?.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals(file, StringComparison.OrdinalIgnoreCase));
        var profileEntry = Entry("profile.json");
        if (profileEntry is null || !File.Exists(profileEntry.Path)) return null;
        var profile = JsonData.Deserialize<VrProfile>(File.ReadAllText(profileEntry.Path));
        if (in2D) profile = profile with { Desktop = true };
        if (!profile.UsesBoostHelper) return null;
        var directory = cliDirectory ?? AppContext.BaseDirectory;
        var cli = new[] { "DcsVr.Cli.exe", "DcsVr.Cli" }.Select(name => Path.Combine(directory, name)).FirstOrDefault(File.Exists);
        if (cli is null) return null;
        var start = new ProcessStartInfo(cli) { WorkingDirectory = Path.GetDirectoryName(cli)! };
        var arguments = new List<string> { "boost", "--state", StateRoot, "--profile", profileEntry.Path, "--dcs-pid", dcsPid.ToString(System.Globalization.CultureInfo.InvariantCulture) };
        if (Entry("launch.json") is { } launchEntry && File.Exists(launchEntry.Path))
            arguments.AddRange(["--dcs-exe", JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(launchEntry.Path)).Executable]);
        if (BoostRuntime.DcsLogFromOptions(Entry("options.lua")?.Path) is { } log) arguments.AddRange(["--dcs-log", log]);
        if (in2D) arguments.Add(BoostArguments.MonitorOption);
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        // Elevation is requested only when the profile opts in, so services under other accounts can be moved. The
        // elevated helper is started hidden: closing a visible console would end it before it restores.
        if (profile.BoostHelperElevated) { start.UseShellExecute = true; start.Verb = "runas"; start.WindowStyle = ProcessWindowStyle.Hidden; }
        else { start.UseShellExecute = false; start.CreateNoWindow = true; }
        return start;
    }

    /// <summary>Verifies the complete installed launch contract without executing the game. <paramref name="in2D"/>: the
    /// start info of Launch in 2D (the same checks; <see cref="LaunchArguments.ForceDisableVr"/> added).</summary>
    public ProcessStartInfo PrepareLaunchApplied(bool in2D = false)
    {
        using var hashes = Hashing.Scope();
        var current = Originals.Read() is { State: "applied", Current: { } applied } ? applied : null;
        // Launching writes nothing: a DCS_server.exe of this install may run next to the DCS it starts.
        EnsureDcsClosed(current?.Entries.Select(e => e.Path), ManagedRoot, binHelpers: false);
        if (current is null) throw new InvalidOperationException("No profile is applied. Launch DCS from DCS Control to apply one.");
        // DCS is closed: a 3D audio kill-switch flag the module never took would start this session switched off.
        foreach (var module in current.Entries.Where(e => Path.GetFileName(e.Path).Equals("DcsQvCull.dll", StringComparison.OrdinalIgnoreCase)))
            if (Path.GetDirectoryName(module.Path) is { } folder && Binaural.RemoveStaleKillFlag(folder)) Originals.AppendLog("Removed a 3D audio switch flag left from the last DCS session.");
        var launch = VerifyInstalled(current);
        if (!File.Exists(launch.Executable)) throw new IOException("DCS executable is missing: " + launch.Executable);
        if (LaunchSafety.LauncherRestartBlocked && KeepsLauncher(current)) throw new InvalidOperationException(LaunchSafety.LauncherBlockedMessage);
        LaunchSafety.EnsureNotElevated(launch.Executable);
        // Steam's launch identifiers stop the Steam edition from restarting itself, so Steam itself must already run.
        if (launch.Environment.ContainsKey("SteamAppId"))
        {
            if (!LaunchSafety.SteamRunning()) throw new InvalidOperationException("Start Steam before launching the Steam edition of DCS.");
        }
        // The applied files tell which Saved Games folder this profile was written to (options.lua first).
        var start = BuildStartInfo(launch, current.Entries.OrderBy(e => Path.GetFileName(e.Path).Equals("options.lua", StringComparison.OrdinalIgnoreCase) ? 0 : 1).Select(e => e.Path), in2D);
        // Read at each launch, not saved with the profile: the pilot may have switched the headset to another rate since.
        if (!in2D && SavedDraft(current) is { } draft && HeadsetRefresh.ForModule(draft) is { } hz) start.Environment[HeadsetRefresh.LaunchVariable] = hz;
        else start.Environment.Remove(HeadsetRefresh.LaunchVariable);
        // Launch in 2D: the engine hook leaves the VR menu's hangar alone (there is no VR menu).
        if (in2D) start.Environment[LaunchArguments.MonitorVariable] = "1"; else start.Environment.Remove(LaunchArguments.MonitorVariable);
        return start;
    }

    /// <summary>The applied profile shows the DCS launcher (its saved draft has <see cref="VrProfile.KeepDcsLauncher"/>).</summary>
    private static bool KeepsLauncher(TransactionJournal journal) => SavedDraft(journal)?.KeepDcsLauncher == true;

    /// <summary>The applied profile's saved draft, or null when it cannot be read.</summary>
    private static VrProfile? SavedDraft(TransactionJournal journal)
    {
        var saved = journal.Entries.FirstOrDefault(e => Path.GetFileName(e.Path).Equals("profile.json", StringComparison.OrdinalIgnoreCase));
        try { return saved is not null && File.Exists(saved.Path) ? JsonData.Deserialize<VrProfile>(File.ReadAllText(saved.Path)) : null; }
        catch (Exception e) when (e is IOException or InvalidDataException or System.Text.Json.JsonException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Every installed file still holds what the profile installed and every external dependency is unchanged;
    /// returns the saved launch configuration. Throws <see cref="IOException"/> naming what changed.</summary>
    /// <param name="ignoreLuaValues">Skip the owned DCS settings of options.lua (the file must still exist).</param>
    private static LaunchConfiguration VerifyInstalled(TransactionJournal journal, bool ignoreLuaValues = false)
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

    /// <param name="savedGamesPaths">The applied files; when they are in a Saved Games folder other than the one DCS uses
    /// by default, DCS is told that folder with -w (<see cref="LaunchArguments"/>).</param>
    /// <param name="in2D">Launch in 2D: DCS starts on the monitor (<see cref="LaunchArguments.ForceDisableVr"/>).</param>
    public static ProcessStartInfo BuildStartInfo(LaunchConfiguration launch, IEnumerable<string?>? savedGamesPaths = null, bool in2D = false)
    {
        var start = new ProcessStartInfo(launch.Executable) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(launch.Executable)! };
        foreach (var value in launch.Environment) start.Environment[value.Key] = value.Value;
        foreach (var argument in LaunchArguments.For(launch.Executable, savedGamesPaths ?? [], in2D)) start.ArgumentList.Add(argument);
        return start;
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
    public VrProfile LoadProfile(string path, bool keepDeveloper = true, bool imported = false, Action<string>? log = null, VrProfile? current = null, ICollection<string>? left = null)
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
        // A missing or wrong DLSS 5 runtime file is shown on the Checks list instead of blocking the load, so the profile
        // can be opened and the file chosen again on the DLSS page.
        var errors = ProfileValidation.Validate(p, checkRuntimeIdentity: false).Where(i => i.Severity == IssueSeverity.Error && i.Code is not ("neural-runtime" or "neural-runtime-identity")).ToArray();
        if (errors.Length > 0) throw new InvalidDataException(string.Join("\n", errors.Select(e => e.Message)));
        return p;
    }
}
/// <summary>Another program's dxgi.dll in DCS's bin folder; Product is its name from the file's version information, if any.</summary>
public sealed record ForeignDxgi(string Path, string? Product, string Sha256)
{
    public string Name => Product ?? "another program";
}

/// <param name="Journal">The applied profile's record (installed files and hashes).</param>
/// <param name="Executable">DCS.exe from the applied launch.json.</param>
/// <param name="OptionsPath">The options.lua the profile changed; null when it left options.lua untouched.</param>
/// <param name="Fovea">pimax-fovea.json: Pimax Play's converted values written at Apply; null when not used.</param>
public sealed record AppliedProfile(TransactionJournal Journal, VrProfile Profile, string ProfilePath, string? Executable, string? OptionsPath, AppliedFovea? Fovea)
{
    /// <summary>The applied profile's folder (managed root\profiles\&lt;id&gt;) where the record put it: the status pages
    /// read the layers' logs here, also after the layer folder moved in a later session (LayerLocation).</summary>
    public string Folder => Path.GetDirectoryName(Path.GetFullPath(ProfilePath))!;
    /// <summary>The pupil shift layer's folder of this profile (<see cref="PupilShiftStatus.FolderName"/>).</summary>
    public string PupilShiftFolder => Path.Combine(Folder, PupilShiftStatus.FolderName);
}
/// <summary>What Launch DCS (or Apply without launching) did to the installed configuration. SettingsRealigned: the
/// profile's own DCS settings in options.lua were set back in place.</summary>
public enum LaunchSyncKind { Unchanged, FoveaUpdated, Applied, SettingsRealigned }
/// <param name="ReplacedProfileId">The profile this one was written over.</param>
/// <param name="Notes">Other programs' files replaced (backed up) by this apply, one sentence each.</param>
public sealed record LaunchSync(LaunchSyncKind Kind, string Message, TransactionJournal Journal, string? ReplacedProfileId = null, IReadOnlyList<string>? Notes = null);
public sealed record LaunchConfiguration(string Executable, Dictionary<string, string> Environment, Dictionary<string, string>? Dependencies = null, IReadOnlyList<string>? AbsentDependencies = null);
