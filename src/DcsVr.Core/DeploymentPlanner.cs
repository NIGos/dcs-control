using System.Globalization;
using System.Text;
using System.Text.Json;

namespace DcsVr.Core;

/// <param name="CheekyDirectory">DCS Control's build of Cheeky (scripts/build-upstream.ps1 -Component cheeky): dxgi.dll, and in
/// CheekyFoveatedDLSS its host and runtime. For every profile that uses it (<see cref="VrProfile.UsesCheeky"/>).</param>
/// <param name="OfxrLayerDll">OFXR layer built from the djules75 fork (0.2.9.1, scripts/build-ofxr-djules75.ps1), used for
/// every framegen profile. Upstream 0.2.1 deadlocks DCS: DCS waits for the next frame on a second thread while OFXR's
/// second cycle calls the runtime's xrWaitFrame on the render thread (reproduced offline and in the headset on
/// 2026-10-03). The fork also creates private swapchains only for submitted swapchains, which replaces our earlier
/// defer-until-submitted patch for Quad Views.</param>
/// <param name="EngineDirectory">DCS engine optimizations (native/dcsqvcull): DcsQvCull.dll, DcsQvCullPayload.dll and DcsQvCull.lua.</param>
/// <param name="PupilShiftDll">Pupil shift OpenXR layer (native/pupil_shift): XR_APILAYER_DCSVR_pupil_shift.dll.</param>
public sealed record ComponentLocations(string? OfxrDirectory, string? CheekyDirectory, string? CheekyLayerDll, string? QuadViewsDirectory = null, string? OfxrLayerDll = null, string? EngineDirectory = null, string? PupilShiftDll = null);

