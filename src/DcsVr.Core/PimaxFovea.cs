using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>Pimax Play's stored per-side values for one eye (runtime_quadviews_fine_fov_*). <see cref="Width"/> and
/// <see cref="Height"/> are the mean stored values: the focus size in Quick mode, the part left out in Fine mode
/// (<see cref="PimaxFovea.Convert"/>).</summary>
public sealed record PimaxEyeFov(double Left, double Right, double Up, double Down)
{
    public double Width => (Left + Right) / 2;
    public double Height => (Up + Down) / 2;
}

/// <summary>Bundled Quad Views values converted from Pimax Play's settings.</summary>
/// <param name="Transition">Pimax blends the focus edge (Transition Mode Linear or Alpha, not Off).</param>
/// <param name="RequestedWidth">Width before the bundled provider's limits (0.1 to 0.9).</param>
/// <param name="NativeWidth">The focus share of the view Pimax's own Quad Views renders from the same settings: with
/// Custom 1 − the stored value per side (docs/INTERFACE.md, "Pimax presets and the real focus size": what is measured
/// and what is not), with a preset the preset's own (<see cref="PimaxPresets"/>). 0 when unknown.</param>
/// <param name="Preset">The name of the Pimax preset these values are (<see cref="PimaxPresets"/>); null for Custom.</param>
/// <param name="FixedWidth">A preset's focus without eye tracking, used by a profile with a fixed focus (a preset has two
/// sizes; <see cref="Width"/> is the eye-tracked one). 0 for Custom, whose one size serves both.</param>
/// <param name="FromEdges">Fine mode: the sliders are distances from the view's edges, and the size is what they leave.</param>
/// <param name="SideOffset">Where Pimax puts the focus beside the point looked at (or the middle of the view with a fixed
/// focus), left eye, in the units of <see cref="VrProfile.QuadHorizontalOffset"/>: Fine's sides that are not equal.
/// Positive is outward, negative toward the nose. 0 in Quick mode and with a preset.</param>
/// <param name="RightSideOffset">The right eye's own, when Fine's sliders for the two eyes do not mirror each other; null when they do.</param>
/// <param name="VerticalOffset">Pimax Play's Vertical Offset, with Fine's top and bottom that are not equal; up is positive.</param>
public sealed record PimaxConversion(double Width, double Height, double FocusScale, double PeripheralScale, bool Transition,
    double RequestedWidth, double RequestedHeight, bool Clamped, bool Asymmetric, double NativeWidth = 0, double NativeHeight = 0, string? Preset = null, double FixedWidth = 0, double FixedHeight = 0, bool FromEdges = false,
    double SideOffset = 0, double? RightSideOffset = null, double VerticalOffset = 0)
{
    /// <summary>The focus size a profile gets: a preset's fixed-focus size without eye tracking, else the one size.</summary>
    public (double Width, double Height) For(GazeMode gaze) => gaze == GazeMode.Fixed && FixedWidth > 0 && FixedHeight > 0 ? (FixedWidth, FixedHeight) : (Width, Height);
}

/// <summary>One of Pimax's Quad View presets as Pimax's runtime logs it: the two densities and the half field of view of the
/// focus with a tracked gaze ("foveated focus fov"), in radians, across and up.</summary>
public sealed record PimaxPreset(int Level, string Name, double FocusDensity, double PeripheralDensity, double TrackedHalfFovH, double TrackedHalfFovV)
{
    /// <summary>The focus share of the view with a tracked gaze, derived (<see cref="PimaxPresets"/>), not measured.</summary>
    public double TrackedWidth => PimaxPresets.Share(TrackedHalfFovH, PimaxPresets.ViewHalfAngleH);
    public double TrackedHeight => PimaxPresets.Share(TrackedHalfFovV, PimaxPresets.ViewHalfAngleV);
}

/// <summary>
/// Pimax's Quad View presets (runtime_quadviews_rendering_level 0 to 3). Nothing of a preset is saved in global.json:
/// these are the runtime's own values, from its log and from a measurement on 2026-11-16/17 with Pimax Play 2.0.4.329
/// on a Crystal Super, stock DCS, no DCS Control component and an observer layer that logs the views
/// (artifacts/issues/fovea-presets, README.md and P0 to P3).
/// The runtime's log, per preset: "non-foveated focus fov = [0.41, 0.41, 0.41, 0.41]" (the same for all four, used
/// while eye tracking is not available), "foveated focus fov = [...]" (with eye tracking: Performance [0.24, 0.24,
/// 0.27, 0.27], Balanced [0.28, 0.28, 0.29, 0.29], Quality [0.30 × 4], Extreme [0.35, 0.35, 0.30, 0.30]), "full fov =
/// [-0.991678, 0.801335, 0.901787, -0.901787]" (the view's angles in radians: left, right, up, down) and "ffr config
/// params using, m_peripheralPixelDensity = …, m_focusPixelDensity = …" (one pair per preset, whatever the gaze):
/// Performance 0.30 / 1.0, Balanced 0.32 / 1.1, Quality 0.32 / 1.225, Extreme 0.32 / 1.35.
/// MEASURED, without eye tracking (the headset on its stand), the same for all four: whole view, left eye, tangents
/// L −1.5293 R 1.0324 U 1.2648 D −1.2648; focus view L −0.6277 R 0.5438 U 0.5750 D −0.5750 (the right eye mirrored):
/// 45.73 % × 45.47 % of the view, no vertical offset; recommended sizes of a 5424 × 5356 view, periphery / focus:
/// 1628 × 1606 / 2480 × 2436, 1736 × 1714 / 2728 × 2678, 1736 × 1714 / 3038 × 2984, 1736 × 1714 / 3348 × 3288.
/// THE RULE that turns a "focus fov" number into that rectangle, fitted to the measurement: the number is a half field
/// of view in radians, the four are left, right, up, down like "full fov", and the focus share of the view on an axis
/// is the number divided by half the view's angle on that axis (across (0.991678 + 0.801335) / 2 = 0.896507, up
/// 0.901787), applied as a share of the view's tangent width about the focus centre. 0.41 gives 45.733 % × 45.465 %
/// against the measured 45.731 % × 45.462 %: every side of both eyes within 0.0001 of a tangent. (Not fitting: a
/// share of each side's own tangent, 0.627 / 0.423 / 0.519 against 0.6277 / 0.5438 / 0.5750; a plain share of the
/// half width, 41 %.) Custom is another path in the runtime ("fine fov", a plain share: 0.70 measured as 70.00 %).
/// DERIVED, not measured: the focus with a tracked gaze, the rule applied to each preset's "foveated focus fov":
/// Performance 26.8 % × 29.9 %, Balanced 31.2 % × 32.2 %, Quality 33.5 % × 33.3 %, Extreme 39.0 % × 33.3 %. No run with a
/// worn headset has confirmed these, nor whether the runtime widens the focus near the view's edge as Quad Views does.
/// The view's angles are a Crystal Super's; another headset's differ a little.
/// The focus centre without a gaze is at tangent −0.042 in the left eye, 2.4 degrees outwards of straight ahead, in
/// presets and Custom alike. The bundled layer's fixed focus sits there too with dcsvr_focus_distance=-1 (the built layer
/// before a pretend runtime, eyes 65.5 mm apart), by default 1.9 degrees toward the nose; no horizontal offset is written.
/// </summary>
public static class PimaxPresets
{
    /// <summary>Half the view's angle across and up, radians (the runtime's "full fov", Crystal Super).</summary>
    public const double ViewHalfAngleH = (0.991678 + 0.801335) / 2, ViewHalfAngleV = 0.901787;
    /// <summary>The runtime's "non-foveated focus fov", radians: the focus without eye tracking, every preset.</summary>
    public const double FixedHalfFov = 0.41;
    /// <summary>The focus without eye tracking as measured (the observer's tangents): 45.73 % × 45.47 % of the view.</summary>
    public const double FocusWidth = (0.6277 + 0.5438) / (1.5293 + 1.0324);
    public const double FocusHeight = (0.5750 + 0.5750) / (1.2648 + 1.2648);
    /// <summary>The fitted rule: a "focus fov" half angle as a share of the view on that axis.</summary>
    public static double Share(double halfFov, double viewHalfAngle) => halfFov / viewHalfAngle;
    public static readonly PimaxPreset Performance = new(0, "Performance", 1.0, .30, .24, .27);
    public static readonly PimaxPreset Balanced = new(1, "Balanced", 1.1, .32, .28, .29);
    public static readonly PimaxPreset Quality = new(2, "Quality", 1.225, .32, .30, .30);
    public static readonly PimaxPreset Extreme = new(3, "Extreme", 1.35, .32, .35, .30);
    public static IReadOnlyList<PimaxPreset> All { get; } = [Performance, Balanced, Quality, Extreme];
    public static PimaxPreset? Find(int? level) => All.FirstOrDefault(p => p.Level == level);
    /// <summary>The bundled Quad Views values of a preset: the eye-tracked focus (derived) as the size, the measured one
    /// without eye tracking as the fixed size. Its edge keeps the profile's blending (a preset's own transition is not known).</summary>
    public static PimaxConversion Convert(PimaxPreset preset) =>
        new(preset.TrackedWidth, preset.TrackedHeight, preset.FocusDensity, preset.PeripheralDensity, true, preset.TrackedWidth, preset.TrackedHeight, false, false,
            preset.TrackedWidth, preset.TrackedHeight, preset.Name, FocusWidth, FocusHeight);
}

