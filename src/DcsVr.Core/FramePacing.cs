using System.Globalization;

namespace DcsVr.Core;

public sealed record CadencePlan(double? RefreshHz, double? RequiredRenderedFps, double? DcsCap, double? ConfiguredOutputCeiling,
    string CapDescription, bool FrameGeneration, string Note);

public static class FramePacing
{
    // DCS's installed optionsDb.lua exposes graphics.maxFPS as 30..300.
    // OFXR (the djules75 fork, 0.2.9.1) paces at run time but has no FPS limiter INI key.
    public static double? RequestedCap(VrProfile profile) => EffectiveLimit(profile) switch
    {
        FpsLimitMode.Preserve => null,
        FpsLimitMode.RuntimeHeadroom => 300,
        // The refresh rate is not known now: no limit is written and DCS keeps the pilot's own. A remembered rate or the
        // profile's number could be below the headset's and hold DCS under it for the whole flight.
        FpsLimitMode.MatchRefresh when profile.RefreshUnknown => null,
        // Never below DCS's own minimum (30): 3× at 72 or 75 Hz would ask for 24-25 FPS.
        FpsLimitMode.MatchRefresh => Math.Max(30, profile.HeadsetRefreshHz / WrittenCapDivider(profile)),
        FpsLimitMode.Custom => profile.RenderedFpsCap,
        _ => throw new InvalidDataException("Unknown FPS limit mode.")
    };

    /// <summary>The frame limit that is written. Frame generation only when needed works only when DCS may render the
    /// full refresh rate, so with it Keep becomes Match refresh; an explicit Custom or 300 FPS limit stays as chosen.</summary>
    public static FpsLimitMode EffectiveLimit(VrProfile profile) =>
        profile.FpsLimit == FpsLimitMode.Preserve && (profile.UsesAdaptiveCadence || profile.StartsNative) ? FpsLimitMode.MatchRefresh : profile.FpsLimit;

    public static CadencePlan Describe(VrProfile profile, InventorySnapshot? inventory = null)
    {
        var fg = profile.FrameGen != FrameGeneration.Off;
        var cap = RequestedCap(profile);
        if (cap is null && inventory?.DcsSettings.TryGetValue("graphics.maxFPS", out var raw) == true)
            cap = PositiveNumber(raw);
        var label = EffectiveLimit(profile) switch
        {
            FpsLimitMode.Preserve => cap is null ? "Keeps DCS's own limit (none set)" : "Keeps DCS's own limit",
            FpsLimitMode.RuntimeHeadroom => "Very high (300 FPS); the headset still sets the pace",
            FpsLimitMode.MatchRefresh when profile.RefreshUnknown => "The headset's refresh rate is not known now: no limit is set and DCS keeps your own" + (cap is null ? " (none set)" : ""),
            FpsLimitMode.MatchRefresh => profile.StartsNative ? (profile.FpsLimit == FpsLimitMode.Preserve ? "Set to the refresh rate for Native (instead of keeping DCS's own limit)" : "The full refresh rate; no generated frames until you switch")
                : WrittenCapDivider(profile) == 1 && fg && !profile.UsesAdaptiveCadence ? "The full refresh rate, so the frame generation key can switch to Native; the headset still sets the pace"
                : profile.UsesAdaptiveCadence ? (profile.FpsLimit == FpsLimitMode.Preserve ? "Set to the refresh rate for Only when needed (instead of keeping DCS's own limit)" : "The full refresh rate; generated frames only while DCS falls behind") : fg ? (profile.FrameGenFactor == VrProfile.FrameGenAuto ? "Half the refresh rate; a second generated frame while DCS falls behind" : Multiplier(profile) == 3 ? "A third of the refresh rate, for two generated frames" : "Half the refresh rate, for one generated frame") : "The full refresh rate; frame generation is off",
            _ => "Custom limit"
        };
        // The output ceiling stays cap × Multiplier: with frame generation only when needed, a lower cap still gets
        // generated frames (DCS is then always "behind").
        if (profile.RefreshUnknown)
            return new(null, null, cap, null, label, fg, "The refresh rate is read while the headset is on. To use one now, turn off Read the refresh rate and enter it.");
        return new(profile.HeadsetRefreshHz, profile.HeadsetRefreshHz / CapDivider(profile), cap,
            cap is null ? null : Math.Min(profile.HeadsetRefreshHz, cap.Value * Multiplier(profile)), label, fg,
            "Calculated, not measured: CPU or GPU load and other frame limits can lower it." + (HeadsetRefresh.ReadFor(profile) is { } read ? " Refresh rate read from " + read.Source + "." : " The refresh rate is the one set in DCS Control, not read from the headset."));
    }

