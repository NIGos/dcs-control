using System.Globalization;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

public static partial class ConfigurationWriters
{
    internal const string CpuOptDll = "dcs_cpu_opt.dll";
    /// <summary>[D3D] BillboardPack written for Packed distant trees: 272 = K16 + 256, the flat tree shadows packed too
    /// (NVIDIA only, the module checks). Flown on an rc build 2026-12-06 (final audit A1, run 20261206-1753): 542 flat
    /// argument checks, 0 failed, 0 anomalies, -0.33 ms in the flat shadow pass (F-4E Germany cockpit); the final
    /// payload's confirmation flight: final audit E2/E3.</summary>
    public const int BillboardPackOn = 272;
    /// <summary>[D3D] TreesByLimit written for Packed distant trees: 3 = the packing steps aside while the render thread
    /// limits and the GPU has room, only while every tree buffer is pinned ([D3D] BillboardPinAtCreation=1).</summary>
    public const int TreesByLimitOn = 3;
    /// <summary>[D3D] TreeCull written for Cull hidden distant trees: 2 = the cull only while the GPU limits the frame (3, always, is for
    /// measuring only). It sits on Packed distant trees, so it is always written next to <see cref="TreesByLimitOn"/>.</summary>
    public const int TreeCullOn = 2;
    internal const string CpuOptIni = "DcsCpuOpt.ini";
    internal const string CpuOptLog = "DcsCpuOpt.log";
    /// <summary>The scene Unload menu hangar loads while a mission runs, next to the engine module (the hook looks for it).</summary>
    internal const string EmptyMenuScene = "empty-menu-scene.lua";
    /// <summary>How that file starts: proof that one found without a record is DCS Control's (<see cref="Leftovers"/>).</summary>
    internal const string EmptyMenuSceneMark = "-- Written by DCS Control (Unload menu hangar in flight)";
    /// <summary>A DCS menu scene with a camera and nothing to draw: no model, so none is kept loaded.</summary>
    internal static string EmptyMenuSceneText() => EmptyMenuSceneMark + """
        : the VR menu's scene while a mission runs, without models.
        -- DCS loads the menu's own scene again when the mission ends.
        package.path = package.path .. ';./Scripts/DemoScenes/?.lua;'
        local sceneEnvironment = require('demosceneEnvironment')

        scene = {}

        function loadScene(scenePtr)
          sceneAPI = sceneEnvironment.getInterface(scenePtr)
          sceneAPI:setUpdateFunc('sceneVRUpdate')
          sceneAPI:setSun(math.rad(-90), 0)
          scene.cam = sceneAPI:addCamera(3, 1.8, 3)
          scene.cam:setFarClip(1000.0)
          scene.cam:setFov(90)
          scene.cam.transform:lookAtPoint(-10.0, 1.8, 0)
          scene.cam:setActive()
        end

        function sceneVRUpdate(t, dt)
        end

        """.ReplaceLineEndings("\n");
    internal const string CpuOptDirectory = "cpu-opt";

    internal static string CpuOpt(VrProfile profile) =>
        $"""
        [DcsCpuOpt]
        Enabled=1
        ZlibInflateOpt={(profile.EngineCpuOptInflate ? 1 : 0)}
        TerrainLookupOpt={(profile.EngineCpuOptTerrain ? 1 : 0)}
        TransportRouteOpt={(profile.EngineCpuOptGroundRoutes ? 1 : 0)}
        LowPowerPacer={(profile.EngineCpuOptLowPowerPacer ? 1 : 0)}
        SoundCull={(profile.UsesCpuOptSoundCull ? 1 : 0)}
        """ + "\n";

    private static string Number(double value) => value.ToString("G9", CultureInfo.InvariantCulture);
    /// <summary>An integer as the native readers parse it, whatever the PC's culture (a negative sign is always "-").</summary>
    private static string Int(int value) => value.ToString(CultureInfo.InvariantCulture);
    // Cheeky clamps these ratios to 0.20..1 and rewrites its INI with the clamped value, which restore would then
    // report as a user edit. Write the value Cheeky will actually use (src/settings.cpp).
    private static double CheekyRange(double value) => Math.Clamp(value, 0.2, 1);
    // Central DLSS 5 area of each focus view (fraction per axis). Cheeky centres it in the focus view, which Quad Views
    // already centres on the gaze, keeps the game's own DX11 DLSS and feathers the NR edge over NrTransitionWidth.
    private static double NeuralArea(VrProfile p) => p.UsesCentralNeuralArea ? p.NeuralFocusArea / 100.0 : 1;
    /// <summary>Foveated Super Resolution's periphery preset (PeripheralDlaaPreset), written only while it runs, like
    /// PeripheralDlaa itself (without it the focus covers the whole view and the periphery's picture is never seen): otherwise
    /// the file is as before and Cheeky's own default (E) applies. Stereo only: the periphery scale and the focus preset
    /// follow <see cref="VrProfile.UsesFoveatedDlss"/> the same way (Quad Views and DLSS 5 alone keep theirs).</summary>
    private static string PeripheralPresetLine(VrProfile p) => p.UsesFoveatedDlss ? $"\nPeripheralDlaaPreset={Int(p.FoveatedDlssPeripheryPreset)}" : "";
    /// <summary>The model inside the DLSS 5 file (<see cref="VrProfile.NeuralModel"/>), written only for Original.</summary>
    private static string NeuralModelLine(VrProfile p) => p.NeuralModel == NeuralModel.Original ? "\nNrPreset=1" : "";

    public static string Cheeky(VrProfile p) => $"""
        [CheekyFoveatedDLSS]
        SchemaVersion=1
        Enabled={(p.UsesFoveatedDlss ? 1 : 0)}
        D3D11D3D12Transport={(p.NeuralRendering ? 1 : 0)}
        D3D12LowerHook=1
        DcsTransportWorker={(p.UsesTransportWorker ? 1 : 0)}
        PeripheralDlaa={(p.UsesFoveatedDlss ? 1 : 0)}
        PeripheralDlaaScale={Number(CheekyRange(p.UsesFoveatedDlss ? p.FoveatedDlssPeripheralScale : p.PeripheralScale))}{PeripheralPresetLine(p)}
        Width={Number(p.UsesQuadFocus ? 1 : CheekyRange(p.FoveaWidth))}
        Height={Number(p.UsesQuadFocus ? 1 : CheekyRange(p.FoveaHeight))}
        CenterMode={(p.Gaze == GazeMode.EyeTracked && !p.UsesQuadFocus ? 1 : 0)}
        AutoStereoAlignment={(p.UsesQuadFocus ? 0 : 1)}
        EyeCalibrationContinuous=0
        GazeSmoothingMs=20
        GazeHoldMs=400
        TransitionWidth=0.04
        NrEnabled={(p.NeuralRendering ? 1 : 0)}
        NrFoveated={(p.UsesQuadFocus ? (p.UsesCentralNeuralArea || p.UsesNeuralEdgeFade ? 1 : 0) : 1)}
        NrUseSrFoveation={(p.UsesQuadFocus ? 0 : 1)}
        NrWidth={Number(p.UsesQuadFocus ? NeuralArea(p) : CheekyRange(p.FoveaWidth))}
        NrHeight={Number(p.UsesQuadFocus ? NeuralArea(p) : CheekyRange(p.FoveaHeight))}
        NrRoundness={((p.UsesNeuralEdgeFade || p.UsesCentralNeuralArea) && p.QuadRoundFocus ? 1 : 0)}
        CenterPreset={Int(p.UsesQuadFocus ? p.FocusDlssPreset : p.UsesFoveatedDlss ? p.FoveatedDlssCenterPreset : 0)}
        NrTransitionWidth={Number(p.UsesNeuralEdgeFade ? p.NeuralEdgeFeather : VrProfile.NeuralAreaFeather)}
        NrProcessingOrder={(p.NeuralBeforeUpscaling ? 1 : 0)}
        NrWorkingScale={Number(p.NeuralWorkingScale)}
        NrIntensity={Number(p.NeuralIntensity)}
        NrLocalToneStrength={Number(p.NeuralLocalTone)}
        NrLocalStructureStrength={Number(p.NeuralLocalStructure)}
        NrSkinStructureStrength={Number(p.NeuralSkinStructure)}
        NrUiCorrection={(p.NeuralUiCorrection ? 1 : 0)}
        NrColorStrength={Number(p.NeuralColorStrength)}
        NrHdrTransferStrength={Number(p.NeuralTransferStrength)}
        NrPaperWhiteScale={Number(p.NeuralPaperWhiteScale)}
        NrBrightnessMatch={(p.NeuralBrightnessMatch ? 1 : 0)}
        NrDepthConvention={Int((int)p.NeuralDepth)}
        NrMotionScaleXMultiplier={Number(p.NeuralMotionScaleX)}
        NrMotionScaleYMultiplier={Number(p.NeuralMotionScaleY)}
        NrStyle={Int((int)p.NeuralStyle)}{NeuralModelLine(p)}
        NrAutomaticMask={(p.NeuralAutomaticMask ? 1 : 0)}

        """;

    /// <summary>[PupilShift] PublishGaze, written only while Visual realism needs the gaze (eye-focus blur, G vision
    /// following the eyes): with it off the layer's file stays as it was.</summary>
    private static string PublishGazeLines(VrProfile p) => p.UsesGazePublish ? """


        ; The gaze for the engine module's eye-focus blur and G vision, also without Depth boost.
        PublishGaze=1
        """ : "";

