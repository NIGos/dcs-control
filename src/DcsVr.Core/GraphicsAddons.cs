using System.Diagnostics;

namespace DcsVr.Core;

/// <summary>A program that wraps DCS's graphics from DCS's bin folder: its name ("ReShade", a product name, or a
/// plain description), its version when known, and the files it was found by (names only, as in bin).</summary>
public sealed record GraphicsAddon(string Name, string? Version, IReadOnlyList<string> Files)
{
    public bool IsReShade => Name == GraphicsAddons.ReShade;
    /// <summary>One of its DLLs is there, so DCS loads it (left-over settings alone do nothing).</summary>
    public bool Loads => Files.Any(GraphicsAddons.IsProxy);
    private IEnumerable<string> AddOnFiles => Files.Where(f => Path.GetExtension(f).StartsWith(".addon", StringComparison.OrdinalIgnoreCase));
    /// <summary>An add-on of ReShade other than VREM.</summary>
    public bool HasOtherAddOn => AddOnFiles.Any(f => !GraphicsAddons.IsVrem(f));
    public bool HasVrem => AddOnFiles.Any(GraphicsAddons.IsVrem);
    /// <summary>What stays off in DCS with ReShade loaded, for the checks; null for another program.</summary>
    public string? PartsNote => !IsReShade || !Loads ? null : GraphicsAddons.ReShadeNote
        + (HasOtherAddOn ? " " + GraphicsAddons.AddOnNote : HasVrem ? " " + GraphicsAddons.VremNote : "");
}

/// <summary>Finds ReShade or another dxgi.dll / d3d11.dll proxy in DCS's bin folder (GitHub #50: ReShade effects on part
/// of the frame). Read only: nothing is loaded or changed.</summary>
public static class GraphicsAddons
{
    public const string ReShade = "ReShade";

    /// <summary>The DLL names a graphics proxy takes in a game folder. dxgi2.dll is the pilot's own dxgi.dll that the
    /// DLSS 5 loader chains.</summary>
    private static readonly string[] ProxyNames = ["dxgi.dll", "dxgi2.dll", "d3d11.dll"];
    /// <summary>Files only ReShade leaves (its config, log, shader folder, its own DLL and its add-ons).</summary>
    private static readonly string[] ReShadeFiles = ["ReShade.ini", "ReShade.log", "ReShade64.dll", "ReShadePreset.ini"];

    /// <param name="bin">DCS's bin folder.</param>
    /// <param name="isOurs">True for a file of this app (its DLSS 5 loader as dxgi.dll): never a third-party proxy.</param>
    /// <param name="product">The product name in a DLL's version information; replaceable for tests.</param>
    public static GraphicsAddon? Detect(string bin, Func<string, bool>? isOurs = null, Func<string, (string? Name, string? Version)>? product = null)
    {
        if (!Directory.Exists(bin)) return null;
        product ??= ReadProduct;
        var files = new List<string>(); var reshade = false; string? name = null, version = null;
        foreach (var dll in ProxyNames)
        {
            var path = Path.Combine(bin, dll);
            // dxgi2.dll is always the pilot's: this app only ever writes their own dxgi.dll there.
            if (!File.Exists(path) || dll != "dxgi2.dll" && isOurs?.Invoke(path) == true) continue;
            files.Add(dll);
            var (productName, productVersion) = product(path);
            if (productName?.Contains(ReShade, StringComparison.OrdinalIgnoreCase) == true) { reshade = true; version ??= productVersion; }
            else if (name is null && !string.IsNullOrWhiteSpace(productName)) { name = productName.Trim(); version ??= productVersion; }
        }
        foreach (var file in ReShadeFiles)
            if (File.Exists(Path.Combine(bin, file))) { files.Add(file); reshade = true; }
        if (Directory.Exists(Path.Combine(bin, "reshade-shaders"))) { files.Add("reshade-shaders"); reshade = true; }
        try
        {
            var addons = Directory.EnumerateFiles(bin, "*.addon64").Concat(Directory.EnumerateFiles(bin, "*.addon")).Select(Path.GetFileName).OfType<string>().Order(StringComparer.OrdinalIgnoreCase).ToArray();
            if (addons.Length > 0) { files.AddRange(addons); reshade = true; }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        if (files.Count == 0) return null;
        // ReShade without a DLL in bin (removed, or loaded another way) still counts: its files say it was set up for DCS.
        return new(reshade ? ReShade : name ?? "Another graphics add-on", version, files);
    }

    /// <summary>The check's text for the pilot: what was found and what is supported. Short on purpose.</summary>
    public static string Describe(GraphicsAddon addon)
    {
        var what = addon.Name + (addon.Version is { } v ? " " + v : "");
        var found = $"{what} is in DCS's bin folder ({string.Join(", ", addon.Files.Take(4))}{(addon.Files.Count > 4 ? ", …" : "")}).";
        if (!addon.Loads) return found + " Its DLL is not there, so it probably does not load into DCS now.";
        return found + " It can run with DCS Control, but " + EffectsNote + (addon.PartsNote is { } note ? " " + note : "");
    }

    /// <summary>What may look different with an add-on that loads: shared with the merged dxgi.dll check.</summary>
    public const string EffectsNote = "DLSS 5, Foveated SR, Quad Views and Engine Optimizations change how DCS draws,"
        + " so its effects may cover only part of the image or look different. If they do, turn those off once to find which one it is.";

    // What the engine module leaves off behind ReShade's wrapper (native d3d_proxy.h; GitHub #119).
    public const string ReShadeNote = "With ReShade, these stay off: the distant tree optimizations, Redundant state filter, Skip unused effects, Leave out empty terrain items, Fix stars, Fix sun glare, and the DLSS fixes for lights, vapor and canopy glass.";
    /// <summary>VREM recognizes a flight by the cockpit's G-buffer draws, and brings its own colors and sharpening.</summary>
    public const string VremNote = "With VREM, Multi-threaded G-buffer stays off too, and VREM's colors and sharpening add to those of DCS Control: use one or the other.";
    /// <summary>Any other add-on may need every draw of DCS.</summary>
    public const string AddOnNote = "With its add-ons, Multi-threaded shadows and Multi-threaded G-buffer, the largest optimizations, stay off too.";

    internal static bool IsProxy(string file) => ProxyNames.Contains(file, StringComparer.OrdinalIgnoreCase);
    /// <summary>The module's rule (d3d_proxy.h AddonOf).</summary>
    internal static bool IsVrem(string file) => file.Contains("VREM", StringComparison.OrdinalIgnoreCase);

    private static (string? Name, string? Version) ReadProduct(string path)
    {
        try
        {
            var info = FileVersionInfo.GetVersionInfo(path);
            var name = new[] { info.ProductName, info.FileDescription, info.CompanyName }.FirstOrDefault(n => !string.IsNullOrWhiteSpace(n));
            var version = string.IsNullOrWhiteSpace(info.ProductVersion) ? info.FileVersion : info.ProductVersion;
            return (name, string.IsNullOrWhiteSpace(version) ? null : version.Trim());
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return (null, null); }
    }
}