    /// <summary>Displayed frames per rendered frame for the profile's frame generation. Auto targets 2 (half the
    /// refresh rate); OFXR drops to 3 only while DCS cannot hold that.</summary>
    public static int Multiplier(VrProfile profile) => profile.FrameGen == FrameGeneration.Off || profile.StartsNative ? 1 : profile.FrameGenFactor == 3 ? 3 : 2;

    /// <summary>The refresh rate divided by this is the frame rate DCS should render: 1 with frame generation only when
    /// needed (<see cref="VrProfile.UsesAdaptiveCadence"/>: DCS renders at the full refresh rate), otherwise
    /// <see cref="Multiplier"/>.</summary>
    /// Native (<see cref="VrProfile.StartsNative"/>) renders at the full refresh rate too.
    public static int CapDivider(VrProfile profile) => profile.UsesAdaptiveCadence || profile.StartsNative ? 1 : Multiplier(profile);

    /// <summary>The divider Match refresh writes: <see cref="CapDivider"/>, or 1 while the frame generation key is bound
    /// (GitHub #68), so Native from the key is not held at half the refresh rate (DCS reads its limit only at start). OFXR
    /// still paces DCS at half or a third of the refresh rate while it generates.</summary>
    public static int WrittenCapDivider(VrProfile profile) => profile.UsesFrameGenModeKey ? 1 : CapDivider(profile);

