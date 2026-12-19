namespace DcsVr.Core;

/// <summary>Turbo mode of a Quad-Views-Foveated that is not the bundled one (the pilot's own install, or the Alternative
/// Quad Views provider folder). Turbo waits for the headset on a thread of its own, and frame generation paces those same
/// waits: together, frames stalled for up to seconds (<see cref="VrProfile.UsesQuadTurbo"/>, which keeps it off for the
/// bundled copy). Upstream ships it on, except on SteamVR and Varjo. 0.7.7 started to load the pilot's own install with
/// frame generation (GitHub #65), so its Turbo came with it.</summary>
public static class OwnQuadTurbo
{
    /// <summary>The settings.cfg the pilot edits, read after the one next to the layer's DLL; replaceable for tests.</summary>
    public static Func<string?> UserSettingsProvider { get; set; } = () => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Quad-Views-Foveated", "settings.cfg");

    // The runtime sections upstream's own settings.cfg names: one of these that is not the runtime in use never applies.
    private static readonly string[] RuntimeSections = ["Oculus", "Varjo", "PimaxXR", "Windows Mixed Reality", "SteamVR", "VirtualDesktopXR", "Pimax OpenXR"];

    /// <summary>The pilot's own install would load in this profile's chain with frame generation and its Turbo on: it is
    /// turned off for DCS instead (<see cref="DeploymentPlanner.OwnQuadViewsInChain"/>).</summary>
    public static bool TurnsOwnQuadViewsOff(VrProfile profile, InventorySnapshot inventory)
    {
        profile = profile.ForLaunch();
        return !profile.Desktop && profile.QuadViews == QuadProvider.None && !profile.UsesCheeky && profile.FrameGen != FrameGeneration.Off
            && DeploymentPlanner.OwnQuadViewsInstall(inventory) is { } manifest && IsOn(LayerFolder(manifest, inventory), profile);
    }

    /// <summary>What Checks says about Turbo with frame generation; null when there is nothing to say.</summary>
    public static ReadinessCheck? Check(VrProfile profile, InventorySnapshot inventory)
    {
        profile = profile.ForLaunch();
        const string why = "With frame generation it can make DCS stall for seconds at a time";
        const string fix = "put turbo_mode=0 on the first line of %LOCALAPPDATA%\\Quad-Views-Foveated\\settings.cfg (create the file if it is not there) and remove any other turbo_mode line in it";
        if (TurnsOwnQuadViewsOff(profile, inventory))
            // DCS asks for quad views only with its option on: with it off, nothing the pilot sees changes.
            return new("own-quad-turbo", inventory.DcsSettings.GetValueOrDefault("VR.openxr_quadView") == "false" ? CheckState.Manual : CheckState.Warning, "Your own Quad Views",
                $"Turbo mode is on in your own Quad Views (Quad-Views-Foveated). {why}, so Launch DCS turns your Quad Views off and DCS renders normal stereo. To keep it on, {fix}. Or choose Bundled Quad Views on the Quad Views page.");
        // A folder the pilot picked is used as it is: only said.
        if (!profile.Desktop && profile.QuadViews == QuadProvider.QuadViewsFoveated && profile.FrameGen != FrameGeneration.Off
            && !string.IsNullOrWhiteSpace(profile.QuadViewsLayerDirectory) && IsOn(profile.QuadViewsLayerDirectory, profile))
            return new("own-quad-turbo", CheckState.Warning, "Alternative Quad Views",
                $"Turbo mode is on in your alternative Quad Views provider. {why}. To turn it off, {fix}. Or clear the Alternative Quad Views provider folder to use the bundled one.");
        return null;
    }

    /// <summary>Whether Turbo runs for DCS with the layer in <paramref name="folder"/>: the file next to its DLL, then the
    /// pilot's, the last value that applies wins; on when neither names it (upstream's own default).</summary>
    internal static bool IsOn(string? folder, VrProfile profile)
    {
        var runtime = RuntimeName(profile);
        var on = true;
        foreach (var file in new[] { folder is null ? null : Path.Combine(folder, "settings.cfg"), UserSettingsProvider() })
            if (file is not null && ReadText(file) is { } text) on = Apply(text, runtime, on);
        return on;
    }

    /// <summary>One settings.cfg, read as the layer reads it: sections by a part of the runtime, system, application or EXE
    /// name; a line counts only without spaces before "="; a value that is no number is skipped. The headset's own name is
    /// not known here, so a section that can only be one counts when it turns Turbo on, not when it turns it off.</summary>
    internal static bool Apply(string text, string runtime, bool on)
    {
        bool active = true, headset = false;
        foreach (var line in text.Split('\n').Select(l => l.TrimEnd('\r')))
        {
            if (line.Length == 0 || line[0] == '#' || line.StartsWith("//", StringComparison.Ordinal)) continue;
            if (line[0] == '[' && line[^1] == ']')
            {
                var name = line[1..^1];
                headset = false;
                if (name.StartsWith("app:", StringComparison.Ordinal)) active = "DCS World".Contains(name[4..], StringComparison.Ordinal);
                else if (name.StartsWith("exe:", StringComparison.Ordinal)) active = "DCS.exe".Contains(name[4..], StringComparison.Ordinal);
                else if (runtime.Contains(name, StringComparison.Ordinal)) active = true;
                else active = headset = !RuntimeSections.Contains(name, StringComparer.Ordinal);
                continue;
            }
            if (!active || !line.StartsWith("turbo_mode=", StringComparison.Ordinal) || Number(line["turbo_mode=".Length..]) is not { } value) continue;
            if (value != 0 || !headset) on = value != 0;
        }
        return on;
    }

    // As std::stoi: spaces, a sign, then digits; what follows them is ignored.
    private static int? Number(string value)
    {
        var text = value.TrimStart();
        var end = text.Length > 0 && text[0] is '+' or '-' ? 1 : 0;
        while (end < text.Length && char.IsAsciiDigit(text[end])) end++;
        return int.TryParse(text[..end], System.Globalization.NumberStyles.AllowLeadingSign, System.Globalization.CultureInfo.InvariantCulture, out var number) ? number : null;
    }

    // The name the runtime gives itself, which the sections are compared with.
    private static string RuntimeName(VrProfile profile) =>
        profile.RuntimeManifestPath is { } manifest
            ? OpenXrRuntimeNames.Name(manifest) switch { "SteamVR" => "SteamVR/OpenXR", "Pimax" => "Pimax OpenXR", "Virtual Desktop (VDXR)" => "VirtualDesktopXR", "Meta (Oculus)" => "Oculus", { } name => name, null => "" }
            : profile.Runtime switch { RuntimeKind.SboysSteamVr => "SteamVR/OpenXR", RuntimeKind.VirtualDesktop => "VirtualDesktopXR", _ => "Pimax OpenXR" };

    // The layer reads settings.cfg next to its DLL, which an installer may keep apart from the manifest.
    private static string? LayerFolder(string manifest, InventorySnapshot inventory)
    {
        var dll = inventory.Layers.FirstOrDefault(l => string.Equals(Path.GetFullPath(l.ManifestPath), manifest, StringComparison.OrdinalIgnoreCase))?.LibraryPath;
        return Path.GetDirectoryName(string.IsNullOrWhiteSpace(dll) ? manifest : dll);
    }

    private static string? ReadText(string path)
    {
        try
        {
            return File.Exists(path) ? SharedFile.ReadHead(path, 1024 * 1024) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }
}
