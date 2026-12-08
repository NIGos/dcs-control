using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>The links of the Home side column and the Support menu, from the file shipped with the interface
/// (ui\links.json), so they change with a release and never come from the network. A link is used only when it is an
/// https address on one of <see cref="AllowedHosts"/>; anything else (an empty value, a "TODO: …" placeholder) counts as
/// not set, and the interface leaves that link out.</summary>
public static partial class SupportLinks
{
    /// <summary>The keys the interface knows; other keys in the file are ignored.</summary>
    public static readonly string[] Keys = ["patreon", "kofi", "youtube", "github", "manual", "releases", "video"];
    /// <summary>The only sites a link may open (and their subdomains, such as www.).</summary>
    public static readonly string[] AllowedHosts = ["patreon.com", "ko-fi.com", "youtube.com", "youtu.be", "github.com"];
    [GeneratedRegex(@"^[a-z0-9][a-z0-9-]{0,60}\.(svg|png|jpg|webp)$", RegexOptions.CultureInvariant)]
    private static partial Regex ImageName();

    /// <summary>The usable https address, or null when the value is not one (empty, a placeholder, another site).</summary>
    public static string? Usable(string? value)
    {
        if (string.IsNullOrWhiteSpace(value) || value.Length > 300 || !Uri.TryCreate(value.Trim(), UriKind.Absolute, out var uri)) return null;
        if (uri.Scheme != Uri.UriSchemeHttps || !string.IsNullOrEmpty(uri.UserInfo) || !uri.IsDefaultPort) return null;
        var host = uri.Host.ToLowerInvariant();
        return AllowedHosts.Any(h => host == h || host.EndsWith("." + h, StringComparison.Ordinal)) ? uri.AbsoluteUri : null;
    }

    /// <summary>What the page may show: each key with its usable address (or null), the video's title, length and
    /// bundled thumbnail, and the tips. A missing or unreadable file gives no links and no tips.</summary>
    public static Links Read(string path)
    {
        try
        {
            if (!File.Exists(path) || new FileInfo(path).Length > 64 * 1024) return Links.None;
            using var doc = JsonDocument.Parse(File.ReadAllText(path), new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return Links.None;
            static string? Text(JsonElement e, string name, int max)
            {
                if (e.ValueKind != JsonValueKind.Object || !e.TryGetProperty(name, out var value) || value.ValueKind != JsonValueKind.String) return null;
                var s = value.GetString()!.Trim();
                return s.Length > 0 && s.Length <= max ? s : null;
            }
            var urls = new Dictionary<string, string?>(StringComparer.Ordinal);
            foreach (var key in Keys.Where(k => k != "video")) urls[key] = Usable(Text(root, key, 300));
            Video? video = null;
            if (root.TryGetProperty("video", out var v) && v.ValueKind == JsonValueKind.Object && Usable(Text(v, "url", 300)) is { } videoUrl)
            {
                var thumbnail = Text(v, "thumbnail", 80);
                video = new(videoUrl, Text(v, "title", 80) ?? "Video", Text(v, "length", 10), thumbnail is not null && ImageName().IsMatch(thumbnail) ? thumbnail : null);
            }
            var tips = root.TryGetProperty("tips", out var t) && t.ValueKind == JsonValueKind.Array
                ? t.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!.Trim()).Where(s => s.Length is > 0 and <= 160).Take(20).ToArray() : [];
            return new(urls, video, tips);
        }
        catch (Exception e) when (e is JsonException or IOException or UnauthorizedAccessException) { return Links.None; }
    }

    /// <summary>The address a key opens, or null when the file does not set one.</summary>
    public static string? Url(Links links, string key) => key == "video" ? links.Video?.Url : links.Urls.GetValueOrDefault(key);

    public sealed record Video(string Url, string Title, string? Length, string? Thumbnail);
    public sealed record Links(IReadOnlyDictionary<string, string?> Urls, Video? Video, IReadOnlyList<string> Tips)
    {
        public static Links None { get; } = new(new Dictionary<string, string?>(), null, []);
    }
}