    public static double? PositiveNumber(string? raw) => double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out var n) && double.IsFinite(n) && n > 0 ? n : null;

    public static IReadOnlyList<ReadinessCheck> Checks(VrProfile profile, InventorySnapshot inventory)
    {
        var plan = Describe(profile, inventory);
        var checks = new List<ReadinessCheck>
        {
            new("fps-cap", plan.DcsCap is null ? CheckState.Manual : CheckState.Pass, "DCS frame limit", plan.CapDescription + (plan.DcsCap is null ? "." : string.Create(CultureInfo.InvariantCulture, $": {plan.DcsCap:0.###} FPS.")) + " Your original value is backed up and comes back with Back to stock DCS."),
            profile.RefreshUnknown ? new("refresh-rate", CheckState.Manual, "Refresh rate", "Not known now. " + plan.Note) :
            new("refresh-rate", HeadsetRefresh.ReadFor(profile) is null ? CheckState.Manual : CheckState.Pass, "Refresh rate", (HeadsetRefresh.ReadFor(profile) is { } read ? string.Create(CultureInfo.InvariantCulture, $"{read.Source}: {profile.HeadsetRefreshHz:0.###} Hz.") : string.Create(CultureInfo.InvariantCulture, $"Make sure the headset runs at {profile.HeadsetRefreshHz:0.###} Hz ") + RefreshSoftware(profile) + ".") + string.Create(CultureInfo.InvariantCulture, $" DCS needs to render {plan.RequiredRenderedFps:0.###} FPS") + (plan.FrameGeneration ? (profile.StartsNative ? "; Native generates no frames until you switch to Auto or 2×." : profile.UsesAdaptiveCadence ? "; frames are generated only while it falls behind (2×, 3× when needed)." : profile.FrameGenFactor == VrProfile.FrameGenAuto ? ", plus one generated frame per rendered frame (two while DCS falls behind)." : Multiplier(profile) == 3 ? ", plus two generated frames per rendered frame (3×)." : ", plus one generated frame per rendered frame (2×).") : "; frame generation is off.") + " " + plan.Note)
        };
        // With frame generation only when needed, a lower limit still reaches the refresh rate (frames are then always
        // generated), so the check says what it costs instead of "too low".
        if (!profile.RefreshUnknown && plan.DcsCap is { } keyCap && keyCap + .01 < profile.HeadsetRefreshHz && profile.UsesFrameGenModeKey && !profile.UsesAdaptiveCadence && !profile.StartsNative)
            checks.Add(new("fg-key-cap", CheckState.Warning, "Frame limit below the refresh rate", string.Create(CultureInfo.InvariantCulture, $"Native from the frame generation key runs at most at {keyCap:0.###} FPS, DCS's frame limit. For Native at {profile.HeadsetRefreshHz:0.###} Hz, set Frame limit to Match refresh.")));
        if (plan.DcsCap is { } capped && capped + .01 < plan.RequiredRenderedFps && profile.UsesAdaptiveCadence)
            checks.Add(new("adaptive-cadence-cap", CheckState.Warning, "Frame limit below the refresh rate", string.Create(CultureInfo.InvariantCulture, $"Only when needed needs a frame limit equal to the refresh rate, {profile.HeadsetRefreshHz:0.###} FPS. At {capped:0.###} FPS frames are always generated. Set Frame limit to Match refresh.")));
        else if (plan.DcsCap is { } cap && cap + .01 < plan.RequiredRenderedFps)
            checks.Add(new("fps-under-target", CheckState.Warning, "Frame limit too low", string.Create(CultureInfo.InvariantCulture, $"A limit of {cap:0.###} FPS is below what DCS needs to render for {profile.HeadsetRefreshHz:0.###} Hz: at most {plan.ConfiguredOutputCeiling:0.###} frames per second reach the headset. Raise the limit or lower the refresh rate.")));
        // Not a comparison with the headset (its rate is not known): a limit below the rate in the profile is worth a look.
        if (profile.RefreshUnknown && plan.DcsCap is { } own && own + .01 < profile.HeadsetRefreshHz / CapDivider(profile) && EffectiveLimit(profile) == FpsLimitMode.MatchRefresh)
            checks.Add(new("fps-under-target", CheckState.Warning, "Frame limit may be too low", string.Create(CultureInfo.InvariantCulture, $"DCS keeps your own limit of {own:0.###} FPS while the headset's refresh rate is not known. At {profile.HeadsetRefreshHz:0.###} Hz DCS needs to render {profile.HeadsetRefreshHz / CapDivider(profile):0.###} FPS.")));
        if (inventory.AutoexecPath is not null)
            checks.Add(new("autoexec-pacing", inventory.AutoexecMaxFps is not null || inventory.AutoexecPacingUnknown ? CheckState.Warning : CheckState.Pass, "autoexec.cfg frame limit", inventory.AutoexecMaxFps is { } value
                ? "DCS's autoexec.cfg sets max_fps = " + value + ", a second frame limit that can hold DCS back. DCS Control leaves this file as it is: check that line yourself."
                : inventory.AutoexecPacingUnknown ? "DCS's autoexec.cfg has commands DCS Control does not know. Check that none of them limits the frame rate."
                : "DCS's autoexec.cfg sets no frame limit (max_fps). DCS Control leaves this file as it is."));
        var sync = inventory.DcsSettings.GetValueOrDefault("graphics.sync");
        checks.Add(new("dcs-vsync", !profile.DisableDcsVSync && sync == "true" ? CheckState.Warning : CheckState.Pass, "DCS desktop VSync",
            profile.DisableDcsVSync ? "Desktop VSync is turned off at launch; your original value is backed up. The headset keeps its own sync."
            : "Left as it is: " + (sync == "true" ? "on" : sync == "false" ? "off" : "not found") + ". VSync of the DCS window on the monitor can hold back the frame rate. Turn off VSync under Frame generation changes that."));
        // Other limiters cannot be read or verified here, so they are always a check the user does (an old profile's
        // self-reported values are dropped when it loads). Runtime motion smoothing too, except Pimax Play's Smart
        // Smoothing on the Pimax route, which is read from its settings (GitHub #37: the reminder read like a finding).
        checks.Add(new("external-limiters", CheckState.Manual, "NVIDIA / RTSS / other FPS limits",
            "A second frame limit holds frame generation back. Check Max Frame Rate and Background Application Max Frame Rate in the NVIDIA settings, globally and for DCS, and RTSS."
            + (inventory.LimiterProcesses.Count == 0 ? " RTSS is not running." : " Running: " + string.Join(", ", inventory.LimiterProcesses) + ". Check its frame limit.")));
        if (plan.FrameGeneration)
        {
            const string why = ": two kinds of generated frames on top of each other add latency and stutter. DCS Control does not change this setting.";
            var smart = profile.Runtime == RuntimeKind.Pimax ? PimaxSmartSmoothing(HeadsetRefresh.PimaxRuntimeFolder) : null;
            checks.Add(smart switch
            {
                false => new("runtime-reprojection", CheckState.Pass, "Runtime motion smoothing / Smart Smoothing",
                    "According to Pimax's settings file, Smart Smoothing is off in Pimax Play. Keep it off with frame generation" + why),
                true => new("runtime-reprojection", CheckState.Warning, "Runtime motion smoothing / Smart Smoothing",
                    "According to Pimax's settings file, Smart Smoothing is on in Pimax Play. Turn it off with frame generation" + why),
                null => new("runtime-reprojection", CheckState.Manual, "Runtime motion smoothing / Smart Smoothing",
                    "With frame generation, " + (profile.OnMetaLink ? "turn off Asynchronous Spacewarp (ASW): in Meta's Oculus Debug Tool, set Asynchronous Spacewarp to Disabled"
                        : profile.OnPicoConnect ? "turn off frame interpolation in PICO Connect, if your version has it"
                        : profile.OnSteamVrHeadset ? "turn off Motion Smoothing in SteamVR's video settings"
                        : profile.Runtime == RuntimeKind.VirtualDesktop
                        ? "turn off Synchronous Spacewarp (SSW) in the Virtual Desktop app"
                        : "turn off Smart Smoothing in Pimax Play (or Motion Smoothing in SteamVR)") + why)
            });
        }
        // Pimax's half refresh rate lock: only said when it is on, with or without frame generation.
        if (profile.Runtime == RuntimeKind.Pimax && !profile.Desktop && PimaxHalfRate(HeadsetRefresh.PimaxRuntimeFolder, PimaxFovea.SettingsPath))
            checks.Add(new("pimax-half-rate", CheckState.Warning, "Half refresh rate lock in Pimax",
                "According to Pimax's settings file, the lock to half the refresh rate is on." + (plan.FrameGeneration ? " It holds back the frames that frame generation adds. Turn it off in Pimax Play or Pimax EVO." : " DCS cannot run faster than half the headset's rate. Turn it off in Pimax Play or Pimax EVO if you did not mean this.")));
        // Pimax's upscaling divides the size it asks DCS for and enlarges the finished image; without DLSS that is the pilot's own choice.
        if (profile.Runtime == RuntimeKind.Pimax && !profile.Desktop && ProfileValidation.DcsUsesDlss(profile, inventory) == true && PimaxSettings.Upscales(HeadsetRefresh.PimaxRuntimeFolder, PimaxFovea.SettingsPath))
            checks.Add(new("pimax-upscaling", CheckState.Warning, "GPU upscaling in Pimax",
                "According to Pimax's settings file, GPU upscaling is on. DCS then renders a smaller picture, and Pimax enlarges it again after DLSS. For a sharper picture, turn it off in Pimax Play or Pimax EVO and set the DLSS quality in DCS."));
        // Center Rendering reaches DCS only through SteamVR; Pimax's own OpenXR runtime leaves it out.
        if (profile.Runtime == RuntimeKind.SboysSteamVr && !profile.SteamVrHeadset && !profile.Desktop && (profile.QuadViews != QuadProvider.None || profile.UsesCheeky) && PimaxSettings.CenterRendering(HeadsetRefresh.PimaxRuntimeFolder, PimaxFovea.SettingsPath))
            checks.Add(new("pimax-center-rendering", CheckState.Warning, "Center Rendering in Pimax",
                "According to Pimax's settings file, Center Rendering is on. With SteamVR, Pimax can add it to DCS on top of " + (profile.QuadViews != QuadProvider.None ? "Quad Views" : "foveated DLSS") + ". Turn it off in Pimax Play or Pimax EVO."));
        // Pimax's own Quad Views returns from xrEndFrame only when the submitted image is written: without the buffer the
        // first generated frame arrives late and a display period is lost (GitHub #23; measured 2026-11-15: buffer on
        // 45 FPS for 73 % of a flight, buffer off 30 FPS with OFXR patch 0078 and down to 22.5 without it).
        if (plan.FrameGeneration && profile.QuadViews == QuadProvider.PimaxNative && !profile.FrameGenDeepPipeline)
            checks.Add(new("native-quad-buffer", CheckState.Warning, "Smoothness buffer with Pimax native Quad Views",
                string.Create(CultureInfo.InvariantCulture, $"With Pimax native Quad Views, frame generation holds a higher frame rate with Smoothness buffer on (under Frame generation). With it off, DCS renders {profile.HeadsetRefreshHz / 3:0.#} FPS or less in scenes where it could hold {profile.HeadsetRefreshHz / 2:0.#}.")));
        return checks;
    }

    /// <summary>Pimax's lock to half the refresh rate is on: dbg_force_framerate_divide_by 2 (1 = off) in the runtime's
    /// profile.json, or, when that has no such key, runtime_dbg_force_framerate_divide_by in Pimax Play's global.json.</summary>
    public static bool PimaxHalfRate(string runtimeFolder, string settingsPath) =>
        PimaxSettings.Number(runtimeFolder, settingsPath, "dbg_force_framerate_divide_by") is >= 2 and < 3;

    /// <summary>Pimax Play's Smart Smoothing switch as its runtime settings hold it: <c>dbg_asw_enable</c> in
    /// profile.json in <paramref name="runtimeFolder"/> (%LOCALAPPDATA%\Pimax\runtime; 1 = on, 0 = off; the Pimax
    /// service logs it as runtime_dbg_asw_enable). Null when the file or the key is missing or unreadable. Read only.</summary>
    public static bool? PimaxSmartSmoothing(string runtimeFolder)
    {
        try
        {
            var path = Path.Combine(runtimeFolder, "profile.json");
            if (!File.Exists(path)) return null;
            using var stream = SharedFile.Open(path);
            using var document = System.Text.Json.JsonDocument.Parse(stream, new() { AllowTrailingCommas = true, CommentHandling = System.Text.Json.JsonCommentHandling.Skip });
            if (document.RootElement.ValueKind != System.Text.Json.JsonValueKind.Object
                || !document.RootElement.TryGetProperty("dbg_asw_enable", out var value)
                || value.ValueKind != System.Text.Json.JsonValueKind.Number || !value.TryGetInt32(out var number)) return null;
            return number switch { 0 => false, 1 => true, _ => null };
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }

    private static string RefreshSoftware(VrProfile profile) =>
        profile.OnMetaLink ? "in Meta Horizon Link" : profile.OnPicoConnect ? "in PICO Connect" : profile.OnSteamVrHeadset ? "in SteamVR" : profile.Runtime == RuntimeKind.VirtualDesktop ? "in the Virtual Desktop app" : "in Pimax Play or SteamVR";

    /// <summary>autoexec.cfg turns on HUD_MFD_after_DLSS: its last assignment outside comments says true.</summary>
    public static bool HudAfterDlss(string text) =>
        AutoexecAssignments(text).Assignments.LastOrDefault(a => a.Name == "HUD_MFD_after_DLSS").Value == "true";

    // Line by line: one plain assignment per line ("max_fps = 90", "options.graphics.HUD_MFD_after_DLSS = true"), with
    // "--" and "--[[ ]]" comments; anything else (a function call, a loop) makes the file's effect unknown. Nothing is ever run.
    public static (string? MaxFps, bool Unknown) ReadAutoexec(string text)
    {
        var (assignments, unknown) = AutoexecAssignments(text);
        var maxFps = assignments.LastOrDefault(a => a.Name == "max_fps").Value;
        return (unknown ? null : maxFps, unknown);
    }

    private static (List<(string Name, string Value)> Assignments, bool Unknown) AutoexecAssignments(string text)
    {
        var assignments = new List<(string Name, string Value)>(); var unknown = false;
        foreach (var raw in StripComments(text).Split('\n'))
        {
            var line = raw.Trim().TrimEnd(';').Trim();
            if (line.Length == 0) continue;
            var m = System.Text.RegularExpressions.Regex.Match(line, @"^(?:[A-Za-z_]\w*\.)*([A-Za-z_]\w*)\s*=\s*(true|false|-?\d+(?:\.\d+)?|""[^""]*""|'[^']*')$");
            if (!m.Success) { unknown = true; continue; }
            assignments.Add((m.Groups[1].Value, m.Groups[2].Value));
        }
        return (assignments, unknown);
    }

    /// <summary>Lua text without its comments: "--" to the end of the line and "--[[ ]]" / "--[==[ ]==]" blocks (line
    /// breaks kept), never inside a quoted string.</summary>
    private static string StripComments(string text)
    {
        var result = new System.Text.StringBuilder(text.Length);
        char quote = '\0';
        for (var i = 0; i < text.Length; i++)
        {
            var c = text[i];
            if (quote != '\0')
            {
                result.Append(c);
                if (c == '\\' && i + 1 < text.Length) result.Append(text[++i]);
                else if (c == quote || c == '\n') quote = '\0';
                continue;
            }
            if (c is '"' or '\'') { quote = c; result.Append(c); continue; }
            if (c != '-' || i + 1 >= text.Length || text[i + 1] != '-') { result.Append(c); continue; }
            var block = System.Text.RegularExpressions.Regex.Match(text[(i + 2)..], @"^\[(=*)\[");
            int stop;
            if (block.Success)
            {
                var close = "]" + block.Groups[1].Value + "]";
                var at = text.IndexOf(close, i + 2 + block.Length, StringComparison.Ordinal);
                stop = at < 0 ? text.Length : at + close.Length;
            }
            else stop = text.IndexOf('\n', i) is var eol && eol >= 0 ? eol : text.Length;
            foreach (var skipped in text.AsSpan(i, stop - i)) if (skipped == '\n') result.Append('\n');
            i = stop - 1;
        }
        return result.ToString();
    }
}