/// <summary>One control of Pimax Play's Quad View page: Pimax Play's own label and the value exactly as it displays it.</summary>
public sealed record PimaxControl(string Label, string Value);

/// <summary>
/// Pimax Play's Quad View page as Pimax Play itself shows it. The rules are Pimax Play's own (pimaxui app.asar,
/// quadviewFov store): Center Resolution = round(50 + gaze × 250) (0.28 → 120); Peripheral Resolution = round(1 + periphery × 99)
/// (0.1414 → 15); Quick FOV = round(stored × 100); Fine "→ Center" = floor(stored × 50) (0.66 → 33, 0.20 → 10; 0.99 → 50);
/// Vertical Offset = round(−100 + (stored + 0.5) × 200); Transition Range and Alpha = round(stored × 100);
/// Transition Mode −1 Off, 1 Alpha, anything else Linear. Missing values show Pimax Play's defaults.
/// </summary>
public sealed record PimaxPlayView(string Mode, int CenterResolution, int PeripheralResolution, int HorizontalFov, int VerticalFov, int VerticalOffset,
    int Top, int Bottom, int LeftEyeLeft, int LeftEyeRight, int RightEyeLeft, int RightEyeRight,
    string TransitionMode, int TransitionRange, string TransitionCurve, int Alpha)
{
    public bool Fine => Mode == "Fine";

    /// <summary>The controls in Pimax Play's order for the selected mode. Like Pimax Play, Transition Range and the
    /// curve or alpha slider appear only in Fine mode with the transition on.</summary>
    public IReadOnlyList<PimaxControl> Controls
    {
        get
        {
            static string P(int v) => v.ToString(CultureInfo.InvariantCulture) + "%";
            var list = new List<PimaxControl> { new("Center Resolution", P(CenterResolution)), new("Peripheral Resolution", P(PeripheralResolution)) };
            if (Fine)
                list.AddRange([new("Top → Center", P(Top)), new("Bottom → Center", P(Bottom)), new("L-Eye Left → Center", P(LeftEyeLeft)),
                    new("L-Eye Right → Center", P(LeftEyeRight)), new("R-Eye Left → Center", P(RightEyeLeft)), new("R-Eye Right → Center", P(RightEyeRight))]);
            else
                list.AddRange([new("Horizontal FOV", P(HorizontalFov)), new("Vertical FOV", P(VerticalFov)), new("Vertical Offset", VerticalOffset.ToString(CultureInfo.InvariantCulture))]);
            list.Add(new("Transition Mode", TransitionMode));
            if (Fine && TransitionMode != "Off")
            {
                list.Add(new("Transition Range", P(TransitionRange)));
                list.Add(TransitionMode == "Linear" ? new("Transition Curve", TransitionCurve) : new("Alpha", P(Alpha)));
            }
            return list;
        }
    }

    /// <summary>"Quick 33% × 33% · 125% · 20%" or "Fine 33/10 · 33/33 · 125% · 20%" (L-eye left/right · top/bottom).</summary>
    public string Short => Fine
        ? FormattableString.Invariant($"Fine {LeftEyeLeft}/{LeftEyeRight}{(RightEyeLeft == LeftEyeRight && RightEyeRight == LeftEyeLeft ? "" : $" (R {RightEyeLeft}/{RightEyeRight})")} · {Top}/{Bottom} · {CenterResolution}% · {PeripheralResolution}%")
        : FormattableString.Invariant($"Quick {HorizontalFov}% × {VerticalFov}% · {CenterResolution}% · {PeripheralResolution}%");
}

/// <summary>Pimax Play's Quad View settings as read from %APPDATA%\Pimax\AppConfig\global.json. Never written.</summary>
/// <param name="FineType">piplay_quadviews_fine_type: 0 Quick, 1 Fine (the tab selected in Pimax Play).</param>
/// <param name="Play">The page as Pimax Play shows it: sliders from the piplay_* keys, shared values from runtime_*.</param>
/// <param name="Mismatch">Set when Pimax Play's sliders and the runtime_* values its runtime uses disagree.</param>
/// <param name="Enabled">runtime_enable_openxr_quadviews_fr: Pimax's own switch for its Quad Views; null when not saved.</param>
/// <param name="Level">runtime_quadviews_rendering_level: Pimax's Quad View preset (see <see cref="PimaxQuadViewsSettings.Preset"/>); null when not saved.</param>
/// <param name="VerticalOffset">runtime_quadviews_vertical_focus_offset as stored, -0.5 to 0.5: Pimax's runtime uses it in Quick
/// and Fine alike. 0 when not saved, as its service has it then (Pimax Play's page shows -10).</param>
public sealed record PimaxQuadViewsSettings(
    string Path, DateTimeOffset Modified, int? FineType, double? QuickHorizontal, double? QuickVertical,
    PimaxEyeFov LeftEye, PimaxEyeFov RightEye, bool FromQuickSliders, double GazeResolutionScale, double PeripheryResolutionScale,
    int TransitionType, double? BlendArea, PimaxConversion Converted, PimaxPlayView Play, string? Mismatch, int? Level = null, bool? Enabled = null, double VerticalOffset = 0)
{
    /// <summary>Pimax's own preset levels (Pimax Play and Pimax EVO, pimaxui QV_PRESET_OPTIONS): −1 Off, 0 Performance,
    /// 1 Balanced, 2 Quality, 3 Extreme, 5 Custom (4 is the older Custom).</summary>
    public const int CustomLevel = 5, LegacyCustomLevel = 4, OffLevel = -1;
    /// <summary>Anything but Custom is selected: a preset, or Quad View Off (<see cref="QuadViewsOff"/>). Pimax's runtime
    /// then renders the preset's built-in focus size and resolution (or no focus at all); the saved runtime_quadviews_*
    /// values are only the Custom page's and are not used (Pimax EVO 2.0 also rewrites them at start-up while a preset is
    /// on). Without the key (older Pimax Play) the saved values are used.</summary>
    public bool Preset => Level is { } level && level != CustomLevel && level != LegacyCustomLevel;
    /// <summary>A preset whose values are known (<see cref="PimaxPresets"/>): bundled Quad Views renders it.</summary>
    public PimaxPreset? Measured => PimaxPresets.Find(Level);
    /// <summary>Not Custom and not a known preset (Quad View Off, or a level this version does not know): there are no
    /// Pimax values to follow, and the profile's own focus values are used.</summary>
    public bool Unreadable => Preset && Measured is null;
    /// <summary>Quad View is Off in Pimax (level −1): not a preset, Pimax renders no focus area.</summary>
    public bool QuadViewsOff => Level == OffLevel;
    /// <summary>Pimax's own Quad Views renders no focus area: Off, or its switch alone is off with the level kept (Pimax Play
    /// and Pimax EVO write either, by the page used, and switch it off themselves with a custom field of view). Bundled
    /// Quad Views needs neither: with the switch alone off it goes on following the values Pimax keeps.</summary>
    public bool NativeOff => QuadViewsOff || Enabled == false;
    public string PresetName => Level switch { -1 => "Off", 0 => "Performance", 1 => "Balanced", 2 => "Quality", 3 => "Extreme", { } l => "level " + l.ToString(CultureInfo.InvariantCulture), null => "Custom" };
    public string Mode => FineType == 1 ? "Fine" : "Quick";
    /// <summary>The values in Pimax's units for messages: "Quick 33% × 33% · 113% · 20%" (with "· offset -10" when Pimax
    /// Play's Vertical Offset is not 0), the preset's name, or "Quad View Off".</summary>
    public string Short => QuadViewsOff ? "Quad View Off" : Preset ? $"preset {PresetName}" : Play.Short + (VerticalOffset == 0 ? "" : FormattableString.Invariant($" · offset {PimaxPlayUnits.VerticalOffset(VerticalOffset)}"));
    /// <summary>Changes whenever a value that reaches the bundled provider changes (or the preset changes). With a preset
    /// (or Off) only the level counts: the saved Custom values are not used, and Pimax EVO rewrites them at start-up, which
    /// must not read as a change.</summary>
    public string Stamp => Preset ? "preset " + Level!.Value.ToString(CultureInfo.InvariantCulture)
        : AppliedFovea.RealSize + string.Join('|', new[] { Converted.Width, Converted.Height, Converted.FocusScale, Converted.PeripheralScale, Converted.Transition ? 1 : 0 }
            .Select(v => v.ToString("G9", CultureInfo.InvariantCulture))) + AppliedFovea.At + string.Join(' ', new[] { Converted.SideOffset, Converted.RightSideOffset ?? Converted.SideOffset, Converted.VerticalOffset }
            .Select(v => v.ToString("G9", CultureInfo.InvariantCulture)));
    /// <summary>Fine mode where its real size is a larger area than versions up to 0.8.1 rendered (the sum of the sliders as
    /// the size): that earlier size. Null when the real size is no larger, in Quick mode and with a preset.</summary>
    public (double Width, double Height)? ShownSize
    {
        get
        {
            if (Preset || !Converted.FromEdges) return null;
            double Axis(double left, double right) => Math.Clamp((left + right) / 2, PimaxFovea.ProviderFloor, PimaxFovea.ProviderCap);
            var (width, height) = (Axis(LeftEye.Width, RightEye.Width), Axis(LeftEye.Height, RightEye.Height));
            return Converted.Width * Converted.Height > width * height + 1e-6 ? (width, height) : null;
        }
    }
}

