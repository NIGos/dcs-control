using System.Text.Json;

namespace DcsVr.Core;

/// <summary>What VectorXR's settings turn on for one game (<see cref="VectorXr.ReadSettings"/>).</summary>
/// <param name="Readable">The file was found and its layout recognised; false: <paramref name="Problem"/> says why.</param>
/// <param name="Pivot">Its head rotation (Pivot) runs for the game.</param>
/// <param name="OtherModules">Its other modules that run for the game, by the name its app shows (Frame Generation,
/// Quadviews, Depth, Turbo): each would stack on a DCS Control VR profile's own.</param>
public sealed record VectorXrSettings(string? Path, bool Readable, bool Pivot, IReadOnlyList<string> OtherModules, string? Problem = null)
{
    public static VectorXrSettings Unreadable(string? path, string problem) => new(path, false, false, [], problem);
}

/// <summary>VectorXR (DienerTech), an implicit OpenXR layer with head rotation (Pivot), frame generation, Quadviews,
/// Depth and Turbo. Turned off for DCS started with a VR profile (its modules would stack on the profile's own), unless
/// the profile keeps its head rotation (<see cref="VrProfile.KeepVectorXrHeadRotation"/>): then it is loaded explicitly
/// below Quad Views (DeploymentPlanner, <see cref="InsertAt"/>), only Pivot may be on for DCS in VectorXR's own app, and
/// <see cref="Checks"/> reads its settings file (never writes it) to say so.</summary>
public static class VectorXr
{
    public const string LayerName = "XR_APILAYER_DIENERTECH_VECTORXR";
    public const string DisableVariable = "DISABLE_XR_APILAYER_DIENERTECH_VECTORXR";
    /// <summary>VectorXR's own override of its settings file; DCS started by DCS Control inherits the app's value.</summary>
    public const string ConfigVariable = "VECTORXR_CONFIG_PATH";

    public static bool Is(LayerFact layer) => string.Equals(layer.Name, LayerName, StringComparison.OrdinalIgnoreCase);

    /// <summary>Where the explicit copy goes in the profile's chain (first = nearest DCS): below Quad Views and the other
    /// add-ons, above OFXR when frame generation loads it, else above the eye-tracker bridge, else last.</summary>
    public static int InsertAt(IReadOnlyList<string> layerNames)
    {
        for (var i = 0; i < layerNames.Count; i++)
            if (layerNames[i].Equals("XR_APILAYER_XRFrameBridge_diagnostic", StringComparison.OrdinalIgnoreCase)) return i;
        for (var i = 0; i < layerNames.Count; i++)
            if (GazeBridge.IsGazeLayerName(layerNames[i])) return i;
        return layerNames.Count;
    }
    public static bool Installed(InventorySnapshot inventory) => inventory.Layers.Any(l => l.Enabled && Is(l));

    /// <summary>The settings file VectorXR reads: <see cref="ConfigVariable"/> when set, else
    /// %LOCALAPPDATA%\VectorXR\config\settings.json. Replaceable so tests never read the build machine's.</summary>
    public static Func<string?> ConfigPathProvider { get; set; } = DefaultConfigPath;

    public static string? DefaultConfigPath()
    {
        var own = Environment.GetEnvironmentVariable(ConfigVariable);
        if (!string.IsNullOrWhiteSpace(own)) return own.Trim().Trim('"');
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return string.IsNullOrEmpty(local) ? null : System.IO.Path.Combine(local, "VectorXR", "config", "settings.json");
    }

    /// <summary>Reads VectorXR's settings for <paramref name="exe"/> (a file name such as DCS.exe, or a full path). Read
    /// only; any problem gives an unreadable result, never an exception.</summary>
    public static VectorXrSettings ReadSettings(string? path, string exe)
    {
        if (string.IsNullOrWhiteSpace(path)) return VectorXrSettings.Unreadable(path, "no settings file location");
        try
        {
            if (!File.Exists(path)) return VectorXrSettings.Unreadable(path, "the settings file is missing");
            // Shared read: VectorXR's app may be writing it.
            using var stream = SharedFile.Open(path);
            using var reader = new StreamReader(stream);
            return ParseSettings(reader.ReadToEnd(), path, exe);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException or InvalidOperationException)
        { return VectorXrSettings.Unreadable(path, "the settings file cannot be read"); }
    }

