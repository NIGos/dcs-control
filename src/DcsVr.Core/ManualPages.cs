using System.Text.Json;

namespace DcsVr.Core;

/// <summary>The user manual shipped with the interface (ui\manual): the PDF and the page of each numbered section, which
/// scripts/set-manual.py reads from the PDF's bookmarks.</summary>
public sealed record ManualPages(string Version, int Pages, IReadOnlyDictionary<string, int> Sections)
{
    public const string FileName = "User-Manual.pdf";

    /// <summary>The manual in a folder, or null when the PDF or its list of pages is missing or unreadable.</summary>
    public static ManualPages? Read(string folder)
    {
        try
        {
            if (!File.Exists(Path.Combine(folder, FileName))) return null;
            using var doc = JsonDocument.Parse(File.ReadAllText(Path.Combine(folder, "pages.json")));
            var root = doc.RootElement;
            return new(root.GetProperty("version").GetString()!, root.GetProperty("pages").GetInt32(),
                root.GetProperty("sections").EnumerateObject().ToDictionary(p => p.Name, p => p.Value.GetInt32(), StringComparer.Ordinal));
        }
        catch (Exception e) when (e is JsonException or IOException or UnauthorizedAccessException or KeyNotFoundException or InvalidOperationException or FormatException) { return null; }
    }

    /// <summary>The page of a section such as "5.4"; the cover for none or an unknown one.</summary>
    public int PageOf(string? section) => section is not null && Sections.TryGetValue(section, out var page) && page >= 1 && page <= Pages ? page : 1;
}