/// <summary>The profile that will be written, after taking the focus area from Pimax Play when the profile asks for it.</summary>
/// <param name="Applies">The profile takes its focus area from Pimax Play (bundled Quad Views, source Pimax Play).</param>
public sealed record FoveaResolution(VrProfile Profile, bool Applies, PimaxQuadViewsSettings? Pimax, IReadOnlyList<string> Notes);

/// <summary>The Pimax Play values converted and written to bundled Quad Views at Apply (pimax-fovea.json in the profile
/// folder). profile.json keeps the user's own values; this keeps what DCS actually uses, for "changed since Apply".</summary>
/// <param name="Stamp">Starts with <see cref="RealSize"/> when Custom values were written with Fine mode at its real size;
/// versions up to 0.8.1 wrote none (they read the file the same, the stamp is only text). Null: the profile's own values.</param>
/// <param name="QuadVerticalOffset">The vertical offset written: Pimax Play's (0 up to 0.8.1), the profile's own when its own
/// values were written (Quad View Off in Pimax). A file saved before the setting existed has none, which is 0 as written then.</param>
/// <param name="QuadHorizontalOffset">The same for the horizontal offset of a fixed focus (GitHub #58).</param>
/// <param name="QuadGazeSideOffset">The horizontal offset of an eye-tracked focus (<see cref="VrProfile.QuadGazeSideOffset"/>), from Pimax Play only.</param>
/// <param name="QuadRightSideOffset">The right eye's own horizontal offset (<see cref="VrProfile.QuadRightSideOffset"/>).</param>
public sealed record AppliedFovea(string? Stamp, double FoveaWidth, double FoveaHeight, double QuadFocusScale, double PeripheralScale, double QuadEdgeBlend, double QuadVerticalOffset = 0, double QuadHorizontalOffset = 0,
    [property: System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingDefault)] double QuadGazeSideOffset = 0,
    [property: System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingDefault)] double? QuadRightSideOffset = null)
{
    /// <summary>Starts the focus position in a stamp of Custom values; versions up to 0.8.1 wrote none (the focus was centred).</summary>
    public const string At = "|at ";
    [System.Text.Json.Serialization.JsonIgnore] public bool Placed => Stamp?.Contains(At, StringComparison.Ordinal) == true;
    public const string FileName = "pimax-fovea.json";
    public const string RealSize = "real|";
    /// <summary>Pimax Play's Custom values as versions up to 0.8.1 read them.</summary>
    [System.Text.Json.Serialization.JsonIgnore] public bool AsShown => Stamp is { } s && !s.StartsWith(RealSize, StringComparison.Ordinal) && !s.StartsWith("preset ", StringComparison.Ordinal);
    public static AppliedFovea From(VrProfile written, string? stamp) =>
        new(stamp, written.FoveaWidth, written.FoveaHeight, written.QuadFocusScale, written.PeripheralScale, written.QuadEdgeBlend, written.QuadVerticalOffset, written.QuadHorizontalOffset, written.QuadGazeSideOffset, written.QuadRightSideOffset);
}

/// <summary>
/// Pimax Play's units, with Pimax Play's own conversion and rounding, and the Quick-style units a profile's own focus
/// values are edited in: Quick Horizontal FOV q is a focus q % of the view wide. Fine's sliders count the other way:
/// "Left → Center" p and "Right → Center" p' leave a focus 100 − p − p' % wide (<see cref="PimaxFovea.Convert"/>).
/// </summary>
public static class PimaxPlayUnits
{
    /// <summary>JavaScript's Math.round (half up), which Pimax Play uses.</summary>
    public static double JsRound(double value) => Math.Floor(value + .5);
    public static int CenterResolution(double gaze) => (int)JsRound(50 + Math.Clamp(gaze, 0, 1) * 250);
    public static int PeripheralResolution(double periphery) => (int)JsRound(1 + Math.Clamp(periphery, 0, 1) * 99);
    public static int QuickFov(double? stored) => (int)Math.Clamp(JsRound((stored is > 0 ? stored.Value : .33) * 100), 5, 90);
    /// <summary>Pimax Play floors stored × 50. The stored value is a float32 (0.58 is kept as 0.5799999833), so a 1e-4
    /// tolerance shows the value that was set rather than one less.</summary>
    public static int FineFov(double? stored, bool inner = false)
    {
        var raw = stored is > 0 ? stored.Value : inner ? .2 : .66;
        return raw >= .99 ? 50 : (int)Math.Clamp(Math.Floor(raw * 50 + 1e-4), 5, 50);
    }
    public static int VerticalOffset(double? stored) => stored is not { } raw ? -10 : (int)JsRound(-100 + (Math.Clamp(raw, -.5, .5) + .5) * 200);
    public static int TransitionRange(double? stored) => stored is > 0 ? (int)Math.Clamp(JsRound(stored.Value * 100), 1, 50) : 5;
    public static int Alpha(double? stored) => stored is not { } raw ? 50 : (int)Math.Clamp(JsRound(raw * 100), 5, 95);
    public static string TransitionMode(int? type) => type == -1 ? "Off" : type == 1 ? "Alpha" : "Linear";
    public static string TransitionCurve(int? mode) => mode is >= 0 and <= 3 ? new[] { "Linear", "Power2", "Sqrt", "Sigmoid" }[mode.Value] : "Linear";
    /// <summary>What Pimax Play writes to runtime_quadviews_fine_fov_* for a slider value.</summary>
    public static double QuickStored(int value) => Math.Round(value * .01, 4);
    public static double FineStored(int value) => value >= 50 ? .99 : Math.Round(value / 50.0, 4);