    /// <summary>The modules VectorXR runs for <paramref name="exe"/>, following how its layer resolves them (0.21,
    /// settings "version": 3; another version is read too when the parts used here are where they were): the
    /// game is the first entry of "applications" whose match.exe has the same file name (any case); a module runs when
    /// its "enabled" is true, or when one of its "profiles" that is not disabled lists that application's id in
    /// "applicationIds". For Pivot, a module-wide "enabled" is its default profile, which applies to every game.</summary>
    public static VectorXrSettings ParseSettings(string json, string? path, string exe)
    {
        JsonDocument document;
        try { document = JsonDocument.Parse(json, new JsonDocumentOptions { AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip }); }
        catch (JsonException) { return VectorXrSettings.Unreadable(path, "the settings file is not valid JSON"); }
        using (document)
        {
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("modules", out var modules) || modules.ValueKind != JsonValueKind.Object)
                return VectorXrSettings.Unreadable(path, "the settings file has an unknown layout");
            var exeName = FileName(exe);
            string? appId = null;
            if (root.TryGetProperty("applications", out var apps) && apps.ValueKind == JsonValueKind.Array)
                foreach (var app in apps.EnumerateArray())
                    if (app.ValueKind == JsonValueKind.Object && app.TryGetProperty("match", out var match) && match.ValueKind == JsonValueKind.Object
                        && Text(match, "exe") is { } matched && string.Equals(FileName(matched), exeName, StringComparison.OrdinalIgnoreCase))
                    { appId = Text(app, "id"); break; }
            bool Runs(string key) => modules.TryGetProperty(key, out var module) && module.ValueKind == JsonValueKind.Object
                && (Flag(module, "enabled") == true || ProfileFor(module, appId));
            var others = OtherModuleKeys.Where(m => Runs(m.Key)).Select(m => m.Title).ToArray();
            return new(path, true, Runs("pivotxr"), others);
        }
    }

    private const string QuadviewsTitle = "Quadviews";
    /// <summary>VectorXR's modules besides Pivot that stack on a DCS Control VR profile, by settings key, with the name its
    /// app shows. Mirror (a desktop window) is not one of them.</summary>
    private static readonly (string Key, string Title)[] OtherModuleKeys =
        [("framegen", "Frame Generation"), ("quadviews", QuadviewsTitle), ("depthxr", "Depth"), ("turbo", "Turbo")];

    /// <summary>VectorXR gives DCS its quad views (GitHub #82): the profile keeps VectorXR with Quad Views off, and its
    /// Quadviews module is on for DCS in its own app. DCS's quad views option is then on, and a Quad-Views-Foveated of the
    /// pilot's is off, so only one provider runs. Not with DLSS 5 or Foveated Super Resolution, which need stereo there.</summary>
    public static bool RunsQuadViews(VrProfile profile, InventorySnapshot inventory)
    {
        profile = profile.ForLaunch();
        return profile.KeepsVectorXr && profile.QuadViews == QuadProvider.None && !profile.UsesCheeky && Installed(inventory)
            && HandTrackingLayer.PlanFor(inventory, LayerName).Load is not null
            && PilotSettings.Read("vectorxr", () => ReadSettings(ConfigPathProvider(), inventory.DcsExecutable ?? "DCS.exe")).OtherModules.Contains(QuadviewsTitle);
    }

    /// <summary>Home offers Keep VectorXR head rotation: VectorXR is on in Windows and turns the view in DCS by its own
    /// settings (Pivot), but this VR profile turns it off. Also when its settings are there and cannot be understood, as a
    /// newer version's may be. Not for a version that cannot be moved below Quad Views, which Checks explains, nor with Pimax Quad Views, where it does not work, nor beside
    /// XRNeckSafer, whose turn would add to it.</summary>
    public static bool OffersHeadRotation(VrProfile profile, InventorySnapshot inventory)
    {
        if (profile.Desktop || profile.KeepsVectorXr || profile.QuadViews == QuadProvider.PimaxNative || !Installed(inventory) || NeckSaferOn(profile, inventory) || HandTrackingLayer.PlanFor(inventory, LayerName).Load is null) return false;
        var path = ConfigPathProvider(); var settings = ReadSettings(path, inventory.DcsExecutable ?? "DCS.exe");
        return settings.Readable ? settings.Pivot : File.Exists(path);
    }

    /// <summary>The Checks entries about VectorXR for <paramref name="profile"/> (VR profiles only).</summary>
    public static IEnumerable<ReadinessCheck> Checks(VrProfile profile, InventorySnapshot inventory)
    {
        if (profile.Desktop) yield break;
        var installed = Installed(inventory);
        // A registration on in Windows without its disable variable cannot be turned off for DCS alone: it loads where
        // Windows puts it, above Quad Views, whatever Launch DCS sets (REVIEW_R5 #15; VectorXR 0.21 has the variable).
        var stuck = installed && HandTrackingLayer.PlanFor(inventory, LayerName).Load is null;
        if (!profile.KeepsVectorXr)
        {
            if (stuck)
                yield return new("vectorxr", CheckState.Manual, "VectorXR", "Installed, but this version can't be turned off for DCS alone, so it still loads in DCS on top of these settings. Update VectorXR, or turn it off in Windows while you fly.");
            else if (installed)
                yield return new("vectorxr", CheckState.Pass, "VectorXR", "Installed. Launch DCS turns it off for DCS only. To use its head rotation, turn on Keep VectorXR head rotation. DCS started from Steam or a shortcut still loads it.");
            yield break;
        }
        if (!installed)
        {
            yield return new("vectorxr", CheckState.Manual, "VectorXR", "Keep VectorXR head rotation is on, but VectorXR is not installed or is turned off in Windows.");
            yield break;
        }
        var settings = ReadSettings(ConfigPathProvider(), inventory.DcsExecutable ?? "DCS.exe");
        if (stuck)
            yield return new("vectorxr", CheckState.Manual, "VectorXR", "This version of VectorXR can't be moved below Quad Views for DCS, so it loads above it and DCS may lose quad views. Update VectorXR, or turn off Keep VectorXR head rotation.");
        else if (!settings.Readable)
            yield return new("vectorxr", CheckState.Manual, "VectorXR", $"VectorXR stays on in DCS for its head rotation. Its settings could not be read ({settings.Problem}). In VectorXR, check that only Pivot is on for DCS.");
        else if (!settings.Pivot)
            yield return new("vectorxr", CheckState.Manual, "VectorXR", "VectorXR stays on in DCS, but Pivot is off for DCS in its settings, so your view turns as usual. Turn on Pivot for DCS in VectorXR.");
        else
            yield return new("vectorxr", CheckState.Pass, "VectorXR", "VectorXR stays on in DCS for its head rotation (Pivot)." + (settings.OtherModules.Count == 0 ? " Its other modules are off for DCS." : ""));
        var quads = RunsQuadViews(profile, inventory);
        if (quads)
        {
            settings = settings with { OtherModules = [.. settings.OtherModules.Where(m => m != QuadviewsTitle)] };
            yield return profile.FrameGen == FrameGeneration.Off
                ? new("vectorxr-quad", CheckState.Pass, "VectorXR Quadviews", "Quad Views is off here, so VectorXR's Quadviews does that job in DCS.")
                : new("vectorxr-quad", CheckState.Manual, "VectorXR Quadviews", "Quad Views is off here, so VectorXR's Quadviews does that job in DCS, with frame generation on top. If the picture is wrong, choose Bundled Quad Views and turn off Quadviews in VectorXR.");
        }
        if (settings.OtherModules.Count > 0)
            yield return new("vectorxr-modules", CheckState.Warning, "VectorXR modules", $"VectorXR has {Join(settings.OtherModules)} on for DCS. {(settings.OtherModules.Count == 1 ? "It would" : "They would")} stack on this profile's own. In VectorXR, turn {(settings.OtherModules.Count == 1 ? "it" : "them")} off for DCS{(quads ? "" : " and keep only Pivot")}.");
        if (profile.QuadViews == QuadProvider.PimaxNative)
            yield return new("vectorxr-pimax-quad", CheckState.Warning, "VectorXR head rotation", "VectorXR head rotation does not work with Pimax Quad Views. Choose Bundled Quad Views under Quad Views, or turn off Keep VectorXR head rotation.");
        if (NeckSaferOn(profile, inventory))
            yield return new("vectorxr-necksafer", CheckState.Warning, "Head rotation", "XRNeckSafer is on too. Both turn your view and the turns add up: turn one of them off.");
    }

    /// <summary>XRNeckSafer turns the view in DCS too: on in Windows and not off for DCS.</summary>
    private static bool NeckSaferOn(VrProfile profile, InventorySnapshot inventory)
    {
        var offForDcs = OtherLayers.OffForDcs(profile, inventory.Layers);
        return inventory.Layers.Any(l => l.Enabled && l.LibraryExists && OtherLayers.Classify(l) == OtherLayerKind.NeckSafer && !(l.Name is { } n && offForDcs.Contains(n)));
    }

    private static string Join(IReadOnlyList<string> names) => names.Count == 1 ? names[0] : string.Join(", ", names.Take(names.Count - 1)) + " and " + names[^1];

    private static bool ProfileFor(JsonElement module, string? appId)
    {
        if (appId is null || !module.TryGetProperty("profiles", out var profiles) || profiles.ValueKind != JsonValueKind.Array) return false;
        foreach (var profile in profiles.EnumerateArray())
        {
            // A profile is on unless it says "enabled": false (VectorXR's default is true).
            if (profile.ValueKind != JsonValueKind.Object || Flag(profile, "enabled") == false) continue;
            if (profile.TryGetProperty("applicationIds", out var ids) && ids.ValueKind == JsonValueKind.Array
                && ids.EnumerateArray().Any(id => id.ValueKind == JsonValueKind.String && string.Equals(id.GetString(), appId, StringComparison.Ordinal)))
                return true;
        }
        return false;
    }

    private static bool? Flag(JsonElement e, string name) =>
        e.TryGetProperty(name, out var v) ? v.ValueKind switch { JsonValueKind.True => true, JsonValueKind.False => false, _ => null } : null;
    private static string? Text(JsonElement e, string name) => e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
    private static string FileName(string exe) => exe.Replace('/', '\\') is var s && s.LastIndexOf('\\') is var i and >= 0 ? s[(i + 1)..] : exe;
}
