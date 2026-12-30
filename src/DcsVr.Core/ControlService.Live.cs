namespace DcsVr.Core;

// Live mode: what the components take in flight is written now, the rest waits for the next launch.
public sealed partial class ControlService
{
    /// <summary>What Live mode wrote since the launch (<see cref="LiveRecordStore"/>).</summary>
    private LiveRecordStore LiveRecords => new(StateRoot);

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
        var hudFix = LiveSettings.HudFixInstalled(journal);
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
            && (!modeChanges || InstalledComparison.FrameCapHolds(launchDraft, journal, inventory));
        var ignoreCap = fgMode && modeChanges;
        var audioOnLive = !applied.Profile.ForLaunch().UsesCpuOptSoundCull && (launchDraft.Desktop || !launchDraft.BinauralLateHeadTracking)
            && inventory.DcsSettings.TryGetValue("sound.main_layout", out var audioLayout) && Binaural.LayoutValue(audioLayout).Equals(Binaural.StereoLayout, StringComparison.OrdinalIgnoreCase);
        // DCS may run: the plan is built as for Launch, without the "close DCS" check (nothing outside the live files is written).
        var live = inventory with { DcsRunning = false };
        // Keep the Lua hook as deployed. Switching head focus live changes only the Quad Views settings. Fast head-turn compensation is
        // planned as DCS started too: OFXR, loaded for it alone, stays until DCS closes (EdgeLead.InFlight writes the switch).
        var liveDraft = draft with { QuadHeadFocus = applied.Profile.QuadHeadFocus, HeadTurnCompensation = applied.Profile.HeadTurnCompensation };
        // DLSS 5 loaded with this DCS: planned on or off as it started, and only its own switch changes in Cheeky's file below.
        var neuralSwitch = LiveSettings.NeuralSwitches(applied.Profile, journal);
        if (neuralSwitch) liveDraft = AsLoaded(liveDraft, applied.Profile, journal);
        var plan = Preview(liveDraft, live, live: !FullLivePlans);
        var atStart = IniFile.Parse(ConfigurationWriters.DcsQvCull(applied.Profile.ForLaunch(), ShaderCacheDirectoryFor(inventory.OptionsPath),
            EngineOptimizations.EmulatedListsMatter(inventory.OptionsPath is null ? null : EngineOptimizations.ModuleDirectory(inventory.OptionsPath))));
        var blocked = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var updates = new List<LiveFileUpdate>();
        var rechecks = new List<LiveRecheck>();
        // What is in effect now (before this write): the applied profile with the settings written live since (R148: not
        // profile.json alone, which keeps the launched values, so a setting written live earlier is not "waiting" when
        // another change in its file waits, and one held back is "waiting" even when the draft is profile.json again).
        var effective = LiveRecords.InEffect(applied);
        var effectLaunch = JsonData.Deserialize<VrProfile>(effective.ToJsonString()).ForLaunch();
        var available = LiveSettings.AvailableFields(applied.Profile, journal, inventory.DcsSettings).ToHashSet(StringComparer.Ordinal);
        var edges = (available.Contains("headTurnCompensation") ? launchDraft : effectLaunch).UsesHeadTurnCompensation;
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
            if (name is LiveSettings.FlowFile or LiveSettings.QuadFile) content = EdgeLead.InFlight(content, name, applied.Profile.ForLaunch(), edges);
            // The eye lead covers the delay of the frame generation that runs: while a change of it waits for the next launch,
            // the lead stays the running one's.
            if (name == LiveSettings.QuadFile && launchDraft with { FrameGen = effectLaunch.FrameGen, FrameGenFactor = fgMode ? launchDraft.FrameGenFactor : effectLaunch.FrameGenFactor } is var running
                && running.QuadSaccadeLeadMs != launchDraft.QuadSaccadeLeadMs)
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
                    { ["exe:DCS.dcsvr_saccade_lead_ms"] = running.QuadSaccadeLeadMs.ToString(System.Globalization.CultureInfo.InvariantCulture) }), content);
            // The picture's size is read when DCS starts VR: another one waits for that and holds back nothing else in the file.
            if (name == LiveSettings.QuadFile && IniFile.Parse(IniFile.Decode(bytes)).TryGetValue(QuadPictureKey, out var runningSize)
                && IniFile.Parse(IniFile.Decode(content)).GetValueOrDefault(QuadPictureKey) != runningSize)
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [QuadPictureKey] = runningSize }), content);
            // PupilShift.ini's Ipd is DCS's custom IPD, which the layer applies while DCS's own option is off. That option
            // (options.lua) changes only at the next launch: until then the layer keeps the eye distance in effect, so a
            // Pupil shift or Depth boost turned off in flight does not drop the pilot's custom IPD (the rest still applies).
            if (!selfWritten && name.Equals(LiveSettings.PupilFile, StringComparison.OrdinalIgnoreCase)
                && InstalledComparison.CustomIpdChanges(plan.Files.Select(f => f.LuaChanges)) != InstalledComparison.CustomIpdChanges(journal.Entries.Select(e => e.LuaChanges))
                && IniFile.Parse(IniFile.Decode(bytes)).TryGetValue(PupilIpdKey, out var ipdInEffect))
                content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [PupilIpdKey] = ipdInEffect }), content);
            // OFXR's Fine-tune keys as the engine module runs the edge repair. One that changes only because that rule
            // flipped (the pilot's own choice is the one in effect) and that OFXR reads only at start (dcs_motion_cover)
            // keeps its installed value: OFXR takes it at the next start anyway, and it does not hold back the file.
            if (!selfWritten && name.Equals(LiveSettings.FlowFile, StringComparison.OrdinalIgnoreCase))
            {
                content = IniFile.Encode(ConfigurationWriters.WithPictureSizeOf(IniFile.Decode(content), IniFile.Decode(bytes)), content);
                var fineTune = ConfigurationWriters.FineTuneValues(launchDraft, FineTuneRuns());
                var installedValues = IniFile.Parse(IniFile.Decode(bytes));
                foreach (var (key, _, get) in ConfigurationWriters.FineTuneKeys)
                    if (get(launchDraft) == get(effectLaunch) && installedValues.TryGetValue(key, out var held) && held != fineTune[key]
                        && !LiveSettings.IsLiveKey(name, key, fineTune[key], null, current, current07, nvidiaFlow, audio, hrtfSets, audioOnLive, fgQuality, fgMode, hudFix))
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
            // [DLSS] DcsPixelDensity is the density DCS started with: one changed in DCS's options since is its next start's.
            if (!selfWritten && name.Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase)
                && IniFile.Parse(IniFile.Decode(bytes)) is var launched && launched.Keys.Any(k => k.StartsWith("DLSS.", StringComparison.OrdinalIgnoreCase)))
                content = IniFile.Encode(ConfigurationWriters.WithDcsPixelDensity(IniFile.Decode(content), launched.GetValueOrDefault(ConfigurationWriters.DcsPixelDensityKey)), content);
            // Quad Views and its focus movement change only at a launch: what the module runs for them (Depth boost's dual camera,
            // the light fixes) keeps its installed value until then, when it would change for that reason alone.
            if (!selfWritten && name.Equals(LiveSettings.EngineFile, StringComparison.OrdinalIgnoreCase) && (draft.Gaze != applied.Profile.Gaze || draft.QuadViews != applied.Profile.QuadViews))
            {
                var started = IniFile.Parse(ConfigurationWriters.DcsQvCull((draft with { Gaze = applied.Profile.Gaze, QuadViews = applied.Profile.QuadViews }).ForLaunch(), ShaderCacheDirectoryFor(inventory.OptionsPath),
                    EngineOptimizations.EmulatedListsMatter(inventory.OptionsPath is null ? null : EngineOptimizations.ModuleDirectory(inventory.OptionsPath))));
                var installed = IniFile.Parse(IniFile.Decode(bytes));
                var held = IniFile.Parse(IniFile.Decode(content)).Where(p => installed.TryGetValue(p.Key, out var now) && now != p.Value && started.GetValueOrDefault(p.Key) == now).ToDictionary(p => p.Key, p => installed[p.Key], StringComparer.OrdinalIgnoreCase);
                if (held.Count > 0) content = IniFile.Encode(IniFile.SetValues(IniFile.Decode(content), held), content);
            }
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
                if (neuralSwitch) after[LiveSettings.NeuralSwitchKey] = launchDraft.NeuralRendering ? "1" : "0";
                // Round focus area: Quad Views reads it at start, so DLSS 5's edge fade keeps the running shape until then too.
                if (draft.QuadRoundFocus != applied.Profile.QuadRoundFocus && before.TryGetValue("CheekyFoveatedDLSS.NrRoundness", out var shape)) after["CheekyFoveatedDLSS.NrRoundness"] = shape;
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
            // Likewise the switch and the focus preset. Foveated Super Resolution's own focus preset waits for the launch.
            if (selfWritten && !neuralSwitch && (changed.Contains(LiveSettings.NeuralSwitchKey, StringComparer.OrdinalIgnoreCase) || changed.Contains(LiveSettings.CenterPresetKey, StringComparer.OrdinalIgnoreCase))) { blocked.Add(name); continue; }
            if (!LiveSettings.Reloads(name, applied.Profile, journal)
                || changed.Any(k => !LiveSettings.IsLiveKey(name, k, after.GetValueOrDefault(k), name == LiveSettings.EngineFile ? atStart.GetValueOrDefault(k) : null, current, current07, nvidiaFlow, audio, hrtfSets, audioOnLive, fgQuality, fgMode, hudFix))) { blocked.Add(name); continue; }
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
        var planned = InstalledComparison.NonLiveSignature(plan, blocked, ignoreCap);
        if (fresh.Count > 0 && !InstalledComparison.SameSignature(planned, InstalledComparison.InstalledSignature(journal, blocked, ignoreCap)))
        {
            var all = already.Concat(fresh).ToList();
            var without = TryNonLiveSignature(Revert(liveDraft, applied.Profile, all), live, blocked, ignoreCap);
            if (without is null) fresh.Clear();
            else if (!InstalledComparison.SameSignature(without, planned))
                fresh = [.. fresh.Where(p => TryNonLiveSignature(Revert(liveDraft, applied.Profile, all.Where(o => o != p)), live, blocked, ignoreCap) is { } one && InstalledComparison.SameSignature(Counted(p, one), Counted(p, without)))];
            // Generated frames that OFXR switched live are in effect also while Quad Views' file waits for another setting: only
            // the eye lead in it, which follows the mode, comes with that file.
            Dictionary<string, string> Counted(string setting, Dictionary<string, string> signature) => setting == "frameGenFactor" && fgMode
                ? signature.Where(p => !Path.GetFileName(p.Key).Equals(LiveSettings.QuadFile, StringComparison.OrdinalIgnoreCase)).ToDictionary() : signature;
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
            // The focus adapter follows DLSS 5 (ProfileValidation.ResolveFeatures).
            if (fresh.Contains("neuralRendering")) effective["quadFocusAdapter"] = draftNode["quadFocusAdapter"]?.DeepClone();
            LiveRecords.Save(applied.Profile, Originals.ReadCurrent() ?? journal, effective);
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

    /// <summary><paramref name="draft"/> with <paramref name="settings"/> set back to the applied profile's values.</summary>
    private static VrProfile Revert(VrProfile draft, VrProfile applied, IEnumerable<string> settings)
    {
        var a = JsonData.ProfileNode(draft);
        var b = JsonData.ProfileNode(applied);
        foreach (var name in settings) a[name] = b[name]?.DeepClone();
        return JsonData.Deserialize<VrProfile>(a.ToJsonString());
    }
    private const string PupilIpdKey = "PupilShift.Ipd";
    private const string QuadPictureKey = "exe:DCS.stereo_output_multiplier";
    /// <summary>Tests: Live mode plans as Launch does (every file read and verified), to compare its outcome with the
    /// light plans.</summary>
    internal bool FullLivePlans { get; set; }
    private Dictionary<string, string>? TryNonLiveSignature(VrProfile profile, InventorySnapshot inventory, IReadOnlySet<string> blocked, bool ignoreCap = false)
    {
        try { return InstalledComparison.NonLiveSignature(Preview(profile, inventory, live: !FullLivePlans), blocked, ignoreCap); }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }
}