    // A profile's own focus values in Pimax Play's Quick units, converted exactly like Pimax Quick (stored to 4 decimals as Pimax does).
    public static double QuickFovFromShare(double share) => share * 100;
    /// <summary>Four decimals exactly as the interface rounds them (JavaScript's Number(v.toFixed(4))): by the value's
    /// exact decimal expansion. Math.Round(v, 4) scales first and rounds 0.25745 down where the interface stores 0.2575.</summary>
    public static double Fixed4(double value) => double.Parse(value.ToString("F4", System.Globalization.CultureInfo.InvariantCulture), System.Globalization.CultureInfo.InvariantCulture);
    public static double ShareFromQuickFov(double quickFov) => Fixed4(quickFov * .01);
    // Pimax's runtime turns the stored gaze and periphery values into pixel densities (pvr_client log, Pimax Play 2026-10:
    // gaze 0.28 → m_focusPixelDensity 1.2; periphery 0.1414 → m_peripheralPixelDensity 0.148572, 0.1919 → 0.198).
    public static double FocusDensity(double gaze) => .5 + gaze * 2.5;
    public static double PeripheryDensity(double periphery) => .01 + periphery * .98;
    /// <summary>Center Resolution is the focus pixel density in %, so 120% is 1.2×.</summary>
    public static double CenterFromDensity(double density) => density * 100;
    public static double DensityFromCenter(double center) => Fixed4(center / 100);
    public static double PeripheralPercent(double density) => 1 + (density - .01) / .98 * 99;
    public static double PeripheryFromPercent(double percent) => Fixed4(PeripheryDensity(Fixed4((percent - 1) / 99)));
    /// <summary>A profile's own vertical offset as Pimax Play shows its Vertical Offset (<see cref="VerticalOffset"/>
    /// without the rounding): stored -0.5 to 0.5 is -100 to 100, so 100 is a quarter of the view's height.</summary>
    public static double OffsetFromStored(double stored) => stored * 200;
    public static double StoredFromOffset(double offset) => Fixed4(offset / 200);
    /// <summary>A profile's own focus values in Pimax Play's Quick units, e.g. "57% × 34% · 113% · 19%" for 0.57 × 0.34, 1.125, 0.19.</summary>
    public static string ProfileShort(VrProfile p) =>
        FormattableString.Invariant($"{JsRound(QuickFovFromShare(p.FoveaWidth))}% × {JsRound(QuickFovFromShare(p.FoveaHeight))}% · {JsRound(CenterFromDensity(p.QuadFocusScale))}% · {JsRound(PeripheralPercent(p.PeripheralScale))}%");
    /// <summary>Focus pixels per eye along one axis, rounded to an even count as Pimax's runtime does (matches its logged
    /// 4088×4038 and 3478×2048 at 5424×5356 × 1.125).</summary>
    public static int FocusPixels(int eyePixels, double share, double density) => (int)(JsRound(eyePixels * share * density / 2) * 2);
}

/// <summary>
/// Converts Pimax Play's Quad View settings to bundled Quad-Views-Foveated values.
/// Fine: a slider is how far that edge of the focus sits from the edge of the view, stored × 2, so the focus is
/// 1 − (left + right) / 2 wide and 1 − (up + down) / 2 high: 0.66/0.20 (33/10 → Center) is 0.57 (GitHub #85). Pimax's
/// runtime renders the same ("fine fov left eye: L=0.2 R=0.7 U=0.32 D=0.32" and 2440×1714 at 5424×5356 for 40/15 · 34/34).
/// Quick: the focus is the percentage Pimax Play shows (product rule), so 25 % is 0.25 × 0.25. Pimax's own runtime
/// renders 1 − that instead ("fine fov left eye: L=0.75" for Quick 25 %, 4882×4820 at 5424×5356 × 1.2).
/// The focus pixel density is 0.5 + gaze_resolution_scale × 2.5, i.e. Center Resolution / 100 (0.28 → logged
/// m_focusPixelDensity 1.2 with Pimax Play 2026-10); the periphery is 0.01 + periphery_resolution_scale × 0.98 (0.1414 → 0.148572).
/// </summary>
public static class PimaxFovea
{
    /// <summary>Pimax Play's settings file; tests and the offline verification point this at fixtures.</summary>
    public static string SettingsPath { get; set; } = System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Pimax", "AppConfig", "global.json");
    /// <summary>Quad-Views-Foveated caps each focus axis at 90 %.</summary>
    public const double ProviderCap = .9;
    /// <summary>The smallest focus per axis Quad-Views-Foveated renders, and a profile may have: 10 %.</summary>
    public const double ProviderFloor = .1;
    /// <summary>The Custom page's values shown when a preset is selected and Pimax Play saved none (Quick 33 %, Center
    /// Resolution 113 %, Peripheral Resolution 20 %, the values <see cref="PimaxPlayUnits.QuickFov"/> also falls back to).
    /// A preset never renders them.</summary>
    public const double DefaultQuickFov = .33, DefaultGaze = .25, DefaultPeriphery = .1919;
    /// <summary>How the selected mode's numbers give the focus size.</summary>
    public static string SizeNote(PimaxQuadViewsSettings pimax) => pimax.Converted.FromEdges
        ? "Each slider moves one edge of the focus in from the edge of the view, and the focus is what is left: Left → Center 33% and Right → Center 10% leave 57%."
        : "The focus is the percentage shown in Pimax Play: Horizontal FOV 25% is a focus 25% of the view wide.";
    public const string Explanation = "Center Resolution 120% is a 1.2× pixel density, as in Pimax's runtime log, and Peripheral Resolution 15% is 0.149.";

