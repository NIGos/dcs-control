using System.Globalization;
using System.Text.Json;

namespace DcsVr.Core;

/// <summary>
/// The Pimax settings outside its Quad View page that change what its runtime gives DCS (docs/INTERFACE.md, "When Pimax's
/// other settings change"). Read only: from profile.json in the runtime's folder, which has the values in force, or from
/// Pimax Play's global.json, where the same keys start with runtime_. Nothing of Pimax is ever written.
/// </summary>
public static class PimaxSettings
{
    /// <summary>A setting's number: the one in force, else the one Pimax Play saved; null when neither has it (Pimax's default).</summary>
    public static double? Number(string runtimeFolder, string settingsPath, string key) =>
        With(Path.Combine(runtimeFolder, "profile.json"), root => Number(root, key)) ?? With(settingsPath, root => Number(root, "runtime_" + key));

    /// <summary>Pimax asks for a smaller image and enlarges it itself (FSR or NIS). Its sharpening alone (algorithm 0) keeps the size.</summary>
    public static bool Upscales(string runtimeFolder, string settingsPath) => Number(runtimeFolder, settingsPath, "gpu_upscaling_algorithm") is > 0;

    /// <summary>Pimax's Center Rendering (NVIDIA variable rate shading). It does nothing in an OpenXR program on Pimax's own
    /// runtime; with SteamVR Pimax's service can add it to the program that runs.</summary>
    public static bool CenterRendering(string runtimeFolder, string settingsPath) => Number(runtimeFolder, settingsPath, "enable_foveated_rendering") is > 0;

    /// <summary>A headset on this PC has a custom field of view (fov_level 9), with which Pimax turns its own Quad Views off.</summary>
    public static bool CustomFieldOfView(string runtimeFolder) =>
        With(Path.Combine(runtimeFolder, "profile.json"), root => Headsets(root).Any(h => Number(h.Value, "fov_level") == 9) ? 1 : (double?)null) is not null;

    /// <summary>One line for the report ZIP: every setting that changes the views' angles or size and is not at its default.
    /// Two eyes with different lens offsets have images of different sizes (GitHub #78). Null without Pimax's file.</summary>
    public static string? Describe(string runtimeFolder)
    {
        var parts = new List<string>();
        var read = With(Path.Combine(runtimeFolder, "profile.json"), root =>
        {
            string N(double value) => value.ToString("0.###", CultureInfo.InvariantCulture);
            void Top(string key, string label, double normal) { if (Number(root, key) is { } v && Math.Abs(v - normal) > 1e-4) parts.Add($"{label} {N(v)}"); }
            foreach (var headset in Headsets(root))
            {
                var own = new List<string>();
                foreach (var (key, label) in new[] { ("lens_horizontal_offset_", "lens offset across"), ("lens_vertical_offset_", "lens offset down") })
                    if ((Number(headset.Value, key + "0") ?? 0, Number(headset.Value, key + "1") ?? 0) is var (left, right) && (left != 0 || right != 0))
                        own.Add($"{label} {N(left * 1000)} mm left eye, {N(right * 1000)} mm right eye");
                foreach (var (key, label) in new[] { ("fov_level", "field of view level"), ("fov_fix_degree_offset", "lens angle"), ("lens_separation_level", "lens separation level") })
                    if (Number(headset.Value, key) is { } v && v != 0) own.Add($"{label} {N(v)}");
                if (own.Count > 0) parts.Add($"{headset.Name}: {string.Join(", ", own)}");
            }
            Top("pixels_per_display_pixel_rate", "render quality", 1); Top("gpu_upscaling_algorithm", "GPU upscaling", 0); Top("enable_foveated_rendering", "Center Rendering", 0);
            return 1;
        });
        return read is null ? null : parts.Count == 0 ? "at their defaults" : string.Join("; ", parts);
    }

    /// <summary>The headsets' own sections: objects with at least one of the settings that are kept per headset.</summary>
    private static IEnumerable<JsonProperty> Headsets(JsonElement root) => root.EnumerateObject().Where(p => p.Value.ValueKind == JsonValueKind.Object && p.Name.StartsWith("Pimax ", StringComparison.Ordinal));
    private static double? Number(JsonElement owner, string key) =>
        owner.TryGetProperty(key, out var value) && value.ValueKind == JsonValueKind.Number && value.TryGetDouble(out var number) && double.IsFinite(number) ? number : null;
    private static double? With(string path, Func<JsonElement, double?> read)
    {
        try
        {
            if (!File.Exists(path)) return null;
            using var document = JsonDocument.Parse(SharedFile.ReadText(path), new() { AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip });
            return document.RootElement.ValueKind == JsonValueKind.Object ? read(document.RootElement) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException) { return null; }
    }
}