public sealed class DeploymentPlanner(ComponentLocations components)
{
    public const string DcsSteamAppId = "223750";
    /// <summary>DCS lies in a Steam library, also when it was chosen through a junction or symbolic link to it.</summary>
    public static bool SteamEdition(string exe) =>
        new[] { exe, SystemPaths.Canonical(exe) }.Any(p => p.Contains(@"\steamapps\", StringComparison.OrdinalIgnoreCase));
    /// <summary>16:9 as DCS writes it to options.lua (graphics.aspect = 1.7777777777778).</summary>
    public const double SmallWindowAspect = 1.7777777777778;
    /// <param name="savedProfile">Written to profile.json instead of <paramref name="profile"/>: the user's own draft when
    /// <paramref name="profile"/> carries values converted from Pimax Play.</param>
    /// <param name="appliedFovea">The converted Pimax Play values, saved as pimax-fovea.json in the profile folder.</param>
    /// <param name="ownedSettings">options.lua settings DCS Control already changed, with their original values: the
    /// plan starts from options.lua with these set back, so a setting the new profile no longer needs returns to the
    /// user's value and the recorded "before" values are the user's own.</param>
    /// <param name="neuralSha256">The hash recorded for the app's saved DLSS 5 runtime copy when the profile uses it; the
    /// deployed bytes must match it.</param>
    /// <param name="shaderCacheDirectory">The engine module's shader cache folder (<see cref="EngineShaderCache"/>), written
    /// to DcsQvCull.ini; null leaves the cache in the module's own folder.</param>
    /// <param name="hrtfSets">The pilot's own HRTF sets (<see cref="HrtfLibrary.ForDeployment"/>), copied next to the
    /// engine module while 3D headphone audio is on; a profile whose set is not among them uses the generic one.</param>
    /// <param name="live">A plan for Live mode (<see cref="ControlService.ApplyLive"/>), which writes only the live INI
    /// files and never the copied files: those are planned without reading them (review 04). A component's hash is the one
    /// its .sha256 names, the app's saved DLSS 5 copy has its recorded hash and length (<paramref name="neuralLength"/>)
    /// and is not verified again, and only the live files get the hash of what is installed now. Launch and Apply plan
    /// without it: every file is read, hashed and verified as before.</param>
    /// <remarks>Existing files are never a conflict: Apply backs up an original the first time it writes a path and
    /// overwrites afterwards (see <see cref="OriginalsStore"/>).</remarks>
    public ApplyPlan Build(VrProfile profile, InventorySnapshot inventory, string managedRoot, VrProfile? savedProfile = null, AppliedFovea? appliedFovea = null, IReadOnlyDictionary<string, string?>? ownedSettings = null, string? neuralSha256 = null, byte[]? chainedDxgi = null, string? shaderCacheDirectory = null, IReadOnlyList<HrtfDeployment>? hrtfSets = null, bool live = false, long? neuralLength = null)
    {
        // Optimizations only: none of the VR settings the profile keeps for later is deployed.
        profile = profile.ForLaunch();
        // VectorXR's and the pilot's own Quad Views settings are read once for the whole plan: their app may save them
        // while it is built, and DCS's option and the layer chain must follow the same values.
        using var pilotSettings = PilotSettings.Once();
        var issues = ProfileValidation.Validate(profile, inventory);
        var errors = issues.Where(i => i.Severity == IssueSeverity.Error).ToArray();
        if (errors.Length > 0) throw new InvalidDataException(string.Join(Environment.NewLine, errors.Select(i => i.Message)));
        var exe = Path.GetFullPath(inventory.DcsExecutable!);
        if (!Path.GetFileName(exe).Equals("DCS.exe", StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("Select DCS.exe.");
        var bin = Path.GetDirectoryName(exe)!;
        var profileRoot = PathPolicy.UnderRoot(managedRoot, "profiles/" + profile.Id);
        var layersRoot = PathPolicy.UnderRoot(profileRoot, "layers");
        var files = new List<FileMutation>();
        var environment = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var layerNames = new List<string>();
        var dependencies = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        // The pilot's own Quad-Views-Foveated install, loaded in its place in this profile's chain (GitHub #65): Quad Views
        // off and a layer of ours, which would otherwise load below it. Null otherwise (OwnQuadViewsInChain).
        var perceptionPresent = components.PupilShiftDll is { } shiftDll && File.Exists(shiftDll);
        var ownQuadViews = OwnQuadViewsInChain(profile, inventory, perceptionPresent);
        // Optimizations only: DCS uses whatever runtime the PC has (another headset) or none (a monitor); the app sets
        // no OpenXR variable at all, so none is required or pinned.
        if (!profile.Desktop)
        {
            var runtime = HeadsetRoute.Manifest(profile, inventory);
            if (runtime is null || !File.Exists(runtime)) throw new InvalidDataException("OpenXR runtime manifest unavailable.");
            using (var document = JsonDocument.Parse(File.ReadAllText(runtime)))
            {
                var library = document.RootElement.GetProperty("runtime").GetProperty("library_path").GetString()
                    ?? throw new InvalidDataException("Runtime manifest is missing its library.");
                var runtimeLibrary = Path.GetFullPath(library, Path.GetDirectoryName(Path.GetFullPath(runtime))!);
                if (!File.Exists(runtimeLibrary)) throw new InvalidDataException("The OpenXR runtime library does not exist.");
                dependencies[runtimeLibrary] = Hashing.FileSha256Cached(runtimeLibrary);
            }
            dependencies[Path.GetFullPath(runtime)] = Hashing.FileSha256Cached(runtime);
            environment["XR_RUNTIME_JSON"] = Path.GetFullPath(runtime);
        }
        environment["DCSVR_QUAD_FOCUS"] = profile.UsesQuadFocus ? "1" : "0";
        environment["DCSVR_NR_HOTKEY"] = profile.UsesNeuralToggleKey ? NeuralHotkeys.Environment(profile.NeuralToggleKey) : "0:0";
        // The diagnostic panel is drawn by OFXR: with frame generation, or loaded for the panel alone (HeadsetPanel).
        var framegen = profile.UsesHeadsetPanel;
        // OFXR alone reads it, so it may also be a joystick button (fork patch 0227, GitHub #71).
        environment["DCSVR_DIAG_HOTKEY"] = framegen ? NeuralHotkeys.EnvironmentWithJoystick(profile.DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault) : "0:0";
        // The in-flight frame generation key (fork patch 0228, GitHub #68), a key or a joystick button; read at launch.
        environment["DCSVR_FG_HOTKEY"] = profile.UsesFrameGenModeKey ? NeuralHotkeys.EnvironmentWithJoystick(profile.FrameGenModeKey, NeuralHotkeys.FrameGenModeDefault) : "0:0";
        environment["DCSVR_DIAG_OVERLAY"] = framegen && profile.DiagnosticOverlayAtStart ? "1" : "0";
        // The panel's Engine line names the in-flight switch of the engine optimizations (OFXR fork patch 0013).
        environment["DCSVR_ENGINE_HOTKEY"] = framegen && profile.EngineOptimizations ? NeuralHotkeys.Environment(profile.EngineToggleKey, NeuralHotkeys.EngineDefault) : "0:0";
        // And its Pupil shift line names the layer's switch (patch 0015).
        environment["DCSVR_PUPIL_HOTKEY"] = framegen && profile.UsesPupilShift ? NeuralHotkeys.Environment(profile.PupilShiftToggleKey, NeuralHotkeys.PupilDefault) : "0:0";
        // And its Depth boost line names Depth boost's switch (patch 0017).
        environment["DCSVR_DEPTH_HOTKEY"] = framegen && profile.UsesDepthBoost ? NeuralHotkeys.Environment(profile.DepthBoostToggleKey, NeuralHotkeys.DepthBoostDefault) : "0:0";
        // And its Far depth line names Far depth's switch (patch 0024).
        environment["DCSVR_FARDEPTH_HOTKEY"] = framegen && profile.UsesFarDepth ? NeuralHotkeys.Environment(profile.FarDepthToggleKey, NeuralHotkeys.FarDepthDefault) : "0:0";
        // The Steam edition restarts itself through Steam when started directly, and the new process loses this
        // environment (verified with DCS 2.9.30: the restarted process had no layers). Steam's own launch variables
        // tell the game it was already started by Steam, so the original process keeps the profile environment.
        if (SteamEdition(exe)) { environment["SteamAppId"] = DcsSteamAppId; environment["SteamGameId"] = DcsSteamAppId; }

        var optionsPath = Path.GetFullPath(inventory.OptionsPath!);
        // Saved Games\DCS*\Scripts, next to Config: where the DCS engine optimizations' Lua hook and module go.
        var scripts = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(optionsPath)!) ?? throw new InvalidDataException(@"options.lua must be in Saved Games\DCS\Config."), "Scripts");
        var optionsBytes = File.ReadAllBytes(optionsPath);
        var utf8 = StrictUtf8.Encoding;
        string text;
        try { text = utf8.GetString(optionsBytes); }
        // Hand-edited and saved in another encoding: nothing is written into it, and the pilot reads how to fix it.
        catch (DecoderFallbackException) { throw new InvalidDataException(optionsPath + " is not saved as UTF-8 (it was probably edited and saved in another encoding). Open it in Notepad, choose Save as → Encoding UTF-8, and launch again; DCS reads it either way."); }
        // DLSS set by an earlier profile and still on: DCS writes DLAA into graphics.AA beside it, which is no choice of the pilot's.
        var ownDlss = ownedSettings?.ContainsKey("graphics.Upscaling") == true && LuaOptions.NormalizeLiteral(new LuaOptions(text).Get("graphics", "Upscaling")) == LuaOptions.NormalizeLiteral("\"DLSS\"");
        // Settings an earlier profile changed start from the user's own values.
        foreach (var (key, original) in ownedSettings ?? new Dictionary<string, string?>())
        {
            var lua = new LuaOptions(text); var keys = key.Split('.');
            if (LuaOptions.NormalizeLiteral(lua.Get(keys)) == LuaOptions.NormalizeLiteral(original)) continue;
            text = original is null ? lua.Remove(keys) : lua.SetLiteral(keys, original);
        }
        // Only what the selected pipeline needs, and only when the user's value differs: VR users already have VR,
        // quad views and DLSS set, and every other DCS option is left exactly as it is. The headset frame cap and vertical
        // sync are the exception: always written and owned, even when equal, so a later change by DCS or Launch in 2D is
        // detected and set back (MonitorSettings, RealignLuaValues).
        var current = new LuaOptions(text);
        var optionChanges = new Dictionary<string, object>();
        void Require(string path, object value)
        {
            var literal = value switch { bool b => b ? "true" : "false", string text => "\"" + text + "\"", _ => Convert.ToString(value, CultureInfo.InvariantCulture)! };
            var existing = current.Get(path.Split('.'));
            bool same;
            try { same = existing is not null && LuaOptions.NormalizeLiteral(existing) == LuaOptions.NormalizeLiteral(literal); }
            catch (InvalidDataException) { same = false; }
            if (!same) optionChanges[path] = value;
        }
        // Optimizations only leaves DCS's VR setting as the user has it (another headset, or the monitor).
        if (!profile.Desktop) Require("VR.enable", true);
        // DCS asks for quad views only with this option on. Stereo Cheeky needs it off, and so does any VR profile with Quad
        // Views off that loads a layer of ours without the pilot's own Quad Views (OwnQuadViewsOff): the page promises normal
        // stereo there, and with the option on the Pimax runtime would still give DCS its own quad views. With none of our
        // layers, or with the pilot's own Quad Views moved into our chain, it is left alone, so the pilot's own Quad Views
        // (Quad-Views-Foveated, or Pimax's) runs as on any other day (GitHub #65).
        // VectorXR's Quadviews, kept on for DCS, needs the option on as our own provider does (GitHub #82).
        if (profile.QuadViews != QuadProvider.None || VectorXr.RunsQuadViews(profile, inventory)) Require("VR.openxr_quadView", true);
        else if ((profile.UsesCheeky || OwnQuadViewsOff(profile, inventory, perceptionPresent))
                 && current.Get("VR", "openxr_quadView") is not null) Require("VR.openxr_quadView", false);
        // Cheeky and DLSS 5 work on DCS's DLSS, at any size: the pilot's DLAA stays (GitHub #114).
        if (profile.UsesCheeky && (ownDlss || !ProfileValidation.RunsDlss(current.Get("graphics", "Upscaling"), current.Get("graphics", "AA")))) Require("graphics.Upscaling", "DLSS");
        // Frame pacing is set for the headset; on a monitor DCS keeps the user's own frame cap and vertical sync.
        if (!profile.Desktop && FramePacing.RequestedCap(profile) is { } fpsCap) optionChanges["graphics.maxFPS"] = fpsCap;
        if (!profile.Desktop && profile.DisableDcsVSync) optionChanges["graphics.sync"] = false;
        // The DCS launcher restarts DCS.exe --restarted when Play is pressed, breaking away from any job object; inside a
        // job that forbids breakaway Windows refuses it (error 5, see LaunchSafety.CurrentJob). By default DCS goes
        // straight into the game; KeepDcsLauncher leaves the launcher alone (the restarted DCS inherits the profile
        // environment). Restored with the profile.
        if (!profile.KeepDcsLauncher && current.Get("miscellaneous") is not null) Require("miscellaneous.launcher", false);
        // DCS's custom IPD replaces each eye's sideways position after the OpenXR layers, which would undo Pupil shift's
        // sideways move and Depth boost's IPD scale: the layer applies the same IPD itself (Depth boost scales it) and
        // DCS's option is off while the profile is applied (owned like every key here: Back to stock DCS turns it on again).
        // Which eye distance DCS renders with (VrProfile.EyeDistance): the headset's own turns DCS's custom IPD off;
        // Manual sets it (through the layer when it runs, else through DCS's option); DcsCustom keeps DCS's value.
        double? pupilIpd = null;
        var dcsCustomOn = current.Get("VR", "custom_IPD_enable")?.Trim() == "true";
        if (!profile.Desktop)
            switch (profile.EyeDistance)
            {
                case EyeDistanceSource.Headset:
                    if (dcsCustomOn) Require("VR.custom_IPD_enable", false);
                    break;
                case EyeDistanceSource.Manual when profile.UsesLayerEyeDistance:
                    pupilIpd = profile.EyeDistanceMm;
                    if (dcsCustomOn) Require("VR.custom_IPD_enable", false);
                    break;
                case EyeDistanceSource.Manual:
                    Require("VR.custom_IPD_enable", true);
                    Require("VR.custom_IPD", profile.EyeDistanceMm.ToString("0.#", CultureInfo.InvariantCulture));
                    break;
                default:
                    // DCS's custom IPD would undo the layer's eye positions, so it is turned off whenever the layer runs; an
                    // IPD outside 40–90 mm (or missing) is not carried over and the layer keeps the headset's own.
                    if (profile.UsesLayerEyeDistance && dcsCustomOn)
                    {
                        pupilIpd = CustomIpd(current.Get("VR", "custom_IPD"));
                        Require("VR.custom_IPD_enable", false);
                    }
                    break;
            }
        // Small DCS window in VR: the desktop mirror becomes a 1280×720 window. The headset image is rendered at the
        // headset's own resolution either way; DCS and Windows only keep smaller desktop buffers. The aspect follows the
        // window when DCS stores one. Owned keys like every setting above: Back to stock DCS puts the user's values back.
        if (profile.UsesSmallDcsWindow && current.Get("graphics") is not null)
        {
            Require("graphics.width", VrProfile.SmallWindowWidth);
            Require("graphics.height", VrProfile.SmallWindowHeight);
            Require("graphics.fullScreen", false);
            if (current.Get("graphics", "aspect") is not null) Require("graphics.aspect", SmallWindowAspect);
        }
        // 3D headphone audio renders two channels: DCS's speaker layout is set to Stereo while it is on (Auto would follow
        // a Windows surround or spatial setup). Owned like every key here: Back to stock DCS, or 3D audio off, puts the
        // pilot's layout back. DCS's sound driver (Windows spatial sound) is never written.
        if (profile.UsesBinauralAudio && current.Get("sound") is not null) Require("sound.main_layout", Binaural.StereoLayout);
        // DCS's Color Grading replaces the tone map the color effects and the symbols work in. Off for the flight; the pilot's
        // preset is back once DCS has closed (ControlService.ReturnFlightOnlySettings). Owned even when it is off already, so a
        // preset picked later is seen at the next launch.
        if (profile.UsesColorGradingOff && current.Get("graphics", "ColorGradingLUT") is not null) optionChanges[ControlService.ColorGradingSetting] = 0;
        // Existing autoexec commands remain untouched, but edits invalidate the saved launch contract.
        var autoexec = Path.Combine(Path.GetDirectoryName(optionsPath)!, "autoexec.cfg");
        if (File.Exists(autoexec)) dependencies[autoexec] = Hashing.FileSha256Cached(autoexec);
        var patched = LuaOptions.Patch(text, optionChanges);
        var originalLua = new LuaOptions(text); var installedLua = new LuaOptions(patched);
        // Nothing to change: options.lua is not touched at all.
        if (optionChanges.Count > 0) Add(optionsPath, utf8.GetBytes(patched), "Profile DCS settings",
            luaChanges: optionChanges.Keys.Select(key => new LuaValueChange(key, originalLua.Get(key.Split('.')), installedLua.Get(key.Split('.'))!)).ToArray());

        if (profile.UsesCheeky)
        {
            var cheeky = RequireDirectory(components.CheekyDirectory, "The DLSS 5 and Foveated Super Resolution components are unavailable.");
            AddLoader(cheeky);
            foreach (var file in new[] { "CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSSRuntime.dll" })
                Add(PathPolicy.UnderRoot(bin, "CheekyFoveatedDLSS/" + file), Comp(PathPolicy.UnderRoot(cheeky, "CheekyFoveatedDLSS/" + file)), "Cheeky runtime");
            var cheekyIni = ConfigurationWriters.Cheeky(profile);
            Add(PathPolicy.UnderRoot(bin, "CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini"), new UTF8Encoding(false).GetBytes(cheekyIni), "DLSS and gaze settings", iniValues: IniFile.Parse(cheekyIni));
            // Up to 0.8.1 some of these files were byte-identical to Cheeky's public release: this mark says DCS Control put them
            // here, so they can be told from a Cheeky the pilot installed if the record of originals is ever lost.
            AddText(PathPolicy.UnderRoot(bin, "CheekyFoveatedDLSS/" + Leftovers.OwnerMark), Leftovers.OwnerMarkText, "DCS Control's mark on its DLSS 5 files");
            var layerDll = components.CheekyLayerDll ?? throw new InvalidDataException("Cheeky OpenXR layer unavailable.");
            var deployedDll = PathPolicy.UnderRoot(profileRoot, "cheeky/CheekyOpenXRLayer.dll");
            Add(deployedDll, Comp(layerDll), "Cheeky OpenXR layer");
            AddText(PathPolicy.UnderRoot(layersRoot, "cheeky.json"), ConfigurationWriters.LayerManifest("XR_APILAYER_CHEEKY_foveated_dlss", deployedDll, 1, "DCS Control · Cheeky gaze"), "Profile Cheeky manifest");
            layerNames.Add("XR_APILAYER_CHEEKY_foveated_dlss");
            environment["CHEEKY_OPENXR_LAYER_DISABLE"] = "1";
            if (profile.LoadsNeural)
            {
                var neural = Path.GetFullPath(profile.NeuralRuntimePath!);
                if (!Path.GetFileName(neural).Equals("nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("The DLSS 5 runtime must be named nvngx_dlssnr.dll.");
                // Moved or deleted since it was chosen (and no saved copy to fall back on): refused like a missing component.
                if (!File.Exists(neural)) throw new InvalidDataException("The DLSS 5 runtime file is gone (" + neural + "). Select nvngx_dlssnr.dll again under DLSS 5.");
                // Live mode never writes the runtime: the saved copy (checked against its record's length when it was read,
                // SavedRuntime.Read) is planned with its recorded hash, without reading its 266 MB; a file of the pilot's own
                // with its hash only (no private copy, no signature pass). Launch verifies either before writing it.
                if (live)
                {
                    Add(PathPolicy.UnderRoot(bin, "CheekyFoveatedDLSS/nvngx_dlssnr.dll"), neuralSha256 is not null
                        ? FileContent.Verified(neural, neuralSha256, neuralLength ?? new FileInfo(neural).Length)
                        : FileContent.FromFile(neural), "User-supplied DLSS 5 runtime");
                }
                else
                {
                    // The app's saved copy must still be the file that was verified and recorded when it was saved.
                    if (neuralSha256 is not null && Hashing.FileSha256Cached(neural) != neuralSha256)
                        throw new InvalidDataException("The saved copy of the DLSS 5 runtime changed since it was saved. Select nvngx_dlssnr.dll again.");
                    // Signature, architecture and version are checked on a private copy of the bytes read, once per content
                    // (NativeBinary.VerifyNeuralRuntimeFile): a plan of a file whose cached hash already passed reads nothing,
                    // so a Live edit no longer reads the 254 MB. The plan entry carries the verified hash, and Apply writes
                    // only bytes it reads and hashes to that again: the selected file cannot be swapped between the checks and
                    // the deployment. A file the user chose (the saved copy or the path in the profile) may be NVIDIA's
                    // runtime patched for RTX 20, 30 and 40 cards; Detect only ever picks validly signed files.
                    var verified = NativeBinary.VerifyNeuralRuntimeFile(neural, allowModified: true);
                    if (neuralSha256 is not null && verified.Sha256 != neuralSha256)
                        throw new InvalidDataException("The saved copy of the DLSS 5 runtime changed since it was saved. Select nvngx_dlssnr.dll again.");
                    Add(PathPolicy.UnderRoot(bin, "CheekyFoveatedDLSS/nvngx_dlssnr.dll"), verified, "User-supplied DLSS 5 runtime");
                }
            }
        }

        // DCS engine optimizations: a Lua hook in Saved Games loads the module; nothing in the DCS install changes. The
        // loader and the hook are locked while DCS runs, like every file Apply writes (it refuses while DCS is open).
        // Depth boost, a Visual realism feature, Far depth, 3D audio, DLSS improvements, the per-view DLSS presets or the CPU
        // optimizations alone install it too, in its Perception-only mode. For frame generation's cockpit exports or Even
        // lights alone it is optional: without the component, the flight goes without them.
        if (profile.UsesEngineModule && (profile.EngineModuleRequired || components.EngineDirectory is not null))
        {
            var engine = RequireDirectory(components.EngineDirectory, profile.EngineOptimizations ? "The DCS engine optimizations are unavailable." : profile.UsesHeadFocus ? "Head angle needs the DCS engine module." : profile.UsesDepthBoost ? "Depth boost's engine module is unavailable." : profile.UsesVisualRealism ? "Visual realism's engine module is unavailable." : profile.UsesBinauralAudio && !profile.UsesFarDepth ? "3D headphone audio's engine module is unavailable." : profile.UsesFarDepth ? "Far depth's engine module is unavailable." : profile.UsesAnyDlssImprovement || profile.UsesDlssViewPresets ? "The DLSS options' engine module is unavailable." : !profile.UsesCpuOpt && profile.UsesMenuHangarUnload ? "Unload menu hangar's engine module is unavailable." : "The CPU optimizations' engine module is unavailable.");
            var module = Path.Combine(scripts, "DcsQvCull");
            Add(Path.Combine(module, "DcsQvCull.dll"), Comp(Path.Combine(engine, "DcsQvCull.dll")), "DCS engine optimizations loader",
                // What the module writes while DCS runs; all of it goes with the module on restore. Its shader cache is
                // no longer among it: that lives in the app's state folder (EngineShaderCache) and survives a restore;
                // cache\*.qvc here covers what an earlier version, or a module without the key, left in this folder.
                // A .csv goes only as a pattern (RuntimeFiles.Allowed): DcsQvCull_water*.csv for the water skip's verify file.
                runtimeLogs: [.. new[] { "DcsQvCull.log", "DcsQvCull.prev.log", "DcsQvCull.*.log", "DcsQvCullPrefetch.log", "DcsQvCullPrefetch.prev.log", "warmup.json", "warmup.json.tmp", "motion_*.csv", "rotation_*.csv", "timeline_*.csv", "events_*.csv", "fbc_*.csv", "run_profile.flag", "report_*.txt", "profile_*.txt", "bench_*.csv", "run_suite.flag", "run_motion.flag", "toggle_engine.flag", "recorders_emulated_lists.flag", Path.Combine("payload", "active_*.dll"), Path.Combine("cache", "*.qvc"), Path.Combine("cache", "*.qvc.*.tmp"), "gbrec_states*.jsonl", Path.Combine("tone_probe", "*.f32"), "DcsQvCull_water*.csv", "water_timing_*.csv", "early_census_*.csv", "three_views_timing_*.csv", "three_views.log",
                    // 3D headphone audio: its kill switch (deleted by the module when taken) and the per-sound CSV of LogVoices.
                    Binaural.KillFlag, "audio_*.csv" }.Select(name => Path.Combine(module, name))]);
            Add(Path.Combine(module, "payload", "DcsQvCullPayload.dll"), Comp(Path.Combine(engine, "DcsQvCullPayload.dll")), "DCS engine optimizations");
            // 3D headphone audio: the pilot's own HRTF sets next to the module (the generic one is inside it). Every set, so
            // another can be picked in flight; a profile whose set is gone from the library uses the generic one.
            string? hrtf = null;
            if (profile.UsesBinauralAudio)
            {
                foreach (var set in hrtfSets ?? [])
                    if (Binaural.IsValidHrtfName(set.Name) && !set.Name.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase))
                        Add(Path.Combine(module, Binaural.HrtfFolder, set.Name + Binaural.HrtfExtension), set.Content, "3D headphone audio: one of your ear profiles");  // the name is in the path only (records, previews)
                if (!profile.BinauralHrtf.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase) && !(hrtfSets ?? []).Any(s => s.Name.Equals(profile.BinauralHrtf, StringComparison.OrdinalIgnoreCase)))
                    hrtf = Binaural.DefaultHrtf;
            }
            if (profile.UsesCpuOpt)
            {
                var cpuOpt = Path.Combine(module, ConfigurationWriters.CpuOptDirectory);
                var bundled = Path.Combine(engine, ConfigurationWriters.CpuOptDll);
                if (!File.Exists(bundled))
                    throw new InvalidDataException("The CPU optimizations are unavailable in this build.");
                if (File.Exists(Path.Combine(scripts, "Hooks", "DcsCpuOpt.lua")))
                    throw new InvalidDataException("Remove the standalone DCS CPU Opt hook before using the CPU optimizations.");
                Add(Path.Combine(cpuOpt, ConfigurationWriters.CpuOptDll), Comp(bundled),
                    "CPU optimizations", runtimeLogs: [Path.Combine(cpuOpt, ConfigurationWriters.CpuOptLog)]);
                AddText(Path.Combine(cpuOpt, ConfigurationWriters.CpuOptIni), ConfigurationWriters.CpuOpt(profile),
                    "CPU optimization settings");
            }
            AddIni(Path.Combine(module, "DcsQvCull.ini"), ConfigurationWriters.DcsQvCull(profile, shaderCacheDirectory, EngineOptimizations.EmulatedListsMatter(module), hrtf, DcsPixelDensity(current.Get("VR", "pixel_density"))), "DCS engine optimization settings");
            // Its presence is the switch: the hook loads this scene while a mission runs.
            if (profile.UsesMenuHangarUnload)
                AddText(Path.Combine(module, ConfigurationWriters.EmptyMenuScene), ConfigurationWriters.EmptyMenuSceneText(), "Empty scene for the VR menu during a mission");
            // Written last, removed first on restore: the hook never points at a module that is gone.
            Add(Path.Combine(scripts, "Hooks", "DcsQvCull.lua"), Comp(Path.Combine(engine, "DcsQvCull.lua")), "DCS engine optimizations hook");
        }

        // The pilot's own registered install (ownQuadViews) goes the way of another provider folder: its own manifest made
        // explicit, its own DLL in its own folder, so it reads its own settings.cfg; nothing of it is copied or written. The
        // registered copy is turned off for this DCS, so it does not load a second time above the chain.
        if (profile.QuadViews == QuadProvider.QuadViewsFoveated || ownQuadViews is not null)
        {
            var useBundledProvider = ownQuadViews is null && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory);
            var provider = RequireDirectory(ownQuadViews is not null ? Path.GetDirectoryName(ownQuadViews) : useBundledProvider ? components.QuadViewsDirectory : profile.QuadViewsLayerDirectory, "Quad Views provider unavailable.");
            var manifest = ownQuadViews ?? Directory.EnumerateFiles(provider, "*.json").FirstOrDefault(p => IsLayer(p, "XR_APILAYER_MBUCCHIA_quad_views_foveated"))
                ?? throw new InvalidDataException("Quad-Views-Foveated manifest not found.");
            var explicitManifest = ConfigurationWriters.ExplicitManifest(File.ReadAllText(manifest), manifest);
            if (!useBundledProvider)
            {
                using var alternative = JsonDocument.Parse(explicitManifest);
                var dll = alternative.RootElement.GetProperty("api_layer").GetProperty("library_path").GetString()!;
                dependencies[Path.GetFullPath(manifest)] = Hashing.FileSha256Cached(manifest);
                dependencies[dll] = Hashing.FileSha256Cached(dll);
            }
            if (useBundledProvider)
            {
                var node = System.Text.Json.Nodes.JsonNode.Parse(explicitManifest)!;
                var sourceDll = node["api_layer"]!["library_path"]!.GetValue<string>();
                var deployedDll = PathPolicy.UnderRoot(profileRoot, "quadviews/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll");
                Add(deployedDll, Comp(sourceDll), "Software Quad Views provider");
                node["api_layer"]!["library_path"] = deployedDll;
                explicitManifest = node.ToJsonString(JsonData.Options);
                var settings = PathPolicy.UnderRoot(profileRoot, "quadviews/settings.cfg");
                AddText(settings, File.ReadAllText(PathPolicy.UnderRoot(provider, "settings.cfg")) + "\n" + ConfigurationWriters.QuadViews(profile), "Profile Quad Views settings");
                environment["DCSVR_QUAD_SETTINGS"] = settings;
                if (profile.SupportsHeadFocus && profile.UsesEngineModule) environment["DCSVR_HEAD_FOCUS"] = "1";
            }
            AddText(PathPolicy.UnderRoot(layersRoot, "quad-views.json"), explicitManifest, ownQuadViews is not null ? "Your own Quad Views, in its place among the profile's layers" : "Profile Quad Views manifest");
            layerNames.Add("XR_APILAYER_MBUCCHIA_quad_views_foveated");
            environment["DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated"] = "1";
            // The pilot's registered copy is turned off by the variable its own manifest names (OwnQuadViewsInstall only
            // asks for one): an install naming another would otherwise load on top as well (review 2026-12-13).
            if (ownQuadViews is not null && GazeBridge.DisableVariable(File.ReadAllText(manifest)) is { } ownDisable) environment[ownDisable] = "1";
        }
        // The pilot's own Quad Views for any other profile: turned off below when a layer of ours loads without it
        // (OwnQuadViewsOff), else left as installed.

        if (LoadsOfxr(profile))
        {
            // The fork build is used whenever it is available; the upstream package is only a fallback for stereo
            // profiles in development fixtures, because software Quad Views needs the fork's submitted-only swapchains.
            var forkDll = components.OfxrLayerDll is { } built && File.Exists(built) ? built : null;
            if (forkDll is null && profile.QuadViews == QuadProvider.QuadViewsFoveated)
                throw new InvalidDataException("Framegen needs the OFXR layer in components/ofxr. Rebuild the release with scripts/build-ofxr-djules75.ps1.");
            var ofxr = forkDll is null ? RequireDirectory(components.OfxrDirectory, "OFXR package has not been imported.") : null;
            var dll = PathPolicy.UnderRoot(profileRoot, "ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll");
            Add(dll, Comp(forkDll ?? PathPolicy.UnderRoot(ofxr!, "ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll")), "OFXR framegen");
            AddIni(PathPolicy.UnderRoot(profileRoot, "ofxr/ofxr_bridge.ini"), ConfigurationWriters.Ofxr(profile, Path.GetDirectoryName(exe)), "Framegen settings");
            AddText(PathPolicy.UnderRoot(layersRoot, "ofxr.json"), ConfigurationWriters.LayerManifest("XR_APILAYER_XRFrameBridge_diagnostic", dll, forkDll is null ? 116 : 401, "DCS Control · OFXR Bridge"), "Profile OFXR manifest");
            layerNames.Add("XR_APILAYER_XRFrameBridge_diagnostic");
        }
        if (!profile.Desktop) environment["XRFG_DISABLE_OFXR_BRIDGE"] = "1";

        // The loader places implicit layers above every explicit one. An implicit gaze bridge would therefore sit
        // above Quad Views and Cheeky, and their eye-gaze calls would never reach it. Disable the implicit
        // registration for this process and load the same library explicitly, last, next to the runtime.
        // The pilot's own Quad Views in the chain takes its gaze from the same bridge, so it goes below it too, on any route;
        // a bridge that cannot be turned off for one process then stays where Windows loads it.
        if ((GazeBridge.Uses(profile) || ownQuadViews is not null) && GazeBridge.Find(inventory) is { } gaze
            && (GazeBridge.Required(profile) || GazeBridge.DisableVariable(File.ReadAllText(gaze.ManifestPath)) is not null))
        {
            var gazeText = File.ReadAllText(gaze.ManifestPath);
            var disable = GazeBridge.DisableVariable(gazeText)
                ?? throw new InvalidDataException("The gaze bridge manifest has no disable_environment, so it cannot be ordered below Quad Views: " + gaze.ManifestPath);
            var gazeManifest = ConfigurationWriters.ExplicitManifest(gazeText, gaze.ManifestPath);
            AddText(PathPolicy.UnderRoot(layersRoot, "gaze-bridge.json"), gazeManifest, "Profile gaze bridge manifest (below Quad Views)");
            using (var parsed = JsonDocument.Parse(gazeManifest))
            {
                var gazeDll = parsed.RootElement.GetProperty("api_layer").GetProperty("library_path").GetString()!;
                dependencies[gazeDll] = Hashing.FileSha256Cached(gazeDll);
            }
            dependencies[Path.GetFullPath(gaze.ManifestPath)] = Hashing.FileSha256Cached(gaze.ManifestPath);
            environment[disable] = "1";
            layerNames.Add(gaze.Name!);
        }
        // Ultraleap's hand tracking is a registered (implicit) layer, and the loader puts every registered layer above the
        // ones enabled here: above Quad Views, DCS asks for quad views and gets only the stereo configuration (GitHub
        // #20). It works below Quad Views, as with a registered Quad Views install, so for this DCS it is turned off as a
        // registered layer and loaded again directly below Quad Views. Not last: OFXR (frame generation) asks the layer
        // below it for a global function before that layer has an instance, and Ultraleap crashes on that (GitHub #35),
        // so it stays above OFXR and every layer the bundle adds below Quad Views. Other games keep it as it is.
        // Every registration of it is turned off for this DCS, also one turned off in Windows: turned on again there while
        // this profile stays applied, it would otherwise load above Quad Views (#20) next to, or instead of, the copy below.
        // Launch DCS sees that change and applies the profile again (ControlService.RegisteredLayerChange). The same below the
        // pilot's own Quad Views moved into the chain.
        if (layerNames.Contains(QuadViewsLayerName, StringComparer.OrdinalIgnoreCase)) LoadHandsBelow("XR_APILAYER_MBUCCHIA_quad_views_foveated");
        void LoadHandsBelow(string provider)
        {
            var handsPlan = HandTrackingLayer.Plan(inventory);
            foreach (var off in handsPlan.DisableVariables) environment[off] = "1";
            if (handsPlan.Load is { } hands && !layerNames.Contains(hands.Name!, StringComparer.OrdinalIgnoreCase))
            {
                var handsText = File.ReadAllText(hands.ManifestPath);
                var handsManifest = ConfigurationWriters.ExplicitManifest(handsText, hands.ManifestPath);
                AddText(PathPolicy.UnderRoot(layersRoot, "hand-tracking.json"), handsManifest, "Profile hand tracking manifest (below Quad Views)");
                using (var parsed = JsonDocument.Parse(handsManifest))
                {
                    var handsDll = parsed.RootElement.GetProperty("api_layer").GetProperty("library_path").GetString()!;
                    dependencies[handsDll] = Hashing.FileSha256Cached(handsDll);
                }
                dependencies[Path.GetFullPath(hands.ManifestPath)] = Hashing.FileSha256Cached(hands.ManifestPath);
                layerNames.Insert(layerNames.IndexOf(provider) + 1, hands.Name!);
            }
        }
        // Pupil shift is the first of the layers enabled here, the nearest to DCS among them. Layers registered in Windows
        // that this profile neither moves nor turns off (OpenKneeboard, motion compensation...) still load above all of
        // them, between DCS and Pupil shift.
        // It changes only what DCS renders and puts the runtime's own poses and FOVs back on the submitted views, so
        // every layer below it sees the frame as if it were not there. The same layer
        // carries Depth boost and publishes the gaze for Visual realism, so it is deployed for any of them. For 3D audio's
        // head pose alone it is optional: without the component 3D audio follows DCS's own head direction.
        if (LoadsPerceptionLayer(profile, components.PupilShiftDll is { } optional && File.Exists(optional)))
        {
            var source = components.PupilShiftDll is { } built && File.Exists(built) ? built : throw new InvalidDataException("The pupil shift layer is unavailable.");
            var folder = PathPolicy.UnderRoot(profileRoot, "pupilshift");
            var dll = PathPolicy.UnderRoot(folder, "XR_APILAYER_DCSVR_pupil_shift.dll");
            // PupilShift.<pid>.log: written by a DCS started while an earlier one still held PupilShift.log.
            Add(dll, Comp(source), "Pupil shift OpenXR layer", runtimeLogs: [PathPolicy.UnderRoot(folder, "PupilShift.log"), Path.Combine(folder, "PupilShift.*.log")]);
            var pupilIni = ConfigurationWriters.PupilShift(profile, pupilIpd);
            Add(PathPolicy.UnderRoot(folder, "PupilShift.ini"), new UTF8Encoding(false).GetBytes(pupilIni), "Pupil shift settings", iniValues: IniFile.Parse(pupilIni));
            AddText(PathPolicy.UnderRoot(layersRoot, "pupil-shift.json"), ConfigurationWriters.LayerManifest("XR_APILAYER_DCSVR_pupil_shift", dll, 1, "DCS Control · pupil shift"), "Profile pupil shift manifest");
            layerNames.Insert(0, "XR_APILAYER_DCSVR_pupil_shift");
        }
        // VectorXR is an implicit layer that sits above every add-on here: its frame generation, Quadviews and Depth
        // would stack on Framegen, Quad Views, Cheeky and Depth boost (two frame generators, two Quad Views providers). It
        // is turned off for DCS started with any VR profile; other games keep it. Also with none of our layers in the chain
        // (OwnQuadViewsOff, GitHub #65): the pilot's own Quad Views then stays on, and VectorXR's Quadviews would stack on it.
        // Keep VectorXR head rotation keeps it, for its Pivot module only (Checks reads its settings, VectorXr.Checks), but
        // not where Windows registers it: on top of the chain VectorXR 0.21 takes XR_VARJO_quad_views for itself (it cannot
        // see that the Quad Views below provides it) and DCS falls back to full-size stereo (rig 2026-12-03, run 0848). Every
        // registration stays off for this DCS and the same library is loaded explicitly BELOW Quad Views, as Ultraleap is:
        // above OFXR with frame generation (OFXR and the runtime get the real head), else above the eye-tracker bridge or
        // at the bottom of the chain. Quad Views and Pupil shift then see the turned head; at xrEndFrame VectorXR turns the
        // submitted views back (rig runs 0916 / 0930: Pivot exact, quad views kept, focus follows the gaze).
        if (!profile.Desktop)
        {
            var vectorPlan = HandTrackingLayer.PlanFor(inventory, VectorXr.LayerName);
            environment[VectorXr.DisableVariable] = "1";
            foreach (var off in vectorPlan.DisableVariables) environment[off] = "1";
            if (profile.KeepsVectorXr && vectorPlan.Load is { } vector && !layerNames.Contains(vector.Name!, StringComparer.OrdinalIgnoreCase))
            {
                var vectorManifest = ConfigurationWriters.ExplicitManifest(File.ReadAllText(vector.ManifestPath), vector.ManifestPath);
                AddText(PathPolicy.UnderRoot(layersRoot, "vectorxr.json"), vectorManifest, "Profile VectorXR manifest (below Quad Views)");
                using (var parsed = JsonDocument.Parse(vectorManifest))
                {
                    var vectorDll = parsed.RootElement.GetProperty("api_layer").GetProperty("library_path").GetString()!;
                    dependencies[vectorDll] = Hashing.FileSha256Cached(vectorDll);
                }
                dependencies[Path.GetFullPath(vector.ManifestPath)] = Hashing.FileSha256Cached(vector.ManifestPath);
                layerNames.Insert(VectorXr.InsertAt(layerNames), vector.Name!);
                // VectorXR's own Quadviews gives DCS its quad views (GitHub #82): the same for Ultraleap, below VectorXR.
                if (VectorXr.RunsQuadViews(profile, inventory)) LoadHandsBelow(vector.Name!);
            }
        }
        // Other programs' layers the pilot turned off for DCS (VR add-ons page): each by its own
        // disable_environment, so other games keep it. Also in Optimizations only: those are the pilot's choice.
        foreach (var off in OtherLayers.LaunchDisables(profile, inventory)) environment[off] = "1";
        if (OwnQuadViewsOff(profile, layerNames))
        {
            environment["DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated"] = "1";
            // A registered install whose manifest names another variable is turned off by that one.
            foreach (var layer in inventory.Layers)
                if (OwnQuadViewsDisable(layer) is { } ownOff) environment[ownOff] = "1";
        }
        if (layerNames.Count > 0)
        {
            environment["XR_API_LAYER_PATH"] = layersRoot;
            environment["XR_ENABLE_API_LAYERS"] = string.Join(';', layerNames);
        }
        else if (!profile.Desktop) { environment["XR_API_LAYER_PATH"] = ""; environment["XR_ENABLE_API_LAYERS"] = ""; }
        AddText(PathPolicy.UnderRoot(profileRoot, "profile.json"), JsonData.Serialize(savedProfile ?? profile), "Reproducible profile");
        if (appliedFovea is not null) AddText(PathPolicy.UnderRoot(profileRoot, AppliedFovea.FileName), JsonData.Serialize(appliedFovea), "Focus area values read from Pimax Play");
        AddText(PathPolicy.UnderRoot(profileRoot, "launch.json"), JsonData.Serialize(new LaunchConfiguration(exe, environment, dependencies, File.Exists(autoexec) ? [] : [autoexec])), "Profile launch environment");
        return new(profile.Id, profile.Name, files, environment, exe);

        // VR.custom_IPD in millimetres ("64" or 64); null outside 40-90 mm.
        static double? CustomIpd(string? raw) =>
            raw is not null && double.TryParse(raw.Trim().Trim('"'), System.Globalization.NumberStyles.Float, CultureInfo.InvariantCulture, out var mm) && mm is >= 40 and <= 90 ? mm : null;
        // VR.pixel_density as the engine module takes it (dlss_views/detour.inc, UsableDensity): null at 1, when DCS has none and
        // for anything its option cannot be.
        static double? DcsPixelDensity(string? raw) =>
            double.TryParse(raw?.Trim().Trim('"'), System.Globalization.NumberStyles.Float, CultureInfo.InvariantCulture, out var density) && Math.Round(density, 6) is >= 0.1 and <= 10 and not 1 and var own ? own : null;
        void AddText(string path, string content, string purpose) => Add(path, new UTF8Encoding(false).GetBytes(content), purpose);
        // Read by GetPrivateProfileString, which takes a file without a BOM as the ANSI code page: UTF-16 with a BOM keeps
        // paths with accented or Cyrillic letters (the DCS folder, Saved Games) intact.
        void AddIni(string path, string content, string purpose) => Add(path, (byte[])[.. Encoding.Unicode.GetPreamble(), .. Encoding.Unicode.GetBytes(content)], purpose);
        // A copied component: in Live mode the hash its .sha256 names, without reading the file (it is not written live).
        FileContent Comp(string path) => live && File.Exists(path + ".sha256")
            ? FileContent.Verified(path, File.ReadAllText(path + ".sha256").Trim().ToLowerInvariant(), new FileInfo(path).Length)
            : Component(path);
        void AddLoader(string source)
        {
            // dxgi.dll is the only loader: the version.dll fallback is flagged by Microsoft Defender and is not distributed.
            // Another program's dxgi.dll (ReShade, an overlay) is backed up the first time and replaced; Restore
            // originals brings it back. Removed last on restore (reverse order), after Cheeky's own files.
            const string loader = "dxgi.dll";
            Add(PathPolicy.UnderRoot(bin, loader), Comp(PathPolicy.UnderRoot(source, loader)), "Cheeky loader " + loader,
                runtimeLogs: new[] { "CheekyFoveatedDLSS-Loader.log", "CheekyFoveatedDLSS/CheekyFoveatedDLSS-Host.log", "CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log",
                    "CheekyFoveatedDLSS/CheekyFoveatedDLSS-Host.prev.log", "CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.prev.log" }
                    .Select(log => PathPolicy.UnderRoot(bin, log)).ToArray());
            // The pilot's own dxgi.dll (ReShade, an overlay) keeps working: the loader chains to bin\dxgi2.dll, so it is
            // installed there; Back to stock DCS removes this copy and puts the original back as dxgi.dll.
            if (chainedDxgi is not null)
                Add(PathPolicy.UnderRoot(bin, "dxgi2.dll"), chainedDxgi, "Your own dxgi.dll (ReShade, an overlay), loaded after the DLSS 5 loader");
        }
        void Add(string path, FileContent content, string purpose, IReadOnlyList<LuaValueChange>? luaChanges = null, IReadOnlyDictionary<string, string>? iniValues = null, IReadOnlyList<string>? runtimeLogs = null)
        {
            // Every destination lives below a folder the user selected or the app owns; links below it are refused
            // now and again at apply/restore time, links above it (moved installs) are accepted.
            var managed = Path.GetFullPath(managedRoot);
            var root = new[] { bin, Path.GetDirectoryName(optionsPath)!, scripts, managed }
                .FirstOrDefault(r => Path.GetFullPath(path).StartsWith(r.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase));
            PathPolicy.RejectReparsePoints(path, root);
            // An existing file is never a conflict: Apply backs up its original the first time and overwrites it.
            // Live mode reads the installed hash of the live files only (the files it may write; each is checked again
            // against its record before the write, OriginalsStore.UpdateInstalledLive).
            var before = File.Exists(path) && (!live || LiveSettings.Files.Contains(Path.GetFileName(path), StringComparer.OrdinalIgnoreCase)) ? Hashing.FileSha256Cached(path) : null;
            files.Add(new(path, before, content, purpose, luaChanges, IniValues: iniValues, RuntimeLogs: runtimeLogs, Root: root,
                OwnedLocation: root is not null && root.Equals(managed, StringComparison.OrdinalIgnoreCase)));
        }
    }

    /// <summary>The registered (implicit) layers <see cref="Build"/> loads again in its own place for this profile, by name:
    /// the eye-tracker bridge, Ultraleap hand tracking and VectorXR (Keep VectorXR head rotation). Read from the inventory alone, as Build decides it.
    /// <paramref name="perceptionLayerPresent"/>: as for <see cref="LoadsOwnLayers"/> (it decides whether the pilot's own
    /// Quad Views is moved into the chain, which brings the bridge and Ultraleap below it).</summary>
    public static IReadOnlyList<string> RegisteredLayersLoaded(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true)
    {
        var names = new List<string>();
        var own = OwnQuadViewsInChain(profile, inventory, perceptionLayerPresent) is not null;
        if ((GazeBridge.Uses(profile) || own) && GazeBridge.Find(inventory) is { Name: { } gaze } bridge)
        {
            try { if (GazeBridge.DisableVariable(File.ReadAllText(bridge.ManifestPath)) is not null) names.Add(gaze); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { }
        }
        if ((profile.QuadViews == QuadProvider.QuadViewsFoveated || own || VectorXr.RunsQuadViews(profile, inventory)) && HandTrackingLayer.Plan(inventory).Load is { Name: { } hands }) names.Add(hands);
        if (profile.KeepsVectorXr && HandTrackingLayer.PlanFor(inventory, VectorXr.LayerName).Load is { Name: { } vector }) names.Add(vector);
        // The pilot's own Quad-Views-Foveated moved into the chain: turning it on or off in Windows is named as such
        // (review 2026-12-13). The bundled copy, under the same name, is no registered layer.
        if (own) names.Add(QuadViewsLayerName);
        return names;
    }

    /// <summary>What the pilot calls a registered layer <see cref="Build"/> moves; null for any other layer name.</summary>
    public static string? RegisteredLayerTitle(string layerName) =>
        layerName.Equals(HandTrackingLayer.LayerName, StringComparison.OrdinalIgnoreCase) ? "Ultraleap hand tracking"
        : layerName.Equals(VectorXr.LayerName, StringComparison.OrdinalIgnoreCase) ? "VectorXR"
        : GazeBridge.IsGazeLayerName(layerName) ? "the eye-tracker bridge (" + layerName + ")"
        : layerName.Equals(QuadViewsLayerName, StringComparison.OrdinalIgnoreCase) ? "your own Quad Views (Quad-Views-Foveated)" : null;

    /// <summary>Quad-Views-Foveated's layer name: the bundled copy and the pilot's own registered install.</summary>
    public const string QuadViewsLayerName = "XR_APILAYER_MBUCCHIA_quad_views_foveated";

    /// <summary>Whether DCS started with this profile gets DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated, which turns off
    /// the pilot's own Quad Views (Quad-Views-Foveated registered in Windows) for DCS only. <paramref name="layerNames"/> is
    /// the chain <see cref="Build"/> enables. Off when the profile picks a Quad Views provider (bundled, another folder,
    /// Pimax's own): that one runs alone. Off when a layer of ours loads and the pilot's own Quad Views is not moved into
    /// the chain (<see cref="OwnQuadViewsInChain"/>: DLSS 5 or Foveated Super Resolution in stereo, or no usable registered
    /// install): a registered layer loads above every enabled one, so it would sit between DCS and Pupil shift, Cheeky or
    /// OFXR. Left on for Optimizations only; for a VR profile with Quad Views off and none of our layers (Engine
    /// Optimizations, CPU optimizations, the color modes): nothing of ours is in the chain, so DCS keeps the pilot's own Quad
    /// Views as on any other day; and when it is in the chain (its name among the layers with Quad Views off), where the
    /// variable only keeps the registered copy from loading a second time (GitHub #65).</summary>
    public static bool OwnQuadViewsOff(VrProfile profile, IReadOnlyCollection<string> layerNames) =>
        !profile.Desktop && (profile.QuadViews != QuadProvider.None || layerNames.Count > 0 && !layerNames.Contains(QuadViewsLayerName, StringComparer.OrdinalIgnoreCase));

    /// <summary><see cref="OwnQuadViewsOff(VrProfile, IReadOnlyCollection{string})"/> without building a plan, for the
    /// page: the same rule on <see cref="LoadsOwnLayers"/> and <see cref="OwnQuadViewsInChain"/>.
    /// <paramref name="perceptionLayerPresent"/>: the distribution has the pupil shift layer (3D audio's head pose alone
    /// loads it only then).</summary>
    public static bool OwnQuadViewsOff(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent)
    {
        profile = profile.ForLaunch();
        return !profile.Desktop && (profile.QuadViews != QuadProvider.None
            || LoadsOwnLayers(profile, inventory, perceptionLayerPresent) && OwnQuadViewsInChain(profile, inventory, perceptionLayerPresent) is null);
    }

    /// <summary>The manifest of the pilot's own Quad-Views-Foveated install that <see cref="Build"/> loads in its place in
    /// this profile's chain (GitHub #65); null when none is. A VR profile with Quad Views off whose features add a layer of
    /// ours (frame generation, the headset panel, Pupil shift, eye-focus blur or G vision following the eyes, the per-view
    /// DLSS presets, 3D audio's head tracking, VectorXR head rotation) would otherwise turn it off. In the chain it runs
    /// where the bundled Quad Views would (below Pupil shift, above OFXR, Ultraleap and the eye-tracker bridge), from its
    /// own folder with its own settings.cfg. Not with DLSS 5 or Foveated Super Resolution in stereo (Cheeky needs stereo),
    /// not with frame generation while its Turbo mode is on (frames stall, <see cref="OwnQuadTurbo"/>), not while VectorXR
    /// gives DCS its quad views (<see cref="VectorXr.RunsQuadViews"/>),
    /// and only for an install registered and on in Windows whose manifest names its disable_environment (so the registered
    /// copy can be turned off for this DCS).</summary>
    public static string? OwnQuadViewsInChain(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent)
    {
        profile = profile.ForLaunch();
        return !profile.Desktop && profile.QuadViews == QuadProvider.None && !profile.UsesCheeky && LoadsOwnLayers(profile, inventory, perceptionLayerPresent)
            && !OwnQuadTurbo.TurnsOwnQuadViewsOff(profile, inventory) && !VectorXr.RunsQuadViews(profile, inventory)
            ? OwnQuadViewsInstall(inventory) : null;
    }

    /// <summary>The manifest of a Quad-Views-Foveated install registered and on in Windows that can be turned off for one
    /// process (its manifest names a disable_environment); null when there is none.</summary>
    public static string? OwnQuadViewsInstall(InventorySnapshot inventory) => OwnQuadViewsLayer(inventory) is { } layer ? Path.GetFullPath(layer.ManifestPath) : null;

    /// <summary>The registration <see cref="OwnQuadViewsInstall"/> takes.</summary>
    internal static LayerFact? OwnQuadViewsLayer(InventorySnapshot inventory) => inventory.Layers.FirstOrDefault(l => OwnQuadViewsDisable(l) is not null);

    /// <summary>The variable that turns off this Quad-Views-Foveated registration for one process; null for any other
    /// layer, one off in Windows, or one that names none.</summary>
    internal static string? OwnQuadViewsDisable(LayerFact layer)
    {
        if (!layer.Enabled || !layer.LibraryExists || !string.Equals(layer.Name, QuadViewsLayerName, StringComparison.OrdinalIgnoreCase)) return null;
        try { return File.Exists(layer.ManifestPath) ? GazeBridge.DisableVariable(File.ReadAllText(layer.ManifestPath)) : null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }

    /// <summary>Build enables at least one OpenXR layer for this launch profile: the conditions of its layer blocks, in their
    /// order (Cheeky, bundled Quad Views, OFXR, eye-tracker bridge, Ultraleap, pupil shift, VectorXR). A new layer block
    /// adds its condition here; the planner tests compare this with Build's chain.</summary>
    public static bool LoadsOwnLayers(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent) =>
        profile.UsesCheeky || profile.QuadViews == QuadProvider.QuadViewsFoveated || LoadsOfxr(profile)
        || GazeBridge.Required(profile) && GazeBridge.Find(inventory) is not null
        || LoadsPerceptionLayer(profile, perceptionLayerPresent)
        || !profile.Desktop && profile.KeepsVectorXr && HandTrackingLayer.PlanFor(inventory, VectorXr.LayerName).Load is not null;

    /// <summary>OFXR is loaded: frame generation, or the headset panel or Fast head-turn compensation without it.</summary>
    internal static bool LoadsOfxr(VrProfile profile) => profile.FrameGen != FrameGeneration.Off || profile.UsesHeadsetPanel || profile.UsesHeadTurnCompensation;

    /// <summary>The pupil shift layer is loaded: a feature needs it, or 3D audio's head pose and the component is there.</summary>
    internal static bool LoadsPerceptionLayer(VrProfile profile, bool componentPresent) =>
        profile.UsesPerceptionLayer && (profile.PerceptionLayerRequired || componentPresent);

    /// <summary>A component file to copy. One the release ships with its .sha256 (ControlService checks those before it
    /// plans) is planned with exactly the hash that file names (<see cref="FileContent.FromFile(string, string)"/>): what
    /// Apply writes is then the file that was checked, or nothing.</summary>
    internal static FileContent Component(string path) =>
        File.Exists(path + ".sha256") ? FileContent.FromFile(path, File.ReadAllText(path + ".sha256").Trim()) : FileContent.FromFile(path);
    internal static string RequireDirectory(string? path, string error) => path is not null && Directory.Exists(path) ? Path.GetFullPath(path) : throw new InvalidDataException(error);
    private static bool IsLayer(string path, string name)
    {
        try { using var document = JsonDocument.Parse(File.ReadAllText(path)); return document.RootElement.GetProperty("api_layer").GetProperty("name").GetString() == name; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or KeyNotFoundException or InvalidOperationException or ArgumentException) { return false; }
    }
}

/// <summary>Locates an enabled implicit eye-gaze bridge (OpenXR-Eye-Trackers) for the SteamVR/Sboys route.</summary>
public static class GazeBridge
{
    /// <summary>An installed bridge has its place in this profile's chain: SteamVR's runtime, an eye-tracked focus and a layer that reads it.</summary>
    public static bool Uses(VrProfile profile) =>
        profile.Runtime == RuntimeKind.SboysSteamVr && profile.Gaze == GazeMode.EyeTracked && (profile.QuadViews != QuadProvider.None || profile.UsesCheeky);

    /// <summary>The route may need the bridge (an older Sboys driver). Another SteamVR headset gives SteamVR its gaze through
    /// its own driver, or has none: a bridge is used when there is one, never asked for.</summary>
    public static bool Required(VrProfile profile) => Uses(profile) && !profile.OnSteamVrHeadset;

    public static bool IsGazeLayer(LayerFact layer) => layer.Name is { } name && IsGazeLayerName(name);

    public static bool IsGazeLayerName(string name) =>
        name.Contains("eye_trackers", StringComparison.OrdinalIgnoreCase) || name.Contains("eyetrackers", StringComparison.OrdinalIgnoreCase);

    /// <summary>
    /// Sboys 1.3 creates a SteamVR eye-tracking component, and SteamVR/OpenXR then reports
    /// XR_EXT_eye_gaze_interaction support (verified 2026-10-03 on a Crystal Super: supportsEyeGazeInteraction = 1).
    /// Quad Views reads gaze through that extension, so no separate bridge is needed. Major and minor only: "1.3" has no
    /// build number and would sort below 1.3.0.
    /// </summary>
    public static bool RuntimeProvidesGaze(InventorySnapshot inventory) =>
        inventory.Drivers.Any(d => d.Name.Contains("customheadset", StringComparison.OrdinalIgnoreCase) && !d.Blocked
            && Version.TryParse((d.Version ?? "").Split('-')[0], out var version) && (version.Major, version.Minor) is ( > 1, _) or (1, >= 3) && !(d.Version ?? "").Contains('-'));

    public static LayerFact? Find(InventorySnapshot inventory) =>
        inventory.Layers.FirstOrDefault(l => l.Enabled && l.LibraryExists && l.Name is not null && IsGazeLayer(l));

    public static string? DisableVariable(string manifest)
    {
        try
        {
            using var document = JsonDocument.Parse(manifest);
            if (!document.RootElement.GetProperty("api_layer").TryGetProperty("disable_environment", out var value)) return null;
            var name = value.GetString();
            return !string.IsNullOrWhiteSpace(name) && name.All(c => char.IsAsciiLetterOrDigit(c) || c == '_') ? name : null;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return null; }
    }

    /// <summary>Implicit layers the profile controls. Any other enabled implicit layer loads above the profile layers.</summary>
    public static bool IsManaged(LayerFact layer, VrProfile profile) =>
        layer.Name is "XR_APILAYER_MBUCCHIA_quad_views_foveated" or "XR_APILAYER_CHEEKY_foveated_dlss" or "XR_APILAYER_XRFrameBridge_diagnostic"
        || (Uses(profile) && IsGazeLayer(layer));
}

/// <summary>Ultraleap's hand tracking layer, registered in Windows: with the bundled Quad Views it is loaded below it.</summary>
public static class HandTrackingLayer
{
    public const string LayerName = "XR_APILAYER_ULTRALEAP_hand_tracking";
    public static LayerFact? Find(InventorySnapshot inventory) =>
        inventory.Layers.FirstOrDefault(l => l.Enabled && l.LibraryExists && string.Equals(l.Name, LayerName, StringComparison.OrdinalIgnoreCase));

    /// <param name="Load">The registration loaded below Quad Views; null when none is on in Windows, or when one that is on
    /// has no disable_environment (it loads above Quad Views whatever this DCS is told, and a second copy below would load
    /// it twice).</param>
    /// <param name="DisableVariables">The disable_environment of every registration (HKLM and HKCU, on or off in Windows),
    /// set for this DCS so no registered copy loads above Quad Views.</param>
    public sealed record HandsPlan(LayerFact? Load, IReadOnlyList<string> DisableVariables);

    /// <summary>What the bundled Quad Views does with Ultraleap's registrations for DCS.</summary>
    public static HandsPlan Plan(InventorySnapshot inventory) => PlanFor(inventory, LayerName);

    /// <summary>The same for any registered layer loaded again in a place of its own (VectorXR, <see cref="VectorXr"/>).</summary>
    internal static HandsPlan PlanFor(InventorySnapshot inventory, string layerName)
    {
        var registrations = inventory.Layers.Where(l => string.Equals(l.Name, layerName, StringComparison.OrdinalIgnoreCase)).ToArray();
        var variables = new List<string>();
        var stuck = false;
        foreach (var layer in registrations)
        {
            string? variable = null;
            try { variable = GazeBridge.DisableVariable(File.ReadAllText(layer.ManifestPath)); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { }
            if (variable is not null) { if (!variables.Contains(variable, StringComparer.OrdinalIgnoreCase)) variables.Add(variable); }
            // The loader cannot skip it for one process: it loads where it is.
            else if (layer.Enabled && layer.LibraryExists) stuck = true;
        }
        return new(stuck ? null : registrations.FirstOrDefault(l => l.Enabled && l.LibraryExists), variables);
    }
}