    public static bool UsesPimaxPlay(VrProfile profile) =>
        profile.FoveaSource == FoveaSource.PimaxPlay && profile.Runtime != RuntimeKind.VirtualDesktop
        && profile.QuadViews == QuadProvider.QuadViewsFoveated && string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory);

    public static PimaxQuadViewsSettings? Read(string? path = null)
    {
        path ??= SettingsPath;
        try
        {
            if (!File.Exists(path)) return null;
            using var document = JsonDocument.Parse(SharedFile.ReadText(path)); // also while Pimax Play has it open
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;
            double? Read(string name) => root.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.Number && value.TryGetDouble(out var number) && double.IsFinite(number) ? number : null;
            // The level has two stores, Pimax's service and this file. Only this file is read; how Pimax Play writes the
            // two has not been observed (docs/INTERFACE.md, "Pimax presets and the real focus size").
            int? level = Read("runtime_quadviews_rendering_level") is { } lv ? (int)lv : null;
            // With a preset (or Quad View Off) the Custom page's values are not used, and a Pimax Play that never had Custom
            // selected saves none of them (GitHub #63: only the level). The page then shows Pimax Play's defaults.
            var presetOnly = level is { } selected && selected != PimaxQuadViewsSettings.CustomLevel && selected != PimaxQuadViewsSettings.LegacyCustomLevel;
            if ((Read("runtime_quadviews_gaze_resolution_scale") ?? (presetOnly ? DefaultGaze : null)) is not { } gaze
                || (Read("runtime_quadviews_periphery_resolution_scale") ?? (presetOnly ? DefaultPeriphery : null)) is not { } periphery) return null;
            double? quickH = Read("piplay_quadviews_quick_horizontal_gaze_fov_scale") ?? (presetOnly ? DefaultQuickFov : null), quickV = Read("piplay_quadviews_quick_vertical_gaze_fov_scale") ?? (presetOnly ? DefaultQuickFov : null);
            // The runtime_* fine values are what the runtime uses in both modes; the Quick sliders only fill gaps.
            PimaxEyeFov? Eye(string eye)
            {
                var values = new[] { "left", "right", "up", "down" }.Select(side => Read($"runtime_quadviews_fine_fov_{eye}_{side}")).ToArray();
                if (values.All(v => v is not null)) return new(values[0]!.Value, values[1]!.Value, values[2]!.Value, values[3]!.Value);
                return quickH is { } h && quickV is { } v ? new(h, h, v, v) : null;
            }
            var fromQuick = Read("runtime_quadviews_fine_fov_left_left") is null;
            if (Eye("left") is not { } left || Eye("right") is not { } right) return null;
            var type = Read("piplay_quadviews_fine_type") is { } t ? (int)t : (int?)null;
            // The mode changed and the runtime still holds the other mode's numbers (Pimax saves key by key): read in the
            // selected mode, a small focus would become a very large one. The selected mode's own sliders are used then.
            var (runtimeLeft, runtimeRight) = (left, right); string? leftOver = null;
            double? FineSlider(string name) => Read("piplay_quadviews_fine_fov_" + name + "_to_center");
            if (!presetOnly && !fromQuick && quickH is { } qh && quickV is { } qv && FineSlider("left_left") is { } ll && FineSlider("left_right") is { } lr && FineSlider("right_left") is { } rl
                && FineSlider("right_right") is { } rr && FineSlider("top") is { } top && FineSlider("bottom") is { } bottom)
            {
                static bool Same(PimaxEyeFov a, PimaxEyeFov b) => Math.Abs(a.Left - b.Left) < .006 && Math.Abs(a.Right - b.Right) < .006 && Math.Abs(a.Up - b.Up) < .006 && Math.Abs(a.Down - b.Down) < .006;
                PimaxEyeFov quick = new(qh, qh, qv, qv), fineLeft = new(ll, lr, top, bottom), fineRight = new(rl, rr, top, bottom);
                var (ownLeft, ownRight, otherLeft, otherRight) = type == 1 ? (fineLeft, fineRight, quick, quick) : (quick, quick, fineLeft, fineRight);
                if (Same(left, otherLeft) && Same(right, otherRight) && !(Same(left, ownLeft) && Same(right, ownRight)))
                    (left, right, leftOver) = (ownLeft, ownRight, type == 1 ? "Quick" : "Fine");
            }
            // Quick sliders standing in for missing per-side values are sizes, whatever the mode.
            var perSide = new[] { "left", "right" }.All(eye => new[] { "left", "right", "up", "down" }.All(side => Read($"runtime_quadviews_fine_fov_{eye}_{side}") is not null));
            int? transitionType = Read("runtime_quadviews_focus_transition_type") is { } tt ? (int)tt : null;
            var play = new PimaxPlayView(type == 1 ? "Fine" : "Quick", PimaxPlayUnits.CenterResolution(gaze), PimaxPlayUnits.PeripheralResolution(periphery),
                PimaxPlayUnits.QuickFov(quickH), PimaxPlayUnits.QuickFov(quickV), PimaxPlayUnits.VerticalOffset(Read("runtime_quadviews_vertical_focus_offset")),
                PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_top_to_center")), PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_bottom_to_center")),
                PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_left_left_to_center")), PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_left_right_to_center"), inner: true),
                PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_right_left_to_center"), inner: true), PimaxPlayUnits.FineFov(Read("piplay_quadviews_fine_fov_right_right_to_center")),
                PimaxPlayUnits.TransitionMode(transitionType), PimaxPlayUnits.TransitionRange(Read("runtime_quadviews_focus_blend_area")),
                PimaxPlayUnits.TransitionCurve(Read("runtime_quadviews_focus_blend_mode") is { } m ? (int)m : null), PimaxPlayUnits.Alpha(Read("runtime_quadviews_focus_transition_opacity_percent")));
            var vertical = Math.Clamp(Read("runtime_quadviews_vertical_focus_offset") ?? 0, -.5, .5);
            return new(Path.GetFullPath(path), File.GetLastWriteTimeUtc(path), type, quickH, quickV, left, right, fromQuick, gaze, periphery,
                transitionType ?? 0, Read("runtime_quadviews_focus_blend_area"),
                PimaxPresets.Find(level) is { } preset ? PimaxPresets.Convert(preset) : Convert(left, right, gaze, periphery, play.TransitionMode != "Off", play.Fine && perSide, vertical), play,
                fromQuick || level is { } l && l != PimaxQuadViewsSettings.CustomLevel && l != PimaxQuadViewsSettings.LegacyCustomLevel ? null : Mismatch(play, runtimeLeft, runtimeRight, leftOver), level, Read("runtime_enable_openxr_quadviews_fr") is { } on ? on != 0 : null, vertical);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException or ArgumentException) { return null; }
    }

    /// <summary>Compares Pimax Play's sliders for the selected mode with the runtime_* values Pimax's runtime renders with.</summary>
    private static string? Mismatch(PimaxPlayView play, PimaxEyeFov left, PimaxEyeFov right, string? leftOver)
    {
        var differences = new List<string>();
        void Compare(string label, int shown, double expected, params double[] runtime)
        {
            if (runtime.All(r => Math.Abs(r - expected) < .006)) return;
            var used = runtime.Select(r => play.Fine ? PimaxPlayUnits.FineFov(r) : PimaxPlayUnits.QuickFov(r)).Distinct().Select(v => v + "%");
            differences.Add(FormattableString.Invariant($"{label} shows {shown}% but the runtime uses {string.Join(" / ", used)}"));
        }
        if (play.Fine)
        {
            Compare("Top → Center", play.Top, PimaxPlayUnits.FineStored(play.Top), left.Up, right.Up);
            Compare("Bottom → Center", play.Bottom, PimaxPlayUnits.FineStored(play.Bottom), left.Down, right.Down);
            Compare("L-Eye Left → Center", play.LeftEyeLeft, PimaxPlayUnits.FineStored(play.LeftEyeLeft), left.Left);
            Compare("L-Eye Right → Center", play.LeftEyeRight, PimaxPlayUnits.FineStored(play.LeftEyeRight), left.Right);
            Compare("R-Eye Left → Center", play.RightEyeLeft, PimaxPlayUnits.FineStored(play.RightEyeLeft), right.Left);
            Compare("R-Eye Right → Center", play.RightEyeRight, PimaxPlayUnits.FineStored(play.RightEyeRight), right.Right);
        }
        else
        {
            Compare("Horizontal FOV", play.HorizontalFov, PimaxPlayUnits.QuickStored(play.HorizontalFov), left.Left, left.Right, right.Left, right.Right);
            Compare("Vertical FOV", play.VerticalFov, PimaxPlayUnits.QuickStored(play.VerticalFov), left.Up, left.Down, right.Up, right.Down);
        }
        return differences.Count == 0 ? null
            : leftOver is not null ? $"Pimax Play is on {play.Mode}, but its runtime still holds the {leftOver} numbers. Bundled Quad Views uses the {play.Mode} sliders shown here. Save the Quad View page in Pimax Play once more to bring them in line."
            : $"Pimax Play's {play.Mode} sliders and the values its runtime uses differ: {string.Join("; ", differences)}. Pimax's runtime renders with its own values, and so does bundled Quad Views. Open Pimax Play's Quad View page, or restart the Pimax service, to bring them back in line.";
    }

    /// <summary>How far outward of the bundled layer's centre Pimax's runtime (and the bundled layer up to 0.8.1) centres the
    /// focus, in halves of the view (<see cref="VrProfile.QuadHorizontalOffset"/>). Both took the metres of the eye's place
    /// for halves of the view: 0.033 outward with eyes 65.5 mm apart. The bundled layer now aims at a point 1 m away
    /// (dcsvr_focus_distance, patch 0049): 0.026 toward the nose in a Crystal Super's view. 0.053 to 0.064 for eyes 60 to 72 mm
    /// apart: within half a degree of this.</summary>
    public const double PimaxCentreOutward = .058;

    /// <param name="fine">Fine mode: the stored values are distances from the view's edges, not a size.</param>
    /// <param name="vertical">Pimax Play's Vertical Offset as stored, -0.5 to 0.5, up positive.</param>
    public static PimaxConversion Convert(PimaxEyeFov left, PimaxEyeFov right, double gazeScale, double peripheryScale, bool transition, bool fine = false, double vertical = 0)
    {
        // Both eyes normally mirror each other; bundled Quad Views uses one size for both.
        double storedWidth = (left.Width + right.Width) / 2, storedHeight = (left.Height + right.Height) / 2;
        var width = fine ? 1 - storedWidth : storedWidth; var height = fine ? 1 - storedHeight : storedHeight;
        double Axis(double value) => Math.Clamp(value, ProviderFloor, ProviderCap);
        // Fine reaches both limits: 5/5 is exactly 90 % (float32 noise aside), 50/50 leaves 1 %.
        bool Outside(double value) => fine ? value > ProviderCap + 1e-6 || value < ProviderFloor - 1e-6 : value > ProviderCap;
        var asymmetric = Math.Abs(left.Left - left.Right) > .005 || Math.Abs(right.Left - right.Right) > .005 || Math.Abs(left.Up - left.Down) > .005 || Math.Abs(right.Up - right.Down) > .005;
        // Pimax's runtime puts each edge 1 - its stored value from the point looked at, in halves of the view: sides that are
        // not equal move the centre by half their difference (docs/INTERFACE.md, "Where the focus sits").
        static double Place(double value) => Math.Round(Math.Clamp(value, -.5, .5), 6);
        // Sides that are not equal are a place the pilot chose in the headset, seen from Pimax's own centre: kept there.
        var chosen = fine && (Math.Abs(left.Right - left.Left) > 1e-4 || Math.Abs(right.Left - right.Right) > 1e-4) ? PimaxCentreOutward : 0;
        double side = fine ? Place((left.Right - left.Left) / 2 + chosen) : 0, rightSide = fine ? Place((right.Left - right.Right) / 2 + chosen) : 0;
        var up = Place(vertical + (fine ? (left.Down - left.Up + right.Down - right.Up) / 4 : 0));
        return new(Axis(width), Axis(height), Math.Clamp(PimaxPlayUnits.FocusDensity(gazeScale), .5, 2), Math.Clamp(PimaxPlayUnits.PeripheryDensity(peripheryScale), .15, 1), transition,
            width, height, Outside(width) || Outside(height), asymmetric,
            // Pimax's own Quad Views: each stored value is the part of the view left outside the focus on that side.
            Math.Clamp(1 - storedWidth, 0, 1), Math.Clamp(1 - storedHeight, 0, 1), FromEdges: fine,
            SideOffset: side, RightSideOffset: Math.Abs(side - rightSide) > 1e-4 ? rightSide : null, VerticalOffset: up);
    }

    /// <summary>For files written now (Apply, Launch DCS): when Pimax Play saved within the last 2 s and its numbers do not
    /// fit together yet (it saves key by key), waits up to a second for the rest.</summary>
    public static FoveaResolution ResolveSettled(VrProfile profile)
    {
        var resolved = Resolve(profile);
        for (var i = 0; i < 5 && resolved.Pimax is { Mismatch: not null } pimax && (DateTimeOffset.UtcNow - pimax.Modified).Duration() < TimeSpan.FromSeconds(2); i++)
        {
            Thread.Sleep(200); resolved = Resolve(profile);
        }
        return resolved;
    }

    /// <summary>The profile with Pimax Play's converted values when it takes its focus area from Pimax Play.</summary>
    public static FoveaResolution Resolve(VrProfile profile, string? path = null)
    {
        if (!UsesPimaxPlay(profile)) return new(profile, false, null, []);
        if (Read(path) is not { } pimax)
            return new(profile, true, null, ["Pimax Play's Quad View settings were not found or could not be read (" + (path ?? SettingsPath) + "). This profile's own focus values are used."]);
        // Quad View Off, or a level this version has no values for: the profile's own values are used. A known preset
        // is rendered as measured (PimaxPresets), like Custom values.
        if (pimax.Unreadable) return new(profile, true, pimax, Notes(pimax));
        var c = pimax.Converted;
        // Pimax Play's Vertical Offset and Fine's unequal sides take the place of the profile's own offsets. The same place
        // with and without a gaze, like the sizes, so the focus does not jump when the gaze is lost.
        // A preset has one focus size with eye tracking and another without: the profile's Focus movement picks.
        var (width, height) = c.For(profile.Gaze);
        var effective = profile with { FoveaWidth = width, FoveaHeight = height, QuadFocusScale = c.FocusScale, PeripheralScale = c.PeripheralScale, QuadEdgeBlend = c.Transition ? profile.QuadEdgeBlend : 0,
            QuadVerticalOffset = c.VerticalOffset, QuadHorizontalOffset = c.SideOffset, QuadGazeSideOffset = profile.Gaze == GazeMode.Fixed ? 0 : c.SideOffset, QuadRightSideOffset = c.RightSideOffset };
        return new(effective, true, pimax, Notes(pimax));
    }

    /// <summary>For Pimax native Quad Views: Quad View is Off in Pimax, so Pimax renders no focus area.</summary>
    public const string NativeOffWarning = "Quad View is Off in Pimax, so Pimax native Quad Views renders no focus area and DCS gets no Quad Views benefit. Choose a Quad View preset or Custom in Pimax Play or Pimax EVO, then Re-read.";
    /// <summary><see cref="NativeOffWarning"/>, or its cause when Pimax itself turned Quad Views off: a custom field of view.</summary>
    public static string NativeOffText() => PimaxSettings.CustomFieldOfView(HeadsetRefresh.PimaxRuntimeFolder)
        ? "Pimax turns its own Quad Views off while a custom field of view is set, so DCS gets no Quad Views benefit. To have both, set Quad Views to Bundled." : NativeOffWarning;

    /// <summary>"46% × 45% of the view": the focus size bundled Quad Views renders for these values.</summary>
    public static string FocusShort(PimaxConversion c, GazeMode gaze = GazeMode.EyeTracked) => FocusShort(c.For(gaze).Width, c.For(gaze).Height);
    public static string FocusShort(double width, double height) => FormattableString.Invariant($"{PimaxPlayUnits.JsRound(width * 100)}% × {PimaxPlayUnits.JsRound(height * 100)}% of the view");
    /// <summary>The values written are what versions up to 0.8.1 made of these same Fine settings (the sum of the sliders
    /// as the size): the difference is this app's correction (GitHub #85), not a change in Pimax Play.</summary>
    public static bool WrittenAsFineSum(PimaxQuadViewsSettings pimax, AppliedFovea? written)
    {
        static bool Same(double a, double b) => Math.Abs(a - b) < 1e-6;
        var c = pimax.Converted;
        return written is not null && c.FromEdges && Same(written.FoveaWidth, Math.Clamp(1 - c.RequestedWidth, ProviderFloor, ProviderCap)) && Same(written.FoveaHeight, Math.Clamp(1 - c.RequestedHeight, ProviderFloor, ProviderCap))
            && Same(written.QuadFocusScale, c.FocusScale) && Same(written.PeripheralScale, c.PeripheralScale);
    }
    /// <summary>The only difference to the values written is the focus position, which versions up to 0.8.1 did not take from
    /// Pimax Play: this app's change, not one in Pimax Play.</summary>
    public static bool WrittenCentred(PimaxQuadViewsSettings pimax, AppliedFovea? written)
    {
        static bool Same(double a, double b) => Math.Abs(a - b) < 1e-6;
        var c = pimax.Converted;
        return written is { Placed: false, QuadVerticalOffset: 0, QuadHorizontalOffset: 0 } && !pimax.Preset && Place(c) is not null && Same(written.FoveaWidth, c.Width) && Same(written.FoveaHeight, c.Height)
            && Same(written.QuadFocusScale, c.FocusScale) && Same(written.PeripheralScale, c.PeripheralScale);
    }
    private const string PlaceFollowed = "Pimax Play's focus position is now followed";
    /// <summary>Where the focus sits, in percent of the view: "11.5% toward the nose and 3% below the point you look at"; null when centred on it.</summary>
    public static string? Place(PimaxConversion c, GazeMode gaze = GazeMode.EyeTracked)
    {
        static string Percent(double offset) => (Math.Abs(offset) * 50).ToString("0.#", CultureInfo.InvariantCulture) + "%";
        static string Side(double offset) => offset == 0 ? "centered" : Percent(offset) + (offset < 0 ? " toward the nose" : " outward");
        if (c.SideOffset == 0 && c.RightSideOffset is null && c.VerticalOffset == 0) return null;
        var from = gaze == GazeMode.Fixed ? "the middle of the view" : "the point you look at";
        var side = c.RightSideOffset is { } right ? $"{Side(c.SideOffset)} in the left eye and {Side(right)} in the right eye" : c.SideOffset == 0 ? null : Side(c.SideOffset);
        var height = c.VerticalOffset == 0 ? null : Percent(c.VerticalOffset) + (c.VerticalOffset < 0 ? " below " : " above ") + from;
        return side is null ? height : height is null ? c.RightSideOffset is null ? side + " from " + from : side : side + (c.RightSideOffset is null ? " and " : ", ") + height;
    }
    /// <summary>Pimax Play's position puts the point looked at (or the middle of the view) in the fading edge or outside the
    /// focus: the same limits as for a profile's own offsets (<see cref="ProfileValidation"/>). Null when it stays sharp.</summary>
    /// <param name="effective">The profile with Pimax Play's values (<see cref="Resolve"/>).</param>
    public static string? PlaceWarning(VrProfile effective, PimaxQuadViewsSettings pimax)
    {
        if (pimax.Preset) return null;
        var side = Math.Max(Math.Abs(effective.QuadHorizontalOffset), Math.Abs(effective.QuadRightSideOffset ?? 0));
        bool across = side > 0 && side >= VrProfile.QuadSharpHalfWidth(effective) - 1e-9, up = effective.QuadVerticalOffset != 0 && Math.Abs(effective.QuadVerticalOffset) >= VrProfile.QuadSharpHalfHeight(effective) - 1e-9;
        if (!across && !up) return null;
        var change = pimax.Converted.FromEdges ? "set the → Center sliders of opposite sides closer to each other" + (pimax.VerticalOffset != 0 && up ? ", or Vertical Offset closer to 0" : "") : "set Vertical Offset closer to 0";
        return $"Pimax Play moves the focus so far that {(effective.Gaze == GazeMode.Fixed ? "the middle of the view" : "the point you look at")} is no longer in full detail. In Pimax Play, {change}.";
    }
    private const string FineCorrected = "Pimax Play's Fine mode is now read at its real size";

    /// <summary>The profile with the focus versions up to 0.8.1 gave it from Pimax Play's Fine mode, as its own values (Set
    /// here), where the real size is larger: nobody's focus grows unasked. Null in every other case (Quick, a preset, no
    /// Pimax Play, or a real size that is no larger, which it then follows). It follows Pimax Play again when the pilot
    /// chooses From Pimax Play.</summary>
    public static VrProfile? KeepShown(VrProfile profile, string? path = null)
    {
        if (!UsesPimaxPlay(profile) || Read(path) is not { ShownSize: { } size } pimax) return null;
        var c = pimax.Converted;
        return profile with { FoveaSource = FoveaSource.Profile, FoveaWidth = size.Width, FoveaHeight = size.Height, QuadFocusScale = c.FocusScale, PeripheralScale = c.PeripheralScale, QuadEdgeBlend = c.Transition ? profile.QuadEdgeBlend : 0, QuadVerticalOffset = 0, QuadHorizontalOffset = 0 };
    }
    /// <summary>The profile's own focus is the one <see cref="KeepShown(VrProfile, string?)"/> gives for Pimax Play's numbers now.</summary>
    public static bool ShowsKept(VrProfile p) => p.FoveaSource == FoveaSource.Profile && KeepShown(p with { FoveaSource = FoveaSource.PimaxPlay }) is { } kept
        && SameFovea(p with { QuadEdgeBlend = 0 }, AppliedFovea.From(kept with { QuadEdgeBlend = 0 }, null));
    /// <summary><see cref="KeepShown(VrProfile, string?)"/> for the applied profile while it is still the one a version up to 0.8.1 applied; null after that,
    /// and on the monitor, where no version leaves a record of Pimax Play's values (<see cref="ProfileMigrations.AtStart"/> keeps those once).</summary>
    public static VrProfile? KeepShown(VrProfile applied, AppliedFovea? written) => !applied.Desktop && (written is null or { AsShown: true }) ? KeepShown(applied) : null;
    /// <summary>What Launch DCS will do about focus values that differ from those written at Apply.</summary>
    public static string WillUpdate(PimaxQuadViewsSettings pimax, GazeMode gaze = GazeMode.EyeTracked, AppliedFovea? written = null) => pimax.QuadViewsOff ? "Quad View is Off in Pimax: focus will be updated to this profile's own values at launch."
        : pimax.Unreadable ? $"Pimax uses its Quad View {pimax.Short}, which cannot be read: focus will be updated to this profile's own values at launch."
        : pimax.Measured is { } preset ? $"Pimax uses its Quad View preset {preset.Name}: focus will be updated to {FocusShort(pimax.Converted, gaze)} at launch."
        : WrittenAsFineSum(pimax, written) ? $"{FineCorrected}: focus will be updated to {FocusShort(pimax.Converted)} at launch."
        : WrittenCentred(pimax, written) ? $"{PlaceFollowed}: from the next launch the focus sits {Place(pimax.Converted, gaze)}."
        : $"Pimax Play changed: focus will be updated to {pimax.Short} at launch.";
    /// <summary>What Launch DCS did (<see cref="WillUpdate"/>).</summary>
    public static string Updated(PimaxQuadViewsSettings pimax, GazeMode gaze = GazeMode.EyeTracked, AppliedFovea? written = null) => pimax.QuadViewsOff ? "Quad View is Off in Pimax: focus updated to this profile's own values."
        : pimax.Unreadable ? $"Pimax uses its Quad View {pimax.Short}, which cannot be read: focus updated to this profile's own values."
        : pimax.Measured is { } preset ? $"Pimax uses its Quad View preset {preset.Name}: focus updated to {FocusShort(pimax.Converted, gaze)}."
        : WrittenAsFineSum(pimax, written) ? $"{FineCorrected}: focus updated to {FocusShort(pimax.Converted)}."
        : WrittenCentred(pimax, written) ? $"{PlaceFollowed}: the focus now sits {Place(pimax.Converted, gaze)}."
        : $"Pimax Play changed: focus updated to {pimax.Short}.";

    /// <summary>A known preset: what bundled Quad Views renders for it. Otherwise why there are no Pimax values to use,
    /// and what is used instead.</summary>
    public static string PresetNote(PimaxQuadViewsSettings pimax) => pimax.Measured is { } known
        ? FormattableString.Invariant($"Pimax's Quad View preset is {known.Name}. Bundled Quad Views gives it the same focus size: with eye tracking a focus {FocusShort(pimax.Converted)}, with a fixed focus {FocusShort(pimax.Converted, GazeMode.Fixed)}, at {known.FocusDensity}× and the periphery at {known.PeripheralDensity}×.")
        : pimax.QuadViewsOff
        ? "Quad View is Off in Pimax, so there are no Pimax focus values to follow: bundled Quad Views uses this profile's own focus values (Set here)."
        : $"Pimax's Quad View setting is {pimax.PresetName}, which this version of DCS Control has no values for, so bundled Quad Views uses this profile's own focus values (Set here). To follow Pimax, choose a preset or Custom in Pimax's Quad View settings (Pimax Play or Pimax EVO), then Re-read.";

    /// <summary>Share of the pixels of normal stereo rendering that bundled Quad Views renders with these values
    /// (periphery² + focus area × focus density², before DLSS; the overlap counts twice).</summary>
    public static double PixelShare(double width, double height, double focusScale, double peripheralScale) =>
        peripheralScale * peripheralScale + Math.Min(width, ProviderCap) * Math.Min(height, ProviderCap) * focusScale * focusScale;
    /// <summary>Above this share Quad Views saves little over normal stereo rendering.</summary>
    public const double HeavyPixelShare = .6;

    /// <summary>What Pimax asks for where the bundled provider's limits change it, or null when Pimax's focus fits: Quick's
    /// FOV value above the 90 % cap, or the size Fine's sliders leave outside 10 % to 90 %.</summary>
    public static string? CapNote(PimaxQuadViewsSettings pimax)
    {
        var c = pimax.Converted; if (!c.Clamped) return null;
        if (c.FromEdges)
            return $"Pimax Play's sliders leave a focus {FocusShort(c.RequestedWidth, c.RequestedHeight)}. Bundled Quad Views renders 10% to 90% per axis, so it renders {FocusShort(c.Width, c.Height)}.";
        var parts = new List<string>();
        int Shown(double share) => (int)PimaxPlayUnits.JsRound(share * 100);
        if (c.RequestedWidth > ProviderCap) parts.Add(FormattableString.Invariant($"Horizontal FOV is {Shown(c.RequestedWidth)}%"));
        if (c.RequestedHeight > ProviderCap) parts.Add(FormattableString.Invariant($"Vertical FOV is {Shown(c.RequestedHeight)}%"));
        return $"In Pimax Play {string.Join(" and ", parts)}. Bundled Quad Views renders a focus of at most 90% of the view, so it renders 90%.";
    }

    /// <summary>Plain facts about the Pimax values, for the interface, Preview and readiness.</summary>
    public static IReadOnlyList<string> Notes(PimaxQuadViewsSettings pimax)
    {
        if (pimax.Preset) return [Summary(pimax), PresetNote(pimax)];  // also Quad View Off: a plain note
        var c = pimax.Converted; var p = pimax.Play; var notes = new List<string> { Summary(pimax) };
        if (pimax.Mismatch is { } mismatch) notes.Add(mismatch);
        var share = PixelShare(c.Width, c.Height, c.FocusScale, c.PeripheralScale);
        if (share >= HeavyPixelShare)
            notes.Add(FormattableString.Invariant($"With these values bundled Quad Views renders about {Math.Round(share * 100)}% of the pixels of normal stereo rendering, so it saves little. Lower Center Resolution {(c.FromEdges ? "or raise the → Center sliders" : "or the focus size")} in Pimax, or choose Set here."));
        if (CapNote(pimax) is { } cap) notes.Add(cap);
        if (Place(c) is { } place)
            notes.Add($"The focus sits where Pimax Play puts it: {place} (with a fixed focus, the middle of the view).");
        if (p.Fine && pimax.VerticalOffset != 0)
            notes.Add($"Vertical Offset {p.VerticalOffset} from Pimax Play's Quick page also counts in Fine mode, as in Pimax's own Quad Views.");
        if (pimax.FromQuickSliders) notes.Add("Pimax Play has no per-side values saved yet, so the Quick sliders are used.");
        if (!c.Transition) notes.Add("Pimax Play's Transition Mode is Off, so edge blending is 0.");
        var requestedFocus = PimaxPlayUnits.FocusDensity(pimax.GazeResolutionScale);
        if (Math.Abs(requestedFocus - c.FocusScale) > 1e-9)
            notes.Add(FormattableString.Invariant($"Pimax's stored Center Resolution (gaze scale {Number(pimax.GazeResolutionScale)}, a {Number(requestedFocus)}× pixel density) is outside what bundled Quad Views renders (0.5× to 2×), so it is clamped to {Number(c.FocusScale)}×."));
        var requestedPeriphery = PimaxPlayUnits.PeripheryDensity(pimax.PeripheryResolutionScale);
        if (Math.Abs(requestedPeriphery - c.PeripheralScale) > 1e-9)
            notes.Add(FormattableString.Invariant($"Peripheral Resolution {p.PeripheralResolution}% (a {Number(requestedPeriphery)}× pixel density) is below what bundled Quad Views renders, so it is clamped to 0.15× (Peripheral Resolution 16%)."));
        return notes;
    }

    /// <summary>Pimax Play's page in its own words, e.g. "Pimax Play · Quick: Center Resolution 125%, Peripheral Resolution 20%, …".</summary>
    public static string Summary(PimaxQuadViewsSettings pimax) => pimax.QuadViewsOff
        ? "Pimax · Quad View is Off."
        : pimax.Preset
        ? pimax.Measured is { } known
            ? FormattableString.Invariant($"Pimax · Quad View preset {known.Name}: focus {FocusShort(pimax.Converted)} with eye tracking, {FocusShort(pimax.Converted, GazeMode.Fixed)} fixed, center {known.FocusDensity}×, periphery {known.PeripheralDensity}×.")
            : $"Pimax · Quad View {pimax.PresetName} (no values to read)."
        : $"Pimax Play · {pimax.Play.Mode}: {string.Join(", ", pimax.Play.Controls.Select(x => x.Label + " " + x.Value))}.";

    /// <summary>Message when Pimax Play's values now differ from those written at Apply; null when unchanged or not used.</summary>
    /// <param name="applied">The applied profile.json: the user's own draft (or, for profiles applied by earlier
    /// versions, the converted values themselves).</param>
    /// <param name="written">The converted values written at Apply (pimax-fovea.json next to profile.json); when absent the
    /// focus values of <paramref name="applied"/> are the written ones.</param>
    public static string? ChangedSinceApply(VrProfile applied, AppliedFovea? written = null, string? path = null)
    {
        var resolved = Resolve(applied, path);
        if (resolved.Pimax is null) return null;
        if (SameFovea(resolved.Profile, written ?? AppliedFovea.From(applied, null))) return null;
        return resolved.Pimax.QuadViewsOff
            ? "Quad View is now Off in Pimax. Launch DCS updates the focus area to this profile's own values."
            : resolved.Pimax.Unreadable
            ? $"Pimax now uses its Quad View {resolved.Pimax.Short}, which cannot be read. Launch DCS updates the focus area to this profile's own values."
            : resolved.Pimax.Measured is { } preset
            ? $"Pimax uses its Quad View preset {preset.Name}. Launch DCS updates the focus area to it ({FocusShort(resolved.Pimax.Converted, applied.Gaze)})."
            : WrittenAsFineSum(resolved.Pimax, written) ? $"{FineCorrected}. Launch DCS updates the focus area to it ({FocusShort(resolved.Pimax.Converted)})."
            : WrittenCentred(resolved.Pimax, written) ? $"{PlaceFollowed}. Launch DCS moves the focus area: {Place(resolved.Pimax.Converted, applied.Gaze)}."
            : $"Pimax Play's Quad View settings changed since Apply (Pimax Play now: {resolved.Pimax.Short}). Launch DCS updates the focus area to these values.";
    }

    /// <summary>The focus values of <paramref name="now"/> are those written at Apply (within float noise).</summary>
    public static bool SameFovea(VrProfile now, AppliedFovea written)
    {
        static bool Same(double a, double b) => Math.Abs(a - b) < 1e-6;
        return Same(now.FoveaWidth, written.FoveaWidth) && Same(now.FoveaHeight, written.FoveaHeight) && Same(now.QuadFocusScale, written.QuadFocusScale)
            && Same(now.PeripheralScale, written.PeripheralScale) && Same(now.QuadEdgeBlend, written.QuadEdgeBlend) && Same(now.QuadVerticalOffset, written.QuadVerticalOffset) && Same(now.QuadHorizontalOffset, written.QuadHorizontalOffset)
            && Same(now.QuadGazeSideOffset, written.QuadGazeSideOffset) && Same(now.QuadRightSideOffset ?? 9, written.QuadRightSideOffset ?? 9);
    }

    /// <summary>Reads pimax-fovea.json saved next to an applied profile.json; null when absent or unreadable.</summary>
    public static AppliedFovea? ReadApplied(string profileJsonPath)
    {
        try
        {
            var path = System.IO.Path.Combine(System.IO.Path.GetDirectoryName(profileJsonPath)!, AppliedFovea.FileName);
            return File.Exists(path) ? JsonData.Deserialize<AppliedFovea>(File.ReadAllText(path)) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidDataException or ArgumentException) { return null; }
    }

    /// <summary>The per-eye resolution the headset runtime recommended in DCS's last session (dcs.log, stereo views
    /// "View [0]: Recommended Width=5424 Height=5356"; the 4-view Quad Views block before it is skipped). Null when unknown.
    /// DCS writes these lines while the session starts, so only the first <see cref="EyeResolutionHead"/> bytes are read
    /// (shared, so a running DCS keeps writing), and the answer is cached by the file's length and time.</summary>
    public static (int Width, int Height)? ReadEyeResolution(string? dcsLog)
    {
        try
        {
            if (dcsLog is null) return null;
            var info = new FileInfo(dcsLog);
            if (!info.Exists) return null;
            var key = (info.FullName.ToUpperInvariant(), info.Length, info.LastWriteTimeUtc);
            lock (EyeCacheLock) if (_eyeCache is { } hit && hit.Key == key) return hit.Value;
            var value = ParseEyeResolution(SharedFile.ReadHead(dcsLog, EyeResolutionHead));
            lock (EyeCacheLock) _eyeCache = (key, value);
            return value;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }
    public const int EyeResolutionHead = 256 * 1024;
    private static readonly Lock EyeCacheLock = new();
    private static ((string Path, long Length, DateTime Written) Key, (int Width, int Height)? Value)? _eyeCache;

    /// <summary>The last stereo view block (views 0 and 1 only) in dcs.log text; a cut-off last line never matches.</summary>
    public static (int Width, int Height)? ParseEyeResolution(string text)
    {
        var views = new List<(int View, int Width, int Height)>();
        (int, int)? found = null;
        void Close() { if (views.Count == 2 && views[0].View == 0 && views[1].View == 1) found = (views[0].Width, views[0].Height); views.Clear(); }
        foreach (var line in text.Split('\n'))
        {
            var match = ViewLine.Match(line);
            if (!match.Success || !int.TryParse(match.Groups[1].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var view)
                || !int.TryParse(match.Groups[2].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var width)
                || !int.TryParse(match.Groups[3].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var height)) { if (views.Count > 0) Close(); continue; }
            if (view == 0 && views.Count > 0) Close();
            views.Add((view, width, height));
        }
        Close();
        return found;
    }
    private static readonly Regex ViewLine = new(@"OpenXR:\s+View \[(\d)\]: Recommended Width=(\d+) Height=(\d+)", RegexOptions.CultureInvariant);

    private static string Number(double value) => value.ToString("0.####", CultureInfo.InvariantCulture);
}