    /// <summary>Quad Views' settings.cfg with a vertical offset (<see cref="VrProfile.QuadVerticalOffset"/>): the same value
    /// for the fixed focus and the eye-tracked one, like the focus sizes, so the focus does not jump when the gaze is lost.
    /// Written only when it is not 0: without it the file is byte for byte what it was, and the layer's own default applies.
    /// Bundled Quad Views only: its gaze export gives the pupil shift layer the gaze before the offset, while with another
    /// build without that export the layer reads the gaze from the focus views' centres, which the offset would move.</summary>
    private static string QuadOffsetLines(VrProfile p) => (p.QuadVerticalOffset == 0 || !double.IsFinite(p.QuadVerticalOffset) || !p.UsesBundledQuadViews ? "" :
        $"\nvertical_fixed_offset={Number(Math.Clamp(p.QuadVerticalOffset, -.5, .5))}\nvertical_focus_offset={Number(Math.Clamp(p.QuadVerticalOffset, -.5, .5))}")
        + QuadHorizontalOffsetLine(p);
    /// <summary>horizontal_fixed_offset (<see cref="VrProfile.QuadHorizontalOffset"/>, mirrored per eye by the layer): with a
    /// fixed focus and bundled Quad Views only, and only when it is not 0, so the file is otherwise as it was. From Pimax
    /// Play's Fine mode an eye-tracked focus has one too (horizontal_focus_offset, <see cref="VrProfile.QuadGazeSideOffset"/>),
    /// with the same place while the gaze is lost, and the right eye its own when the two eyes' sliders do not mirror.</summary>
    private static string QuadHorizontalOffsetLine(VrProfile p)
    {
        static string Line(string key, double value) => $"\n{key}={Number(Math.Clamp(value, -.5, .5))}";
        if (!p.UsesBundledQuadViews || !double.IsFinite(p.QuadHorizontalOffset) || !double.IsFinite(p.QuadGazeSideOffset)) return "";
        var right = p.QuadRightSideOffset is { } own && double.IsFinite(own) ? Line("dcsvr_right_horizontal_offset", own) : "";
        if (p.Gaze == GazeMode.Fixed) return (p.QuadHorizontalOffset == 0 ? "" : Line("horizontal_fixed_offset", p.QuadHorizontalOffset)) + right;
        return p.QuadGazeSideOffset == 0 ? right : Line("horizontal_fixed_offset", p.QuadGazeSideOffset) + Line("horizontal_focus_offset", p.QuadGazeSideOffset) + right;
    }
    /// <summary>Foveated frame generation always sends the focus as Opaque focus: dcsvr_two_layers=2 with
    /// dcsvr_two_layers_alpha=3 (Quad Views patches 0024/0025: the soft edge composed into the focus image, the runtime
    /// blends only a thin rim). There is no choice in the app; an older draft's frameGenFocusLayer is dropped on load. Quad
    /// Views still has the other conventions for hand edits by developers: alpha 0 (colour not premultiplied, 0.6.7's),
    /// 1 premultiplied, 2 premultiplied in an sRGB swapchain, and dcsvr_two_layers=1 (one swapchain per eye).</summary>
    private static string FocusAlphaLine(VrProfile p) => p.UsesFoveatedFrameGen ? "\ndcsvr_two_layers_alpha=3" : "";
    /// <summary>With foveated frame generation OFXR composes the picture, not Quad Views.</summary>
    private static string FoveatedOutputLine(VrProfile p) => Math.Round(p.QuadOutputScale * 100) != 100 ? $"\n; The composed picture in percent of the size the headset asks for.\nfoveated_single_layer_scale={Int((int)Math.Round(p.QuadOutputScale * 100))}" : "";
    /// <summary>An OFXR file without those two lines, to compare the rest.</summary>
    internal static string WithoutPictureSize(string ini) => FoveatedOutput().Replace(ini, "");
    /// <summary>An OFXR file with the picture size of <paramref name="running"/>, which OFXR reads when DCS starts VR: another size waits for that
    /// and holds back nothing else in the file.</summary>
    internal static string WithPictureSizeOf(string ini, string running)
    {
        const string key = "ofxr.foveated_single_layer_scale";
        return IniFile.Parse(running).TryGetValue(key, out var size)
            ? IniFile.SetValues(ini, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [key] = size }) : WithoutPictureSize(ini);
    }
    [GeneratedRegex(@"\r?\n; The composed picture in percent[^\n]*\nfoveated_single_layer_scale=\d+")] private static partial Regex FoveatedOutput();
    private static int TwoLayers(VrProfile p) => p.UsesFoveatedFrameGen ? 2 : 0;

    /// <summary>PupilShift.ini with the per-view DLSS presets (<see cref="VrProfile.UsesDlssViewPresets"/>: Periphery,
    /// Focus or both): the layer hides the driver profile's forced DLSS preset from DLSS inside DCS. Written only then:
    /// off, the file stays as it was.</summary>
    private static string DlssPresetLines(VrProfile p) => p.UsesDlssViewPresets ? $"""


        ; {DlssPresetsName(p)}: the NVIDIA driver profile's forced DLSS preset is hidden from DLSS inside DCS only, so the
        ; engine module's per-view presets apply (read-only: nothing in the NVIDIA settings changes). Needs a DCS restart.
        [DlssPreset]
        IgnoreDriverPreset=1
        """ : "";

    /// <summary>The two PupilShift.ini keys the layer reads only when DCS creates its OpenXR instance: OpenXrEyeGaze=0
    /// (<see cref="LayerGazeOffLine"/>) and QuadViewsFixedFocus=1 (<see cref="FixedFocusLines"/>). Live mode never
    /// changes them in flight (<see cref="LiveSettings.AvailableFields"/>).</summary>
    public static (bool GazeOff, bool FixedFocus) LayerInstanceKeys(VrProfile p) =>
        ((p.UsesDlssViewPresets || p.UsesHeadPosePublish) && !p.UsesPupilShift && !p.UsesDepthBoost && !p.UsesGazePublish,
         p.UsesLayerOwnGaze && p.QuadViews != QuadProvider.None && (p.UsesPupilShift || p.UsesGazePublish));

    /// <summary>[PupilShift] QuadViewsFixedFocus=1 when the layer reads the gaze itself under a fixed Quad Views focus
    /// (<see cref="VrProfile.UsesLayerOwnGaze"/>): the OpenXR eye gaze instead of Quad Views' export, never the fixed focus
    /// views. Written only then: otherwise the file stays as it was.</summary>
    private static string FixedFocusLines(VrProfile p) => LayerInstanceKeys(p).FixedFocus ? """


        ; Fixed Quad Views focus: the gaze from the headset's OpenXR eye gaze, never from the fixed focus area.
        QuadViewsFixedFocus=1
        """ : "";

    /// <summary>[PupilShift] OpenXrEyeGaze=0 when the layer runs only for the per-view DLSS presets or 3D audio's head
    /// pose: it then needs no gaze, so DCS's instance gets no eye gaze extension or action from it.</summary>
    private static string LayerGazeOffLine(VrProfile p) => LayerInstanceKeys(p).GazeOff ? $"""


        ; The layer runs only for {(p.UsesDlssViewPresets && p.UsesHeadPosePublish ? "the " + DlssPresetsName(p) + " and 3D audio's head pose" : p.UsesDlssViewPresets ? "the " + DlssPresetsName(p) : "3D audio's head pose")}: no eye gaze.
        OpenXrEyeGaze=0
        """ : "";

    /// <summary>PupilShift.ini [HeadPose] Publish=1 with 3D headphone audio's late head tracking
    /// (<see cref="VrProfile.UsesHeadPosePublish"/>): the layer publishes the head pose (Local\DcsVrHeadPose_v1) for the
    /// engine module. Written only then: off, the file stays as it was (the layer's default is 0).</summary>
    private static string HeadPoseLines(VrProfile p) => p.UsesHeadPosePublish ? """


        ; 3D headphone audio: the head pose for the engine module, so sounds follow the head between DCS frames.
        [HeadPose]
        Publish=1
        """ : "";

    /// <summary>DcsQvCull.ini [Audio] (docs/BINAURAL_AUDIO.md, native/binaural/include/binaural_config.h) while 3D
    /// headphone audio is on: every key, each clamped to the module's range. Off, the section is not written and the file
    /// stays as it was (the module's default is Binaural=0). <paramref name="hrtf"/> replaces the profile's set when the
    /// plan found it missing from the library (the generic one is used then).</summary>
    private static string AudioSection(VrProfile p, string? hrtf) => p.UsesBinauralAudio ? $"""


        ; 3D headphone audio (docs/BINAURAL_AUDIO.md): DCS's left/right panning of mono 3D sounds replaced by HRTF
        ; rendering. Every key applies in flight. toggle_audio.flag next to DcsQvCull.dll switches it off and on.
        ; CockpitSpace (docs/COCKPIT_SPACE.md): 0 off, 1 subtle, 2 normal, 3 strong.
        [Audio]
        Binaural=1
        Hrtf={AudioHrtf(p, hrtf)}
        HeadCircumferenceCm={Number(Math.Clamp(double.IsFinite(p.HeadCircumferenceCm) ? p.HeadCircumferenceCm : Binaural.HeadCircumferenceDefault, Binaural.HeadCircumferenceMin, Binaural.HeadCircumferenceMax))}
        LateHeadTracking={(p.BinauralLateHeadTracking ? 1 : 0)}
        NearField={(p.BinauralNearField ? 1 : 0)}
        MaxObjects={Int(Math.Clamp(p.BinauralMaxObjects, Binaural.MaxObjectsMin, Binaural.MaxObjectsMax))}
        LevelTrimDb={Number(Math.Clamp(double.IsFinite(p.BinauralLevelTrimDb) ? p.BinauralLevelTrimDb : 0, Binaural.LevelTrimMin, Binaural.LevelTrimMax))}
        CpuBudgetPercent={Int(Math.Clamp(p.BinauralCpuBudgetPercent, Binaural.CpuBudgetMin, Binaural.CpuBudgetMax))}{(Binaural.ExcludeContextsValue(p.BinauralExcludeContexts) is { } excluded ? "\nExcludeContexts=" + excluded : "")}
        LogVoices={(p.BinauralLogVoices ? 1 : 0)}
        CockpitSpace={Int(Math.Clamp(p.CockpitSpace, Binaural.CockpitSpaceMin, Binaural.CockpitSpaceMax))}
        CockpitSpaceFamily={Binaural.CockpitFamilyValue(p.CockpitSpaceFamily)}
        CockpitSpaceCanopy={(p.CockpitSpaceCanopy ? 1 : 0)}
        """ : "";
    /// <summary>The Hrtf value: the plan's replacement, else the profile's set when it is a valid name, else "default".</summary>
    private static string AudioHrtf(VrProfile p, string? hrtf) => hrtf ?? (Binaural.IsValidHrtfName(p.BinauralHrtf) ? p.BinauralHrtf : Binaural.DefaultHrtf);
    /// <summary>[Hotkeys] AudioToggle while 3D audio is on: written into the one [Hotkeys] section (GetPrivateProfile*
    /// reads only the first section of a name).</summary>
    private static string AudioKeyLine(VrProfile p) => p.UsesBinauralAudio
        ? "\n; 3D headphone audio off and on in flight (DCS's own panning while off).\nAudioToggle=" + NeuralHotkeys.Environment(p.AudioToggleKey, NeuralHotkeys.AudioDefault) : "";

    /// <summary>DcsQvCull.ini [DLSS] (engine module R122) with the per-view DLSS presets (<see cref="VrProfile.UsesDlssViewPresets"/>):
    /// the periphery's preset (0 with the Focus DLSS preset alone: the periphery keeps DCS's), the focus's
    /// (FocusDlssPreset's letter, else M: with the driver's preset hidden the focus needs one of its own) and
    /// IgnoreDriverPreset; or alone with a running part of DLSS improvements (<see cref="DlssParts.All"/>: EdgeRepair,
    /// EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass, ForceAutoExposure, each on its own), always as one [DLSS] section. With
    /// none of them the file stays as it was. Last comes DcsPixelDensity (<see cref="WithDcsPixelDensity"/>): the module tells
    /// the views by their DLSS output size, which is Quad Views' times it. [DLSS] ReleaseIdleSets (R132, "Free unused
    /// DLSS memory" until 0.7: on DCS 2.9.31 it released nothing) is never written; the module's default is 0, and a
    /// developer can still set it by hand.</summary>
    private static string DlssSection(VrProfile p, double? density) => DlssSettings(p) is { Length: > 0 } settings
        ? settings + (density is { } own ? "\nDcsPixelDensity=" + Number(own) : "") : "";
    private static string DlssSettings(VrProfile p) => p.UsesPeripheryDlssPreset ? $"""


        ; Periphery DLSS preset (applies at the next mission load): its own preset outside the Quad Views focus, the focus
        ; keeps its own. The pupil shift layer hides the driver profile's forced preset from DLSS (read-only).
        [DLSS]
        PeripheryPreset={p.PeripheryDlssPreset}
        FocusPreset={FocusPresetLetter(p)}
        IgnoreDriverPreset=1{DlssFixLines(p)}
        """ : p.UsesFocusDlssPreset ? $"""


        ; Focus DLSS preset (applies at the next mission load): its own preset inside the Quad Views focus, the periphery
        ; keeps DCS's. The pupil shift layer hides the driver profile's forced preset from DLSS (read-only).
        [DLSS]
        PeripheryPreset=0
        FocusPreset={FocusPresetLetter(p)}
        IgnoreDriverPreset=1{DlssFixLines(p)}
        """ : p.UsesAnyDlssImprovement ? $"""


        [DLSS]{DlssFixLines(p)}
        """ : "";
    internal const string DcsPixelDensityKey = "DLSS.DcsPixelDensity";
    /// <summary>DcsQvCull.ini with this [DLSS] DcsPixelDensity, null for none, in place of its own; without a [DLSS] section
    /// as it is.</summary>
    internal static string WithDcsPixelDensity(string ini, string? value) => !ini.Contains("\n[DLSS]", StringComparison.Ordinal) ? ini : value is null
        ? System.Text.RegularExpressions.Regex.Replace(ini, @"(?m)^DcsPixelDensity=.*\n", "")
        : IniFile.SetValues(ini, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [DcsPixelDensityKey] = value });
    /// <summary>The DLSS improvements' lines in [DLSS], one per part of <see cref="DlssParts.All"/>, each on its own: its
    /// key while it runs, its off value (the light motion's 0) while DLSS improvements run without it, else nothing; then
    /// EdgeRepairLowLight=1 while the edge repair runs only in low light (<see cref="VrProfile.UsesDlssEdgeRepairLowLight"/>;
    /// Always writes nothing: the module's default).</summary>
    private static string DlssFixLines(VrProfile p) => !p.UsesDlssImprovements ? "" : string.Concat(DlssParts.All.Select(part =>
        (part.Get(p) ? part.IniOn : part.IniOff) is { } value
            ? $"\n; {part.IniComment} ({(part.Live ? "live" : "applies at the next mission load")}).\n{part.IniKey}={value}" : ""))
        + (p.UsesDlssEdgeRepairLowLight ? "\n; The trails behind canopy frames and aircraft are fixed only in low light; by day DLSS's own image is kept (live).\nEdgeRepairLowLight=1" : "");

    /// <summary>What the per-view presets of this profile are called in the files' comments.</summary>
    private static string DlssPresetsName(VrProfile p) => p.UsesPeripheryDlssPreset ? "Periphery DLSS preset" : "Focus DLSS preset";
    /// <summary>[DLSS] FocusPreset: <see cref="VrProfile.FocusDlssPreset"/>'s letter (5 = E, 11 = K, 12 = L, 13 = M), else M.</summary>
    public static string FocusPresetLetter(VrProfile p) => p.FocusDlssPreset is >= 1 and <= 26 ? ((char)('A' + p.FocusDlssPreset - 1)).ToString() : "M";

    /// <summary>[Color] Mode, written only while a color mode can run (a mode or its key is set): with everything off the
    /// file stays as it was before Visual realism existed.</summary>
    private static string ColorModeLine(VrProfile p) => p.UsesColorMode ? $"""

        Mode={Int((int)p.ColorMode)}{(p.PanelGamut != 0 ? "\nPanelGamut=" + Int(p.PanelGamut) : "")}
        """ : "";

    /// <summary>Visual realism's sections after [Color]: each color mode's values while a color mode can run, [VrFx] while
    /// Gaze DoF or G vision runs. Every GUI key is written; the tone curve's tuning keys and the developer probes are not
    /// (the module's defaults).</summary>
    private static string VisualSections(VrProfile p) => (p.UsesColorMode ? $"""


        ; Color modes: Fix and Enhanced each have their own values; Night vision and glare are Enhanced only.
        [ColorFix]
        ExposureEV={Number(p.ColorFixExposureEv)}
        NightEV={Number(p.ColorFixNightEv)}
        Saturation={Number(p.ColorFixSaturation)}
        Warmth={Number(p.ColorFixWarmth)}
        AdaptBright={Number(p.ColorFixAdaptBright)}
        AdaptDark={Number(p.ColorFixAdaptDark)}

        [ColorEnhanced]
        ExposureEV={Number(p.ColorEnhancedExposureEv)}
        NightEV={Number(p.ColorEnhancedNightEv)}
        Saturation={Number(p.ColorEnhancedSaturation)}
        Warmth={Number(p.ColorEnhancedWarmth)}
        AdaptBright={Number(p.ColorEnhancedAdaptBright)}
        AdaptDark={Number(p.ColorEnhancedAdaptDark)}
        NightVision={(p.NightVision ? 1 : 0)}
        NightVisionStrength={Number(p.NightVisionStrength)}
        NightVisionBlue={Number(p.NightVisionBlue)}
        NightVisionBlur={Number(p.NightVisionBlur)}
        NightVisionScotopic={Number(p.NightVisionScotopic)}
        NightVisionPhotopic={Number(p.NightVisionPhotopic)}
        Glare={(p.Glare ? 1 : 0)}
        GlareStrength={Number(p.GlareStrength)}
        GlareThresholdEV={Number(p.GlareThresholdEv)}
        GlareRadius={Number(p.GlareRadius)}
        GlareStreak={Number(p.GlareStreak)}
        """ : "") + (p.UsesGazeDof || p.UsesGVision ? $"""


        ; Gaze DoF (needs the gaze, from the pupil shift layer) and G vision (G from DCS's export, through the module's Lua hook).
        [VrFx]
        GazeDof={(p.UsesGazeDof ? 1 : 0)}
        GazeDofStrength={Number(p.GazeDofStrength)}
        GazeDofMaxArcmin={Number(p.GazeDofMaxArcmin)}
        GazeDofSaccadeRelease={(p.GazeDofSaccadeRelease ? 1 : 0)}
        GazeDofSettleMs={p.GazeDofSettleMs.ToString(CultureInfo.InvariantCulture)}
        GazeDofFadeInMs={p.GazeDofFadeInMs.ToString(CultureInfo.InvariantCulture)}
        GazeDofToleranceD={Number(p.GazeDofToleranceD)}
        GazeDofFoveaGuardDeg={Number(p.GazeDofFoveaGuardDeg)}
        GazeDofPupilMm={Number(p.GazeDofPupilMm)}
        GVision={(p.UsesGVision ? 1 : 0)}
        GVisionStrength={Number(p.GVisionStrength)}
        GVisionUseGaze={(p.GVisionUseGaze ? 1 : 0)}
        GVisionRedout={(p.GVisionRedout ? 1 : 0)}
        GVisionTolerance={Number(p.GVisionTolerance)}
        GVisionMode={Int((int)p.GVisionMode)}
        """ : "");

    /// <summary>
    /// The keys the full DcsQvCull.ini wrote as constants until R107 F07, each with the value the vendored module uses
    /// when it is missing (native/dcsqvcull/src main/config_load.inc, gb_rec.h); ":retired" keys are no longer read by it
    /// (kRetiredKeys in main/config.inc) and were written as these values. Section: Key=Value per item.
    /// </summary>
    internal const string DcsQvCullConstantTable = """
        Hotkeys: DeveloperKeys=0
        Scene: CostWeightsSanity=0
        Cull: Enabled=0 DebugHole=0 FocusKeepFraction=-1 SafetyNdc=0.05 NativeKeepFraction=0.35 SaccadeDeg=1.0 SaccadeHoldFrames=6 FocusRatio=0.80 ApexTolerance=0.02
        D3D: Meter=0 SplitFilterOps=0x4ff ChainFast=7 ShaderFast=3 PeriphInstFilter=0:retired FocusBroadcast=0:retired
        Model: SlabBytes=4096 BigPageBytes=4194304 GBufferBatching=0 ShadowRecorderScope=0x30f ShadowRecorderWaitUs=200 ShadowRecorderPriority=0 ShadowRecorderSplit=0xf ShadowRecorderInstancing=1 GBufferRecorderScope=0x10055 GBufferRecorderMaxSegments=12 GBufferRecorderHelpers=2 GBufferRecorderWaitUs=300 GBufferRecorderIsland=30 GBufferRecorderRedo=1 GBufferRecorderSwapAhead=1 GBufferRecorderCockpit=1 GBufferRecorderByOrdinal=1
        Prefetch: WindowMs=5000 TableBits=20
        Threads: Census=0 WorkerPlacement=2 PlaceRecheckSec=60
        Color: ToneProbe=0 SwapProbe=0
        Log: StatsIntervalSec=10 DumpViews=0 RecorderDetail=0 PerfIntervalSec=10 VramIntervalSec=60
        Governor: Enabled=1 GpuBusyPct=92 RenderIdlePct=85 CpuBusyPct=92 GpuFreePct=80 GpuFullPct=98 WindowSec=8 NeedSec=6 MinDwellSec=10 MinGainPct=2.0 TrialSec=20 RecheckSec=10 RevertBackoffSec=300
        Perception: DepthGrid=0 SceneCutReset=1 FixationDepthVerify=0 FixationDepthDump=0 FarDepthExportSlots=1 FarDepthPreOverlay=1 CockpitMaskViews=3 CockpitMaskDivisor=0 CockpitMaskNearM=1.0 CockpitMaskDilate=0 CockpitMaskDump=0 CockpitMaskLog=0 CockpitDepthDump=0 CockpitMotionClass=1 CockpitMotionDump=0 CockpitFgDump=0 CockpitMaskOverlay=0:retired SymbologyAlpha=1 FarDepthCoverageMode=hdr FarDepthLogProj=0 CockpitTrueIpdLighting=1 CockpitTrueIpdForward=1 CockpitTrueIpdHelmet=1 CockpitTrueIpdOverlays=1 CockpitTrueIpdOverlayPath=cpu CockpitTrueIpdToggle=0:0
        Bench: Blocks=24 BlockSec=5 SettleSec=1.0 AutoStartSec=0
        Suite: SelfTest=0 Profile=0 BenchCull=0 BenchTimer=0 BenchPartition=0 BenchAllocSlabs=0 BenchCostWeights=0 MotionSweep=0 BenchFrameHeap=0 MotionProfile=0 MotionTaxi=0 MotionCounters=1 ShadowInstCompile=0 ShadowInstVerify=0 BenchShadowInst=0 BenchBigPages=0 BenchShadowTex=0 YawScan=0 HoldYawDeg=-1 GBufferInstCompile=0 GBufferInstVerify=0 BenchGBufferInst=0 BenchShadowPlanAsync=0 SplitFilterVerify=0 ShadowRecVerify=0 ShadowRecVerifySec=5 BenchShadowRecorder=0 ShadowRecCount=0 GBufferRecVerify=0 GBufferRecVerifySec=6 GBufferRecVerifyStride=0 BenchGBufferRecorder=0 GBufferRecCount=0 GBufferRecStateDump=0 GpuPassTiming=0 YawProfile=0 YawProfileStep=30 RotationProfile=0 RotationDegPerSec=60 RotationSeconds=20 FrameStartGap=0 FrameStartGapSec=10 RunnableThreads=0 RunnableThreadsSec=10 RunnableThreadsEvery=16 VramCount=0 VramCountSec=20 VramCountCreates=1 GpuPassStats=0 SrvTailTrimVerify=0 SrvTailTrimVerifySec=10 BenchSrvTailTrim=0 BenchSplitFilter=0 CascadeCacheTiming=0 ChainFastTiming=0 ChainFastVerify=0 ShaderFastTiming=0 ShaderFastVerify=0 GeoOnlyProbe=0 PeriphInstTiming=0:retired PeriphInstVerify=0:retired FocusGeomProbe=0:retired FocusVsCensus=0:retired FocusBcastProbe=0:retired FocusBcastTiming=0:retired FocusBcastVerify=0:retired SrvSpanCount=0 FxApplyCount=0 GBufferTexCount=0 Terrain=0 BenchTexDedupe=0 BenchCbSkip=0 BenchTriPlain=0 BenchEngine=1 BenchMicro=0 BenchPrefetch=0 Quick=1 MotionSeconds=60
        """;

    /// <summary><see cref="DcsQvCullConstantTable"/> in order: section, key, the value written, and whether the vendored
    /// module still reads it.</summary>
    internal static readonly IReadOnlyList<(string Section, string Key, string Value, bool Retired)> DcsQvCullConstants =
        [.. DcsQvCullConstantTable.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).SelectMany(line =>
            line[(line.IndexOf(':') + 1)..].Split(' ', StringSplitOptions.RemoveEmptyEntries).Select(item =>
            {
                var value = item[(item.IndexOf('=') + 1)..]; var retired = value.EndsWith(":retired", StringComparison.Ordinal);
                return (line[..line.IndexOf(':')], item[..item.IndexOf('=')], retired ? value[..^":retired".Length] : value, retired);
            }))];

    /// <summary>DcsQvCull.ini for the DCS engine optimizations: only the keys that follow the profile. Every other key is
    /// left out and takes the module's built-in default, which is the shipped value (R107 F06/F07: the payload's defaults
    /// equal what this template used to write as constants; the retired research keys are not read at all). The test
    /// "DcsQvCull.ini trim" proves the module reads the same values as from the old full file. The test suite
    /// (run_suite.flag or Ctrl+Alt+F11) compares the optimizations off and on. In developer mode the payload may be
    /// older than the vendored one (with other defaults), so every constant is written explicitly, as before the trim.</summary>
    /// <param name="shaderCacheDirectory">Where the module keeps its compiled shader variants ([Model] ShaderCacheDir):
    /// DCS Control's own state folder (<see cref="EngineShaderCache"/>), so Back to stock DCS does not delete them.
    /// Null, or a folder the module could not use: the key is left out and the module uses its own folder.</param>
    /// <param name="emulatedListsMatter">[Model] RecordersEmulatedLists=1 is written (when the profile uses it) only where
    /// it can matter, <see cref="EngineOptimizations.EmulatedListsMatter(string?)"/>: the module ignores it with driver
    /// command lists, and on such a PC the file stays as earlier versions wrote it. Left out: a PC with driver command
    /// lists (Launch and Live mode always pass it).</param>
    /// <param name="hrtf">[Audio] Hrtf when the plan replaces the profile's set (missing from the library); null: the profile's.</param>
    /// <param name="dcsPixelDensity">[DLSS] DcsPixelDensity: DCS's own VR pixel density (options.lua, VR.pixel_density), read
    /// by DCS when it starts. Null: 1, or not known.</param>
    public static string DcsQvCull(VrProfile p, string? shaderCacheDirectory = null, bool emulatedListsMatter = false, string? hrtf = null, double? dcsPixelDensity = null)
    {
        var cache = p.EngineOptimizations ? EngineShaderCache.ForIni(shaderCacheDirectory) : null;
        var ini = DcsQvCullTrimmed(p, cache, emulatedListsMatter, hrtf, dcsPixelDensity);
        return p.EngineOptimizations && p.EngineDevMode ? WithDcsQvCullConstants(ini) : ini;
    }

    /// <summary>[Model] ShaderCachePrewarm and ShaderCompileWorkers, only when they differ from the module's defaults (1
    /// and 0 = automatic), like the rest of the trimmed file. Read once when the module starts.</summary>
    private static string ShaderCacheKeys(VrProfile p) =>
        (p.EngineShaderCachePrewarm ? "" : "\n; Stale shader variants are compiled when a mission first draws them, not already in the main menu.\nShaderCachePrewarm=0")
        + (p.EngineShaderCompileWorkers is > 0 and <= 8 ? $"\nShaderCompileWorkers={Int(p.EngineShaderCompileWorkers)}" : "");

    /// <summary>Adds every <see cref="DcsQvCullConstants"/> key: inside its section when the file has it (GetPrivateProfile*
    /// reads only the first section of a name), otherwise in a new section at the end.</summary>
    private static string WithDcsQvCullConstants(string ini)
    {
        var newline = ini.Contains("\r\n", StringComparison.Ordinal) ? "\r\n" : "\n";
        var bySection = DcsQvCullConstants.GroupBy(c => c.Section).ToDictionary(g => g.Key, g => g.Select(c => c.Key + "=" + c.Value).ToArray());
        var lines = ini.ReplaceLineEndings("\n").Split('\n').ToList();
        var placed = new HashSet<string>();
        for (var i = 0; i < lines.Count; i++)
        {
            var line = lines[i].Trim();
            if (line.Length < 3 || line[0] != '[' || line[^1] != ']' || !bySection.TryGetValue(line[1..^1], out var all) || !placed.Add(line[1..^1])) continue;
            // A key the profile already writes in this section wins: the module reads only the first one (audit
            // 2026-12-13: Faster terrain and shader paths off wrote ChainFast/ShaderFast twice, the constant first).
            var present = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for (var j = i + 1; j < lines.Count && !lines[j].TrimStart().StartsWith('['); j++)
                if (lines[j].Trim() is { Length: > 0 } entry && entry[0] != ';' && entry.IndexOf('=') is > 0 and var eq) present.Add(entry[..eq].Trim());
            var keys = all.Where(k => !present.Contains(k[..k.IndexOf('=')])).ToArray();
            lines.InsertRange(i + 1, keys);
            i += keys.Length;
        }
        var text = string.Join("\n", lines).TrimEnd('\n') + "\n\n; Developer mode: the constants below are the module's defaults, written for a payload built elsewhere.";
        foreach (var (section, keys) in bySection.Where(s => !placed.Contains(s.Key)))
            text += "\n[" + section + "]\n" + string.Join("\n", keys) + "\n";
        return text.ReplaceLineEndings(newline);
    }

    /// <summary>[D3D] EmptyItemSkipFlight, written with Leave out empty terrain items: 1 = also while the aircraft
    /// moves slowly, with lists made ahead along the way; it rests from 10 m/s and in lasting turns. This is the one place to change.</summary>
    internal const int EmptyItemSkipFlight = 1;

    // Two levers without a switch of their own (0.8), each written with the part it belongs to:
    // [D3D] PayloadLean=3 with Multi-threaded G-buffer (exact savings in the module's own code, most of them in that
    // recorder; GO 2026-12-22), and [D3D] CubeOverlap=1 with Faster terrain and shader paths (the cockpit's reflection
    // cube filtered without DCS's waits: NvAPI on NVIDIA, elsewhere one dispatch that is compared bit for bit and timed
    // on that GPU first, and leaves DCS's passes when it differs or gains nothing).
    private static string DcsQvCullTrimmed(VrProfile p, string? shaderCache, bool emulatedListsMatter, string? hrtf, double? dcsPixelDensity) => $"""
        ; Written by DCS Control for the applied profile; edits here are replaced the next time it is applied.
        ; DcsQvCull re-reads this file every second while DCS runs. Only the settings that follow the profile are
        ; written; every other key takes the module's built-in default.
        ; Ctrl+Alt+F11 in the cockpit: about 3 minutes of A/B, all optimizations OFF (parts off, module loaded) against ON, written to
        ; report_*.txt and bench_*.csv next to this file. Nothing runs until the key is pressed.
        ; DcsQvCull.log: a perf line every 10 s (fps, frame times, CPU- or GPU-bound), VRAM every 60 s.

        [General]
        ; Installed for Depth boost alone (Engine Optimizations off): only the perception features run, none of the
        ; optimizations, the test suite or the engine keys.
        PerceptionOnly={(p.EngineOptimizations ? 0 : 1)}
        Diagnostics={(p.EngineDiagnosticHooks ? 1 : 0)}
        Beeps={(p.EngineBeeps ? 1 : 0)}

        [Timing]
        ShaderTimeCache={(p.EngineShaderTimeCache ? 1 : 0)}
        TaskQueueClock={(p.EngineTaskQueueClock ? 1 : 0)}
        CacheUs={Int(Math.Clamp(p.EngineTimerRefreshUs, VrProfile.EngineTimerRefreshMin, VrProfile.EngineTimerRefreshMax))}

        [Hotkeys]
        ; Switches the optimizations above off and back on in flight ("virtual-key:modifiers", Ctrl 1, Alt 2, Shift 4; 0:0 off).
        Toggle={NeuralHotkeys.Environment(p.EngineToggleKey, NeuralHotkeys.EngineDefault)}{AudioKeyLine(p)}

        [Scene]
        PartitionBoost={(p.EnginePartitionBoost ? 1 : 0)}
        CostWeights={(p.EngineCostWeights ? 1 : 0)}

        [D3D]
        SplitFilter={(p.EngineStateFilter ? 1 : 0)}
        PassInfoCache=1
        BillboardVbSpread={(p.UsesBillboardSpread ? 256 : 0)}
        BillboardPrefilterCache={(p.UsesBillboardSpread ? 1 : 0)}
        BillboardPack={(p.UsesBillboardPack ? BillboardPackOn : 0)}
        BillboardPinAtCreation={(p.UsesBillboardPack ? 1 : 0)}
        TreesByLimit={(p.UsesBillboardPack ? TreesByLimitOn : 0)}{(p.UsesTreeCull ? "\nTreeCull=" + TreeCullOn : "")}{(p.UsesEmptyItemSkip ? "\nEmptyItemSkip=1\nEmptyItemSkipView=1\nEmptyItemSkipFlight=" + Int(EmptyItemSkipFlight) : "")}{(p.UsesComputeCull ? "\nComputeCull=2" : "")}{(p.EngineOptimizations && p.EngineGBufferRecorder ? "\nPayloadLean=3" : "")}{(p.EngineOptimizations && p.EngineFastShaderPaths ? "\nCubeOverlap=1" : "")}{(p.EngineFastShaderPaths ? "" : "\n; Faster terrain and shader paths off (Engine page).\nChainFast=0\nShaderFast=0")}{(p.UsesIdleEffectSkip ? "\nEarlyShaders=3" : "")}

        [ChainFast]
        AsubGpuGrid={(p.UsesAsubGpuGrid ? 1 : 0)}

        [Shadows]
        CascadeCache={(p.EngineShadowCache ? 1 : 0)}

        ; The governor: when the GPU is the limit, the recorders' extra GPU work is stepped down (and back up when the CPU is
        ; the limit again); each step is kept only when it raises fps. The image never changes.
        [Model]
        AllocSlabs={(p.EngineModelAllocator ? 1 : 0)}
        PlainTriangleCounter={(p.EnginePlainCounter ? 1 : 0)}
        FrameHeapSlabs={(p.EngineFrameHeap ? 1 : 0)}
        BigModelPages={(p.EngineShadowInstancing ? 1 : 0)}
        ShadowInstancing={(p.EngineShadowInstancing ? 1 : 0)}
        ShadowBatching={(p.EngineShadowInstancing ? 1 : 0)}
        ShadowPlanAsync={(p.EngineShadowInstancing ? 1 : 0)}
        ShadowTextureSkip={(p.EngineShadowInstancing ? 1 : 0)}
        ShadowRecorder={(p.EngineShadowRecorder ? 1 : 0)}
        ; Helper threads per shadow cascade: 1 on CPUs with 8 logical cores or fewer, so DCS keeps its own threads.
        ShadowRecorderHelpers={(Environment.ProcessorCount <= 8 ? 1 : 3)}
        SrvTailTrim={(p.EngineStateFilter ? 1 : 0)}
        GBufferRecorder={(p.EngineGBufferRecorder ? 1 : 0)}{(p.UsesRecordersEmulatedLists && emulatedListsMatter ? "\n; Without driver command lists (AMD Radeon, for example): the recorders on the lists the D3D11 runtime emulates.\nRecordersEmulatedLists=1" : "")}{(shaderCache is null ? "" : "\n; The compiled shader variants, kept in DCS Control's own folder: Back to stock DCS does not delete them, so the\n; first minutes of a mission are not slower again after it. DcsVr.Cli clear-shader-cache deletes them.\nShaderCacheDir=" + shaderCache)}{(p.EngineOptimizations ? ShaderCacheKeys(p) : "")}

        [Texture]
        StreamDedupe={(p.EngineTextureDedupe ? 1 : 0)}

        [Effects]
        SkipSameConstantBuffer={(p.EngineEffectBufferSkip ? 1 : 0)}{(p.UsesWaterSkip ? "\n\n[Water]\n; Skip hidden water (0.7, no-submit): a view with no water in sight does not draw DCS's water passes; not exact for\n; a few frames when water comes into view.\nSkipHiddenWater=3" : "")}

        [Prefetch]
        ; Terrain prefetch fix: skip (repeats of a range within 5 s are skipped; a prefetch is only a hint), observe
        ; (only counted) or off. Statistics every 10 s in DcsQvCullPrefetch.log next to this file.
        Mode={(p.UsesPrefetchFix ? p.BoostPrefetch.ToString().ToLowerInvariant() : "off")}

        [Color]{ColorModeLine(p)}
        ModeKey={(p.UsesColorModeKey ? NeuralHotkeys.Environment(p.ColorModeKey, NeuralHotkeys.ColorModeDefault) : "0:0")}{(p.UsesVisualRealism || p.UsesSymbologyLayer ? "\nCheckBoundCache=1" : "")}
        ; Even lights: stars, city lights and the sun's glare look the same in the Quad Views focus area and around it.
        StarSize={(p.UsesEvenLights && p.EvenLightsStars ? 1 : 0)}{VisualSections(p)}

        [Views]
        LampLight={(p.UsesEvenLights && p.EvenLightsCity ? 1 : 0)}
        SunGlare={(p.UsesEvenLights && p.EvenLightsSun ? 1 : 0)}

        [Perception]
        ; Depth boost's scene depth: DCS's depth buffer sampled around the gaze and published for the pupil shift layer
        ; (docs/FIXATION_DEPTH.md). On only while the profile uses Depth boost.
        FixationDepth={(p.UsesFixationDepth ? 1 : 0)}{(p.UsesAltitudeGate ? "\n; Depth boost's low-altitude gate: the ownship's height above the ground for the pupil shift layer (MinAglM).\nAltitudeExport=1" : "")}
        ; Far depth (docs/FAR_DEPTH.md): the engine's depth for the bundled Quad Views, on with the profile's Far depth.
        FarDepthExport={(p.UsesFarDepth ? 1 : 0)}
        ; Cockpit mask for Framegen (R65): the cockpit stays still in generated frames. The module computes it only while
        ; the frame generation layer reads it (its heartbeat), so it costs nothing otherwise.
        CockpitMaskExport={(p.FrameGen != FrameGeneration.Off && !p.Desktop ? 1 : 0)}
        ; Cockpit depth and DCS's motion vectors for Framegen (R69/R70): the same.
        CockpitDepthExport={(p.FrameGen != FrameGeneration.Off && !p.Desktop ? 1 : 0)}
        CockpitMotionExport={(p.FrameGen != FrameGeneration.Off && !p.Desktop ? 1 : 0)}{FocusMotionLines(p)}
        ; The HUD and helmet symbols as their own layer for frame generation (R95); with or without the dual camera.
        SymbologyExport={(p.UsesSymbologyLayer ? 1 : 0)}{(p.UsesHelmetSymbology ? "\n; Without Sharp HUD: only the helmet's symbols, which are fixed to the head (GitHub #64); the HUD stays in the image.\nSymbologyHelmetOnly=1" : "")}
        ; Depth boost's dual camera: the cockpit, its lighting and its displays at the true eye distance while the world
        ; is rendered boosted; the HUD stays at DCS's camera.
        CockpitTrueIpd={(p.UsesDepthBoost ? 1 : 0)}
        CockpitTrueIpdOwnship={(p.UsesDepthBoost && p.OwnAircraftTrueDepth ? 2 : 0)}
        CockpitTrueIpdOwnshipOneRead={(p.UsesDepthBoost && p.OwnAircraftTrueDepth ? 1 : 0)}

        [Log]
        Census={(p.EngineDiagnosticHooks ? 1 : 0)}{(p.DiagnosticReloadFrameTimes ? "\nReloadFrameTimes=1" : "")}{DlssSection(p, dcsPixelDensity)}{AudioSection(p, hrtf)}

        [Dev]
        ; Developer mode: a payload built elsewhere, hot-reloaded, and an ini that replaces this one. Empty: off.
        PayloadPath={(p.EngineOptimizations && p.EngineDevMode ? p.EngineDevPayloadPath?.Trim() : null)}
        IniPath={(p.EngineOptimizations && p.EngineDevMode ? p.EngineDevIniPath?.Trim() : null)}{(FocusMotionConsumer(p) ? "\n; The focus views' motion vectors are jitter-free (FOCUS_MOTION.md gate P1, passed live): OFXR may use them.\nCockpitMotionFocusAssumeJitterFree=1" : "")}

        """;

    /// <summary>Motion contract revision 4 (docs/FOCUS_MOTION.md): the focus views' motion vectors and the per-pixel depth
    /// plane for frame generation, written only while the profile turns them on (research options, off until a live A/B;
    /// the module's default is off). OFXR's consumer (FrameGenFocusMotion, NVIDIA) needs the focus views' export, so it
    /// turns that on too: without it the consumer would have nothing to read; with it the [Dev] section also gets
    /// CockpitMotionFocusAssumeJitterFree=1, the proven flag (gate P1 passed live), or the module publishes views 2 / 3
    /// unproven and OFXR refuses them while the pilot pays for the copies (review MEDIUM-4).</summary>
    private static string FocusMotionLines(VrProfile p) => p.FrameGen == FrameGeneration.Off || p.Desktop ? "" :
        (p.FgFocusMotionVectors || FocusMotionConsumer(p) ? "\nCockpitMotionFocus=1" : "") +
        (p.FgPerPixelDepth ? "\nCockpitMotionDepth=1" : "");

    /// <summary>OFXR's focus-motion consumer is on (NVIDIA frame generation in the headset): one condition for both the
    /// focus views' export (<see cref="FocusMotionLines"/>) and its [Dev] CockpitMotionFocusAssumeJitterFree=1, so the
    /// proven flag is never written without the export it vouches for.</summary>
    internal static bool FocusMotionConsumer(VrProfile p) => NvidiaOption(p, p.FrameGenFocusMotion) == 1 && !p.Desktop;

    /// <summary>1 for an OFXR quality option that is on with NVIDIA frame generation, else 0.</summary>
    private static int NvidiaOption(VrProfile p, bool on) => on && p.FrameGen == FrameGeneration.Nvidia ? 1 : 0;
    /// <summary>A frame generation Fine-tune option: as <see cref="NvidiaOption"/>, and 0 while Canopy frame and aircraft
    /// trails runs for a pilot (<see cref="VrProfile.UsesFrameGenFineTune"/>; the profile keeps the choice).</summary>
    private static int FineTune(VrProfile p, bool on) => NvidiaOption(p, on && p.UsesFrameGenFineTune);
    /// <summary>The Fine-tune options' OFXR keys (section-qualified, as <see cref="IniFile.Parse"/> names them) and their
    /// profile switches, as <see cref="Ofxr"/> writes them.</summary>
    internal static IReadOnlyList<(string Key, string Field, Func<VrProfile, bool> Get)> FineTuneKeys { get; } =
    [
        ("ofxr.dcs_motion_sky_occlusion", "frameGenSkyOcclusion", p => p.FrameGenSkyOcclusion), ("ofxr.nvidia_edge_choice", "frameGenEdgeChoice", p => p.FrameGenEdgeChoice),
        ("ofxr.dcs_motion_mask_band", "frameGenMaskBand", p => p.FrameGenMaskBand), ("ofxr.dcs_motion_hud_guard", "frameGenHudGuard", p => p.FrameGenHudGuard),
        ("ofxr.dcs_motion_cover", "frameGenCover", p => p.FrameGenCover),
    ];
    /// <summary>The Fine-tune keys' values for <paramref name="p"/> with the options running or not (<paramref name="runs"/>,
    /// in place of <see cref="VrProfile.UsesFrameGenFineTune"/>): Live mode writes them as the engine module runs the
    /// edge repair, which can differ from the draft while the engine file waits.</summary>
    internal static Dictionary<string, string> FineTuneValues(VrProfile p, bool runs) =>
        FineTuneKeys.ToDictionary(k => k.Key, k => NvidiaOption(p, runs && k.Get(p)).ToString(CultureInfo.InvariantCulture), StringComparer.OrdinalIgnoreCase);

    // Both keys default to zero in OFXR. Omit them in Off for the exact 0.7.7 file, including its line endings.
    private static string HelmetOptions(VrProfile p) => !p.UsesSymbologyLayer ? "" : p.FrameGenHelmetSymbols switch
    {
        HelmetSymbols.Best => "\nhud_helmet_whole=1\nhud_helmet_pair_relative=1",
        HelmetSymbols.Faster => "\nhud_helmet_whole=0\nhud_helmet_pair_relative=1",
        _ => ""
    };

    /// <summary>OFXR's levers without a switch (GO 2026-12-22), with frame generation only: no release offset at 2X while DCS
    /// does not make 45 (0247), a refused frame waits up to 10 ms instead of a 190 ms stall (0255 and 0256: the two keys flew and got their GO as a pair), and the flow's input:
    /// no black rim (0260, NVIDIA), the swapchain's own bytes (0261, FidelityFX). Then the pilot's
    /// <see cref="VrProfile.FrameGenTripleDepthKeep"/>, and on another SteamVR headset the hand-over that follows its compositor (0292).</summary>
    private static string FrameGenConstants(VrProfile p) => p.FrameGen == FrameGeneration.Off ? "" :
        "\nrelease_offset_unfit=1\ncold_busy_wait_us=10000\nprime_busy_wait_us=10000" + (p.FrameGen == FrameGeneration.FidelityFx ? "\nflow_input_srgb=1" : "\nflow_input_fill=1")
        + (p.FrameGenTripleDepthKeep ? "\ntriple_depth_keep=1" : "") + (p.OnSteamVrHeadset && !p.OnPicoConnect ? "\ncompositor_pacing=1" : "");

    /// <summary>OFXR's ini. <paramref name="cursorTemplates"/> is the folder holding DCS's Visualizer.dll (DCS.exe's own),
    /// where the smooth cursor finds the cursor images if the running game has not loaded them.</summary>
    public static string Ofxr(VrProfile p, string? cursorTemplates = null) => $"""
        [ofxr]
        enabled={(p.FrameGen == FrameGeneration.Off ? 0 : 1)}
        motion_vectors=off
        deep_pipeline={(p.FrameGenDeepPipeline ? 1 : 0)}
        pipelined_deep_hold={(p.FrameGenDeepPipeline && p.FrameGenPipelinedDeepHold ? 1 : 0)}
        async_arm={(p.FrameGenAsyncArm ? 1 : 0)}
        triple_frame_gen={(p.FrameGenFactor == 3 ? 1 : 0)}
        adaptive_frame_gen={(p.StartsAdaptive ? 1 : 0)}
        ; Native (patch 0228, GitHub #68): no generated frames while 1; it starts as Auto underneath, so the frame generation key or Live mode can resume.
        native_frame_gen={(p.StartsNative ? 1 : 0)}
        ; Frame generation only when needed (patches 0032, 0059, 0060): a full-rate 1X while DCS holds the refresh rate, 2X/3X Auto when it falls behind.
        adaptive_cadence={(p.CadenceConfigured ? 1 : 0)}
        ; When it stops generating (patch 0070): 0 only with room to spare (under 80% of a refresh), 1 when the estimate is within reach and frames arrive on time, 2 whenever it may hold.
        cadence_preference={(p.CadenceConfigured && Enum.IsDefined(p.FrameGenPassThrough) ? (int)p.FrameGenPassThrough : 0)}
        ; Both eyes synthesized on their own queues, identical output (patch 0038): off unless chosen. Flown 2026-12-05: in DCS the eyes never overlap (one optical-flow engine) and a pair costs 0.09-0.29 ms more.
        parallel_eye_synthesis={(p.FrameGenParallelEyes && p.FrameGen != FrameGeneration.Off ? 1 : 0)}
        ; Foveated frame generation (experimental, patch 0080): one generator per Quad Views layer; the periphery's flow at full scale. After a fast eye move the newly covered strip is filled from the new frame: 2 moves it with the periphery's flow (not with bidirectional flow), 1 leaves it in place.
        foveated_layers={(p.UsesFoveatedFrameGen ? 1 : 0)}
        foveated_periphery_flow_scale=100
        foveated_uncovered_fill={(p.UsesFoveatedFrameGen ? p.BidirectionalFlow ? 1 : 2 : 0)}
        warm_private_images={(p.UsesFoveatedFrameGen ? 1 : 0)}{(p.UsesFoveatedFrameGen ? "\n; One texture per slot of the ring instead of a runtime swapchain of three (patch 0258): about 0.5 GB less video memory.\nprivate_ring_textures=1\n; The second eye's optical flow does not wait for the first eye's (patch 0276); the same pixels.\nflow_fence_per_eye=1" + FoveatedOutputLine(p) : "")}{(p.UsesLowMemoryFrameGen ? "\n; Low-memory frame generation (patch 0277): one runtime swapchain per eye shows textures of the layer's own, for one copy per image shown. Read once per session.\ncomposed_ring_textures=1" : "")}
        lazy_runtime_reclaim_ms={(p.UsesFoveatedFrameGen ? 60000 : 5000)}
        d3d11_bridge={(p.FrameGen == FrameGeneration.Off ? 0 : 1)}{FrameGenConstants(p)}
        backend={(p.FrameGen == FrameGeneration.FidelityFx ? "fidelityfx" : "nvidia")}
        nvidia_preset={p.FlowPreset.ToString().ToLowerInvariant()}
        ; FidelityFX scales its flow input by this too, and its page has no such setting: always 50.
        nvidia_input_scale={Int(p.FrameGen == FrameGeneration.FidelityFx ? 50 : p.NvidiaFlowScale)}
        nvidia_bidirectional={(p.BidirectionalFlow ? 1 : 0)}
        ; Moving edges: the flow endpoint solved per pixel (level 1). Measured better with the Medium preset and one-way
        ; flow, the defaults; other combinations keep the plain sample (0).
        nvidia_occlusion_aware={(p.FlowPreset == NvidiaFlowPreset.Medium && !p.BidirectionalFlow ? 1 : 0)}
        ; The engine module's cockpit mask keeps the cockpit still in generated frames (with Engine Optimizations off the
        ; module runs for it in its Perception-only mode).
        cockpit_mask=1
        ; The engine module's HUD symbols: taken out before frame generation and put back on the generated frames
        ; (without Sharp HUD the helmet's symbols only, GitHub #64).
        hud_symbology={(p.UsesSymbologyLayer ? 1 : 0)}{HelmetOptions(p)}
        ; With the engine module's cockpit depth too, the cockpit is reprojected exactly when the head moves (no block: no cost).
        cockpit_depth=1
        ; DCS's own motion vectors for terrain, aircraft, water and sky, checked against the colours (NVIDIA path only).
        dcs_motion={(p.FrameGen == FrameGeneration.Nvidia ? 1 : 0)}
        ; Generated-frame quality options (patch 0104, NVIDIA path only; off by default until flown).
        dcs_motion_sky_occlusion={FineTune(p, p.FrameGenSkyOcclusion)}
        nvidia_edge_choice={FineTune(p, p.FrameGenEdgeChoice)}
        dcs_motion_mask_band={FineTune(p, p.FrameGenMaskBand)}
        dcs_motion_hud_guard={FineTune(p, p.FrameGenHudGuard)}
        ; A still HUD in front of a moving world stays still in the generated frames (NVIDIA path only).
        hud_fix={(p.UsesHudFix ? 1 : 0)}
        ; The focus view's own motion vectors in the focus area (patch 0128, NVIDIA path only; off until flown).
        dcs_motion_focus={NvidiaOption(p, p.FrameGenFocusMotion)}
        ; A distant aircraft's motion spread over its edge (patch 0130, NVIDIA path only; off until flown).
        dcs_motion_cover={FineTune(p, p.FrameGenCover)}
        ; Sharper generated frames with foveated frame generation (patch 0141): off until flown.
        sharp_composition={(p.FrameGenSharpComposition && p.UsesFoveatedFrameGen ? 1 : 0)}
        diag_vram={(p.DiagnosticVram ? 1 : 0)}
        ; The late-first-frame lead at a fixed 2X with Auto off (patches 0131, 0133): off until a flight shows a gain.
        leader_lead_fixed={(p.FrameGenLeaderLeadFixed ? 1 : 0)}
        ; Panel only (no frame generation): DCS's instance gets no extension it did not ask for.
        visibility_mask={(p.FrameGen == FrameGeneration.Off ? 0 : 1)}
        smooth_cursor={(p.SmoothCursor ? 1 : 0)}
        cursor_follow_mouse={(p.SmoothCursor ? 1 : 0)}
        cursor_templates={cursorTemplates ?? ""}{EdgeLead.OfxrLines(p, p.UsesHeadTurnCompensation)}

        [diagnostics]
        logging_enabled={(p.DiagnosticRecorder && p.FrameGen != FrameGeneration.Off ? 1 : 0)}
        max_file_mb={(p.DiagnosticFrameRecords ? 1024 : 256)}
        flush_each_event=0{(p.DiagnosticFrameRecords ? "\nframe_records=1" : "")}

        [overlay]
        position={(p.ShowOverlay && p.FrameGen != FrameGeneration.Off ? "upper_right" : "off")}
        panel_position={p.HeadsetPanelPosition switch { PanelPosition.UpperLeft => "upper_left", PanelPosition.LowerRight => "lower_right", PanelPosition.LowerLeft => "lower_left", _ => "upper_right" }}

        """;

    /// <summary>PupilShift.ini, next to the pupil shift layer, which re-reads it about once a second while DCS runs. The
    /// layer carries Pupil shift ([PupilShift] Enabled) and Depth boost ([DepthBoost] Enabled), each on its own.</summary>
    public static string PupilShift(VrProfile p, double? ipdMm = null) => $"""
        ; DCS Control pupil shift layer (Pupil shift and Depth boost). Changes apply live while DCS runs.
        ; [PupilShift] Enabled is the pupil correction; with 0 the layer still runs for Depth boost.
        [PupilShift]
        Enabled={(p.UsesPupilShift ? 1 : 0)}
        ; In-flight switch, virtual-key:modifiers (1 Ctrl, 2 Alt, 4 Shift); 0:0 off.
        Toggle={NeuralHotkeys.Environment(p.PupilShiftToggleKey, NeuralHotkeys.PupilDefault)}
        ; Pupil to eye rotation centre, millimetres.
        EyeRadiusMm={Number(p.PupilShiftEyeRadiusMm)}
        ; Lens virtual image distance, metres.
        VirtualImageM={Number(p.PupilShiftVirtualImageM)}
        ; Gaze beyond this angle is treated as this angle.
        MaxGazeDeg=35
        ; Eye distance in millimetres, 0 = the headset's own: DCS's custom IPD, which the layer applies itself (DCS would
        ; otherwise replace the eyes' sideways position after the layer and undo the pupil's sideways shift).
        Ipd={Number(ipdMm ?? 0)}
        ; Testing only: a fixed gaze instead of the eye tracker.
        SimulateGaze=0
        SimulateGazeXDeg=0
        SimulateGazeYDeg=0{PublishGazeLines(p)}{FixedFocusLines(p)}{LayerGazeOffLine(p)}

        ; Depth boost: the eye distance above (Ipd, or the headset's) times a scale that rises while the eyes fixate far
        ; and returns to 1 when they fixate nearer than NearM (the cockpit). docs/PERCEPTION.md, docs/FIXATION_DEPTH.md.
        [DepthBoost]
        Enabled={(p.UsesDepthBoost ? 1 : 0)}
        ; In-flight switch, virtual-key:modifiers (1 Ctrl, 2 Alt, 4 Shift); 0:0 off.
        Toggle={NeuralHotkeys.Environment(p.DepthBoostToggleKey, NeuralHotkeys.DepthBoostDefault)}
        ; realistic: scale 1 up to FarStartM, MaxScale from FarFullM (log ramp between); enhanced: the same from 3 m to 50 m.
        Mode={(p.DepthBoostMode == DepthBoostMode.Enhanced ? "enhanced" : "realistic")}
        MaxScale={Number(p.DepthBoostActiveMax)}
        FarStartM={Number(p.DepthBoostMode == DepthBoostMode.Enhanced ? VrProfile.DepthBoostEnhancedStartM : p.DepthBoostFarStartM)}
        FarFullM={Number(p.DepthBoostMode == DepthBoostMode.Enhanced ? VrProfile.DepthBoostEnhancedFullM : p.DepthBoostFarFullM)}
        NearM={Number(p.DepthBoostNearM)}
        ; Below this height above the ground (metres) the scale goes back to 1; 0 off.
        MinAglM={(p.UsesAltitudeGate ? Number(p.DepthBoostMinAglM) : "0")}
        ; Rates in millimetres of eye distance per second: towards MaxScale (below the disparity-change threshold for
        ; the cockpit at 0.5 m), back towards 1, and the extra change allowed during a saccade.
        UpMmPerS=5
        DownMmPerS=40
        SaccadeStepMm=4
        ; MaxScale is capped so the return to 1 at DownMmPerS takes at most this long (with the engine's dual camera the cap is MaxScale itself).
        RecoverMs=800
        ; Without a fresh gaze (a blink) the scale holds this long, then returns to 1.
        HoldMs=500
        ; gradual: the rates above, confirmed after the eyes land. predictive: during a saccade the landing is predicted
        ; from Pimax PVR's gaze (sampled at PredictPollHz) and the engine's depth grid, and one step of at most
        ; PredictMaxStepMm (and PredictDisparityDeg of disparity at the landing) is made in flight; the rest follows the
        ; rates. Saccades predicted shorter than PredictMinDeg, or with less than PredictLeadFrames frames left, use gradual.
        ; With the dual camera the scale only moves smoothly: the transition is gradual and has no in-flight switch.
        Transition=gradual
        TransitionToggle=0:0
        PredictMinDeg=8
        PredictMaxStepMm=12
        PredictDisparityDeg=0.4
        PredictLeadFrames=0.5
        PredictPollHz=500{DlssPresetLines(p)}{HeadPoseLines(p)}

        """;

    public static string LayerManifest(string name, string library, int implementationVersion, string description) => JsonData.Serialize(new
    {
        file_format_version = "1.0.0",
        api_layer = new
        {
            name, library_path = Path.GetFullPath(library), api_version = "1.0",
            implementation_version = implementationVersion.ToString(CultureInfo.InvariantCulture), description
        }
    });

    internal static string HeadFocusLines(VrProfile p) => !p.SupportsHeadFocus ? "" : $"""

        dcsvr_head_focus={(p.UsesHeadFocus ? 1 : 0)}
        dcsvr_head_yaw_gain={Number(p.QuadHeadYawGain)}
        dcsvr_head_pitch_gain={Number(p.QuadHeadPitchGain)}
        dcsvr_head_yaw_deadzone={Number(p.QuadHeadYawDeadzone)}
        dcsvr_head_pitch_deadzone={Number(p.QuadHeadPitchDeadzone)}
        """;

    public static string QuadViews(VrProfile p) => $"""
        [exe:DCS]
        peripheral_multiplier={Number(p.PeripheralScale)}
        focus_multiplier={Number(p.QuadFocusScale)}
        stereo_output_multiplier={Number(p.QuadOutputScale)}
        sharpen_focus_view={Number(p.QuadSharpening)}
        smoothen_focus_view_edges={Number(p.QuadEdgeBlend)}
        focus_view_shape={(p.QuadRoundFocus ? 2 : 8)}
        dcsvr_sharpen_taper={(p.QuadSharpenTaper ? 1 : 0)}
        dcsvr_shared_sharpening=1
        dcsvr_edge_match={(p.QuadHideFocusEdge && p.QuadEdgeMatch ? "0.6" : "0")}
        dcsvr_periphery_sharpen={Number(p.QuadPeripheryContrast)}
        horizontal_fixed_section={Number(Math.Min(p.FoveaWidth, .9))}
        vertical_fixed_section={Number(Math.Min(p.FoveaHeight, .9))}
        horizontal_focus_section={Number(Math.Min(p.FoveaWidth, .9))}
        vertical_focus_section={Number(Math.Min(p.FoveaHeight, .9))}{QuadOffsetLines(p)}
        force_no_eye_tracking={(p.Gaze == GazeMode.Fixed ? 1 : 0)}{HeadFocusLines(p)}
        turbo_mode={(p.UsesQuadTurbo ? 1 : 0)}
        dcsvr_two_layers={TwoLayers(p)}{FocusAlphaLine(p)}
        dcsvr_saccade_widening={(p.QuadSaccadeLead && p.Gaze == GazeMode.EyeTracked ? 1 : 0)}
        dcsvr_saccade_speed=120
        dcsvr_saccade_tail={(p.UsesQuadSaccadeTail ? 1 : 0)}
        dcsvr_saccade_end_speed=50
        dcsvr_saccade_lead_ms={Int(p.QuadSaccadeLeadMs)}
        dcsvr_saccade_max_extend={Number(p.QuadSaccadeMaxExtend)}
        dcsvr_saccade_hold_ms={Int(p.QuadSaccadeHoldMs)}
        dcsvr_gaze_deadzone={(p.QuadGazeStabilize && p.Gaze == GazeMode.EyeTracked ? "0.5" : "0")}
        dcsvr_lost_ease_ms={(p.UsesQuadLostGazeEase ? "150" : "0")}
        dcsvr_temporal={(p.UsesPeripheryStability ? 1 : 0)}
        dcsvr_temporal_tau_ms={Number(Math.Round(VrProfile.PeripheryStabilityMaxTauMs * Math.Clamp(p.PeripheryStabilityStrength, 0, 1), 1))}
        dcsvr_temporal_ramp_deg=8
        dcsvr_temporal_clip=1
        dcsvr_temporal_debug=0
        dcsvr_temporal_saccade_reset={(p.QuadHideFocusEdge && p.QuadKeepHistoryOnSaccade ? 0 : 1)}
        dcsvr_gaze_glide_ms={(p.QuadHideFocusEdge && p.Gaze == GazeMode.EyeTracked ? Int(Math.Clamp(p.QuadGazeGlideMs, 0, 100)) : "0")}
        dcsvr_focus_fade_in={(p.QuadHideFocusEdge ? Number(Math.Clamp(p.QuadFocusFadeIn, 0, 3)) : "0")}
        dcsvr_band_match={(p.QuadHideFocusEdge ? Number(Math.Clamp(p.QuadBandMatch, 0, 1)) : "0")}
        dcsvr_band_match_color={(p.QuadHideFocusEdge && p.QuadBandMatchColor && p.QuadBandMatch > 0 ? 1 : 0)}
        dcsvr_far_depth={(p.UsesFarDepth ? 1 : 0)}
        dcsvr_far_depth_preset={p.FarDepthPreset.ToString().ToLowerInvariant()}
        dcsvr_far_depth_toggle={(p.UsesFarDepth ? NeuralHotkeys.Environment(p.FarDepthToggleKey, NeuralHotkeys.FarDepthDefault) : "0:0")}{EdgeLead.QuadLines(p, p.UsesHeadTurnCompensation)}

        """;

    public static string ExplicitManifest(string existing, string manifestPath)
    {
        var root = JsonNode.Parse(existing)?.AsObject() ?? throw new InvalidDataException("Invalid OpenXR manifest.");
        var layer = root["api_layer"]?.AsObject() ?? throw new InvalidDataException("Manifest is missing api_layer.");
        var library = layer["library_path"]?.GetValue<string>() ?? throw new InvalidDataException("Manifest is missing library_path.");
        var absoluteLibrary = Path.GetFullPath(library, Path.GetDirectoryName(Path.GetFullPath(manifestPath))!);
        if (!File.Exists(absoluteLibrary)) throw new InvalidDataException("The layer library does not exist.");
        layer["library_path"] = absoluteLibrary;
        layer.Remove("enable_environment"); layer.Remove("disable_environment");
        return root.ToJsonString(JsonData.Options);
    }
}
