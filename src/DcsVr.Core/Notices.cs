using System.Net;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>An inclusive range of versions; either end may be left open (null). App versions compare as
/// major.minor.patch (the suffix is ignored: 0.7.5-preview is 0.7.5). A DCS bound with fewer parts covers every build that
/// starts with it: max "2.9.33" takes in 2.9.33.31054, min "2.9.33" starts at 2.9.33.0.</summary>
public sealed record VersionRange(string? Min, string? Max);

/// <summary>Who a notice is for. Every filter that is set must match; one left out matches everything.</summary>
/// <param name="Routes">Headset routes: "pimax", "steamvr" (any headset on it), "virtualdesktop", "metalink", "pico" or "desktop" (2D).</param>
/// <param name="Features">Parts of the applied profile (<see cref="Notices.FeatureKeys"/>): the notice shows when any of them runs.</param>
public sealed record NoticeFilters(VersionRange? App = null, VersionRange? Dcs = null, IReadOnlyList<string>? Routes = null, IReadOnlyList<string>? Features = null);

/// <summary>One notice of the feed.</summary>
/// <param name="Severity">"info", "warning" or "important". An important notice cannot be dismissed: it stays while it matches.</param>
/// <param name="Body">Plain text, never markup.</param>
/// <param name="Link">A page of this project on GitHub, or null.</param>
public sealed record Notice(string Id, string Severity, string Title, string Body, string? Link, DateTimeOffset? Start, DateTimeOffset? End, NoticeFilters Filters);

/// <summary>The DCS builds checked with the app versions in <paramref name="App"/>.</summary>
public sealed record VerifiedBuilds(VersionRange App, IReadOnlyList<string> Builds);

/// <param name="Issued">When the feed was signed ("issued", written by scripts/sign-notices.ps1); null for a feed signed
/// before the field existed.</param>
public sealed record NoticeFeed(IReadOnlyList<Notice> Notices, IReadOnlyList<VerifiedBuilds> Verified, DateTimeOffset? Issued = null);

/// <summary>What a notice is matched against.</summary>
/// <param name="DcsBuild">The installed DCS build, or null when it is not known (then a notice with a DCS filter does not show).</param>
/// <param name="Route">The applied profile's route (<see cref="Notices.RouteKey"/>), or null.</param>
public sealed record NoticeContext(string AppVersion, string? DcsBuild, string? Route, IReadOnlyCollection<string> Features, DateTimeOffset Now);

/// <summary>The last time the feed was asked for, and whether that worked (state root\notices\check.json).</summary>
/// <param name="FetchedAt">The last time GitHub gave a feed that was kept: the saved copy is shown for
/// <see cref="Notices.CacheLifetime"/> from then.</param>
/// <param name="Issued">The newest issue time of a feed kept here: an older feed, or an older saved copy, is not used.</param>
public sealed record NoticeCheck(DateTimeOffset CheckedAt, string? Error, DateTimeOffset? FetchedAt = null, DateTimeOffset? Issued = null);

/// <summary>
/// Notices from the DCS Control project: docs/notices/notices.json on GitHub's main branch with its detached signature
/// (notices.json.sig), signed with the release key in the same way as the updater's setups (ECDSA P-256, SHA-256, IEEE
/// P1363 r‖s, base64; scripts/sign-notices.ps1). Read at start and every 6 hours with a plain GET to
/// raw.githubusercontent.com only: no header that names the PC, the user or the version, no cookie, no redirect, nothing
/// sent back. A feed whose signature does not verify is dropped and said once in the app log; the last verified copy
/// stays in the cache (checked again whenever it is read), so offline means the cached notices, or none.
/// A signature never ages, so every pair ever published would verify: the feed carries its issue time ("issued", inside
/// the signed bytes), and a feed older than the newest one kept here is dropped, as is one without the field once a
/// feed with it was kept. A feed without it is read as before while none with it has been seen (feeds signed before the
/// field existed). The saved copy is shown for <see cref="CacheLifetime"/> after the last feed GitHub gave: past that,
/// with the address not answering, there are no notices rather than stale ones.
/// </summary>
public sealed partial class Notices
{
    public const string FeedUrl = "https://raw.githubusercontent.com/NIGos/dcs-control/main/docs/notices/notices.json";
    public const string SignatureUrl = FeedUrl + ".sig";
    /// <summary>The only addresses a notice may link to.</summary>
    public const string LinkPrefix = "https://github.com/NIGos/dcs-control/";
    public static readonly TimeSpan Interval = TimeSpan.FromHours(6);
    public static readonly TimeSpan RetryInterval = TimeSpan.FromMinutes(30);
    /// <summary>How long the saved copy is shown after the last feed GitHub gave.</summary>
    public static readonly TimeSpan CacheLifetime = TimeSpan.FromDays(30);
    private static readonly TimeSpan Timeout = TimeSpan.FromSeconds(10);
    private const string Host = "raw.githubusercontent.com";
    private const int MaxFeedBytes = 256 * 1024, MaxSignatureBytes = 4096, MaxTitle = 120, MaxBody = 1200, MaxDismissed = 200;
    public static readonly string[] Severities = ["info", "warning", "important"];
    /// <summary>The feature names a notice can filter on, and what each means in the applied profile (<see cref="Features"/>).</summary>
    public static readonly string[] FeatureKeys = ["engine", "cpuOpt", "frameGeneration", "dlss5", "quadViews", "depthBoost", "pupilShift", "audio", "cpuBoost"];

    private readonly string _root;
    private readonly HttpMessageHandler? _handler;
    private readonly Func<DateTimeOffset> _clock;
    private readonly string _publicKeyPem;
    private readonly Action<string>? _log;
    private readonly HashSet<string> _logged = new(StringComparer.Ordinal);
    private readonly Lock _lock = new();
    private Task<NoticeFeed?>? _refreshing;

    /// <param name="handler">Replaces the network (tests and the offline verification); null uses HTTPS.</param>
    /// <param name="publicKeyPem">The release key; <see cref="Updates.PublicKeyPem"/> by default.</param>
    /// <param name="log">Where a refused feed is said, once per reason (the app log).</param>
    public Notices(string stateRoot, HttpMessageHandler? handler = null, Func<DateTimeOffset>? clock = null, string? publicKeyPem = null, Action<string>? log = null)
    {
        _root = Path.Combine(Path.GetFullPath(stateRoot), "notices"); _handler = handler; _clock = clock ?? (() => DateTimeOffset.UtcNow);
        _publicKeyPem = publicKeyPem ?? Updates.PublicKeyPem; _log = log;
    }
    public string CachePath => Path.Combine(_root, "notices.json");
    public string CacheSignaturePath => CachePath + ".sig";
    public string CheckPath => Path.Combine(_root, "check.json");

    /// <summary>The cached feed when its signature still verifies, it is not older than the newest feed kept here
    /// (an earlier signed pair put in its place) and GitHub gave a feed within <see cref="CacheLifetime"/>; null when
    /// there is none or it fails one of these.</summary>
    public NoticeFeed? Cached()
    {
        if (Saved() is not { } saved) return null;
        var check = LastCheck();
        if (check?.Issued is { } newest && (saved.Issued is not { } issued || issued < newest))
        {
            LogOnce("Notices: the saved copy was not used: it is older than the last feed read.");
            return null;
        }
        // Without a record of the last feed (a check.json of 0.7.6, or none), the copy's own file time is that moment.
        DateTimeOffset? fetched = check?.FetchedAt ?? (check is { Error: null } ? check.CheckedAt : null);
        if (fetched is null)
            try { fetched = new DateTimeOffset(File.GetLastWriteTimeUtc(CachePath), TimeSpan.Zero); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
        if (_clock() - fetched.Value > CacheLifetime)
        {
            LogOnce($"Notices: the saved copy was not used: GitHub gave no feed for {CacheLifetime.Days} days.");
            return null;
        }
        return saved;
    }

    /// <summary>The saved copy when its signature verifies and it reads as a feed, whatever its age.</summary>
    private NoticeFeed? Saved()
    {
        byte[] feed, signature;
        try
        {
            if (!File.Exists(CachePath) || !File.Exists(CacheSignaturePath)) return null;
            feed = File.ReadAllBytes(CachePath); signature = File.ReadAllBytes(CacheSignaturePath);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
        if (Verified(feed, signature) is { } refused) { LogOnce("Notices: the saved copy was not used: " + refused); return null; }
        try { return Parse(feed); }
        catch (Exception e) when (e is JsonException or InvalidDataException) { LogOnce("Notices: the saved copy was not used: " + e.Message); return null; }
    }

    public NoticeCheck? LastCheck()
    {
        try { return File.Exists(CheckPath) ? JsonData.Deserialize<NoticeCheck>(File.ReadAllText(CheckPath)) : null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or NotSupportedException or ArgumentException) { return null; }
    }

    /// <summary>Asks GitHub for the feed when the last check is over 6 hours old (30 minutes after a failed one), or always
    /// with <paramref name="force"/>; one request at a time. Never throws: returns <see cref="Cached"/>.</summary>
    public async Task<NoticeFeed?> Refresh(bool force = false, CancellationToken cancel = default)
    {
        Task<NoticeFeed?> running;
        lock (_lock) running = _refreshing ??= Task.Run(() => RefreshOnce(force, cancel), CancellationToken.None);
        try { return await running; }
        finally { lock (_lock) if (_refreshing == running) _refreshing = null; }
    }

    private async Task<NoticeFeed?> RefreshOnce(bool force, CancellationToken cancel)
    {
        var now = _clock();
        var last = LastCheck();
        if (force || last is null || last.CheckedAt > now || now - last.CheckedAt >= (last.Error is null ? Interval : RetryInterval))
        {
            string? error = null;
            var fetched = last?.FetchedAt; var newest = last?.Issued;
            try
            {
                var kept = await Fetch(newest, cancel);
                fetched = now;
                if (kept.Issued is { } issued && (newest is null || issued > newest)) newest = issued;
            }
            catch (Exception e) when (e is not OutOfMemoryException)
            {
                error = e is OperationCanceledException ? "GitHub did not answer within 10 s." : e.Message;
                if (e is InvalidDataException) LogOnce("Notices: " + e.Message);
            }
            try { AtomicFile.WriteText(CheckPath, JsonData.Serialize(new NoticeCheck(now, error, fetched, newest))); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        return Cached();
    }

    /// <summary>Reads the pair from GitHub and keeps it; returns the feed kept. <paramref name="newest"/>: the newest
    /// issue time on record (check.json); the saved copy's own counts too, should the record be gone.</summary>
    private async Task<NoticeFeed> Fetch(DateTimeOffset? newest, CancellationToken cancel)
    {
        using var client = _handler is null
            ? new HttpClient(new SocketsHttpHandler { AllowAutoRedirect = false, UseCookies = false, AutomaticDecompression = DecompressionMethods.All }, disposeHandler: true)
            : new HttpClient(_handler, disposeHandler: false);
        client.Timeout = Timeout;
        using var whole = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        whole.CancelAfter(Timeout);
        var feed = await Get(client, FeedUrl, MaxFeedBytes, whole.Token);
        var signature = await Get(client, SignatureUrl, MaxSignatureBytes, whole.Token);
        if (Verified(feed, signature) is { } refused) throw new InvalidDataException("the feed from GitHub was dropped: " + refused);
        NoticeFeed read;
        try { read = Parse(feed); }
        catch (JsonException e) { throw new InvalidDataException("the feed from GitHub was dropped: " + e.Message); }
        // An earlier signed pair still verifies: it never replaces a newer feed. Once a feed with an issue time was
        // kept, one without it is an earlier one too.
        if (Saved()?.Issued is { } saved && (newest is null || saved > newest)) newest = saved;
        if (newest is { } floor && (read.Issued is not { } issued || issued < floor))
            throw new InvalidDataException("the feed from GitHub was dropped: it is older than the copy already here.");
        Directory.CreateDirectory(_root);
        // The feed first, then its signature: a copy interrupted between the two fails its check and is not used.
        AtomicFile.Write(CachePath, feed);
        AtomicFile.Write(CacheSignaturePath, signature);
        return read;
    }

    /// <summary>A plain GET: https, raw.githubusercontent.com, no redirect, at most <paramref name="limit"/> bytes.</summary>
    private static async Task<byte[]> Get(HttpClient client, string url, int limit, CancellationToken cancel)
    {
        var uri = new Uri(url);
        if (uri.Scheme != Uri.UriSchemeHttps || !uri.Host.Equals(Host, StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("Refused to contact " + uri.Host + ".");
        using var request = new HttpRequestMessage(HttpMethod.Get, uri);
        using var response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancel);
        if (!response.IsSuccessStatusCode) throw new HttpRequestException("HTTP " + (int)response.StatusCode + " from " + uri.Host + ".");
        await using var stream = await response.Content.ReadAsStreamAsync(cancel);
        using var memory = new MemoryStream();
        var buffer = new byte[16384]; int read;
        while ((read = await stream.ReadAsync(buffer, cancel)) > 0)
        {
            if (memory.Length + read > limit) throw new InvalidDataException("the answer from GitHub is larger than a notice feed.");
            memory.Write(buffer, 0, read);
        }
        return memory.ToArray();
    }

    /// <summary>Null when <paramref name="signature"/> (a .sig file) verifies <paramref name="feed"/> with the release key;
    /// else why not.</summary>
    public string? Verified(byte[] feed, byte[] signature)
    {
        byte[] raw;
        try { raw = Updates.ParseSignature(signature); }
        catch (InvalidDataException) { return "its signature is missing or not readable."; }
        try { using var stream = new MemoryStream(feed, writable: false); return Updates.Verify(stream, raw, _publicKeyPem) ? null : "its signature does not match DCS Control's release key."; }
        catch (Exception e) when (e is ArgumentException or System.Security.Cryptography.CryptographicException) { return "its signature could not be checked."; }
    }

    private void LogOnce(string message)
    {
        lock (_logged) if (!_logged.Add(message)) return;
        _log?.Invoke(message);
    }

    // ---- The feed ----------------------------------------------------------------------------------------------------

    /// <summary>Reads a feed. A notice that is not well formed (no id, an unknown severity, an unreadable date or version
    /// range) is left out on its own; fields this version does not know are ignored. A link outside this project's GitHub
    /// pages is dropped (the notice stays). Throws JsonException when the file is not a feed at all, or its issue time
    /// ("issued") is there and is not a date.</summary>
    public static NoticeFeed Parse(byte[] json)
    {
        // An editor may have saved it with a BOM: the signature covers the bytes as they are, the reader skips it.
        var body = json.AsMemory(json.Length >= 3 && json[0] == 0xEF && json[1] == 0xBB && json[2] == 0xBF ? 3 : 0);
        using var document = JsonDocument.Parse(body, new JsonDocumentOptions { MaxDepth = 16 });
        var root = document.RootElement;
        if (root.ValueKind != JsonValueKind.Object) throw new JsonException("The notice feed is not a JSON object.");
        DateTimeOffset? issued = null;
        if (root.TryGetProperty("issued", out var stamp))
        {
            if (stamp.ValueKind != JsonValueKind.String || !DateTimeOffset.TryParse(stamp.GetString(), System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.AssumeUniversal, out var at))
                throw new JsonException("The notice feed's issue time is not a date.");
            issued = at.ToUniversalTime();
        }
        var notices = new List<Notice>(); var ids = new HashSet<string>(StringComparer.Ordinal);
        if (root.TryGetProperty("notices", out var list) && list.ValueKind == JsonValueKind.Array)
            foreach (var item in list.EnumerateArray())
                if (ReadNotice(item) is { } notice && ids.Add(notice.Id)) notices.Add(notice);
        var verified = new List<VerifiedBuilds>();
        if (root.TryGetProperty("verifiedDcsBuilds", out var builds) && builds.ValueKind == JsonValueKind.Array)
            foreach (var item in builds.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object || ReadRange(item, "app", app: true) is not { } range || !item.TryGetProperty("builds", out var b) || b.ValueKind != JsonValueKind.Array) continue;
                var names = b.EnumerateArray().Where(x => x.ValueKind == JsonValueKind.String).Select(x => x.GetString()!.Trim()).Where(x => DcsParts(x) is not null).ToList();
                verified.Add(new(range, names));
            }
        return new(notices, verified, issued);
    }

    private static Notice? ReadNotice(JsonElement e)
    {
        if (e.ValueKind != JsonValueKind.Object) return null;
        var id = Text(e, "id"); var severity = Text(e, "severity")?.ToLowerInvariant(); var title = Text(e, "title"); var body = Text(e, "body") ?? "";
        if (id is null || !IdRegex().IsMatch(id) || severity is null || !Severities.Contains(severity) || string.IsNullOrWhiteSpace(title)) return null;
        DateTimeOffset? start = null, end = null;
        if (Text(e, "start") is { } s) { if (!DateTimeOffset.TryParse(s, System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.AssumeUniversal, out var v)) return null; start = v; }
        if (Text(e, "end") is { } t) { if (!DateTimeOffset.TryParse(t, System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.AssumeUniversal, out var v)) return null; end = v; }
        var filters = new NoticeFilters();
        if (e.TryGetProperty("filters", out var f) && f.ValueKind == JsonValueKind.Object)
        {
            VersionRange? app = null, dcs = null;
            if (f.TryGetProperty("app", out _) && (app = ReadRange(f, "app", app: true)) is null) return null;
            if (f.TryGetProperty("dcs", out _) && (dcs = ReadRange(f, "dcs", app: false)) is null) return null;
            filters = new(app, dcs, Strings(f, "routes"), Strings(f, "features"));
        }
        var link = Text(e, "link") is { } l && AllowedLink(l) ? l : null;
        return new(id, severity, Clip(title.Trim(), MaxTitle), Clip(body.Trim(), MaxBody), link, start, end, filters);
    }

    /// <summary>{"min": "...", "max": "..."}: each end optional, but what is given must read as a version.</summary>
    private static VersionRange? ReadRange(JsonElement parent, string name, bool app)
    {
        if (!parent.TryGetProperty(name, out var r) || r.ValueKind != JsonValueKind.Object) return null;
        var min = Text(r, "min"); var max = Text(r, "max");
        bool Ok(string? v) => v is null || (app ? ReleaseVersion.Parse(v) is not null : DcsParts(v) is not null);
        return Ok(min) && Ok(max) ? new(min, max) : null;
    }

    /// <summary>A link to this project's GitHub pages: https, github.com/NIGos/dcs-control/…, nothing that leaves it.</summary>
    public static bool AllowedLink(string url) =>
        url.StartsWith(LinkPrefix, StringComparison.Ordinal) && Uri.TryCreate(url, UriKind.Absolute, out var uri) && uri.Scheme == Uri.UriSchemeHttps
        && uri.Host == "github.com" && uri.AbsolutePath.StartsWith("/NIGos/dcs-control/", StringComparison.Ordinal) && !url.Contains("..", StringComparison.Ordinal)
        && !url.Contains('@') && !url.Contains('\\') && url.Length <= 300;

    // ---- Matching ----------------------------------------------------------------------------------------------------

    /// <summary>Whether <paramref name="notice"/> is for this app, DCS build, route and features, now.</summary>
    public static bool Matches(Notice notice, NoticeContext context)
    {
        if (notice.Start is { } start && context.Now < start) return false;
        if (notice.End is { } end && context.Now >= end) return false;
        var f = notice.Filters;
        if (f.App is { } app && !InAppRange(app, context.AppVersion)) return false;
        if (f.Dcs is { } dcs && (context.DcsBuild is null || !InDcsRange(dcs, context.DcsBuild))) return false;
        if (f.Routes is { Count: > 0 } routes && (context.Route is null || !routes.Contains(context.Route, StringComparer.OrdinalIgnoreCase))) return false;
        if (f.Features is { Count: > 0 } features && !features.Any(x => context.Features.Contains(x, StringComparer.OrdinalIgnoreCase))) return false;
        return true;
    }

    /// <summary>The notices to show: those that match, without the ones the pilot dismissed (an important one stays),
    /// important first, then warnings, then the rest, each group in the feed's order.</summary>
    public static IReadOnlyList<Notice> Select(NoticeFeed? feed, NoticeContext context, IReadOnlyCollection<string>? dismissed) =>
        feed is null ? [] : [.. feed.Notices.Where(n => Matches(n, context) && (n.Severity == "important" || dismissed is null || !dismissed.Contains(n.Id)))
            .Select((n, i) => (n, i)).OrderBy(x => -Array.IndexOf(Severities, x.n.Severity)).ThenBy(x => x.i).Select(x => x.n)];

    /// <summary>Whether the feed lists <paramref name="dcsBuild"/> as checked with <paramref name="appVersion"/>; false
    /// without a feed or a build.</summary>
    public static bool IsVerified(NoticeFeed? feed, string appVersion, string? dcsBuild) =>
        feed is not null && dcsBuild is not null && feed.Verified.Any(v => InAppRange(v.App, appVersion) && v.Builds.Any(b => SameBuild(b, dcsBuild)));

    public static bool InAppRange(VersionRange range, string version)
    {
        if (ReleaseVersion.Parse(version) is not { } v) return false;
        static (int, int, int) Key(ReleaseVersion r) => (r.Major, r.Minor, r.Patch);
        if (range.Min is { } min && (ReleaseVersion.Parse(min) is not { } lo || Key(v).CompareTo(Key(lo)) < 0)) return false;
        if (range.Max is { } max && (ReleaseVersion.Parse(max) is not { } hi || Key(v).CompareTo(Key(hi)) > 0)) return false;
        return true;
    }

    public static bool InDcsRange(VersionRange range, string build)
    {
        if (DcsParts(build) is not { } b) return false;
        if (range.Min is { } min && (DcsParts(min) is not { } lo || Compare(b, lo) < 0)) return false;
        if (range.Max is { } max && (DcsParts(max) is not { } hi || Compare(b, hi) > 0)) return false;
        return true;
        // A bound of k parts compares the build's first k parts only (a prefix covers all its builds).
        static int Compare(int[] value, int[] bound)
        {
            for (var i = 0; i < bound.Length; i++)
            {
                var part = i < value.Length ? value[i] : 0;
                if (part != bound[i]) return part.CompareTo(bound[i]);
            }
            return 0;
        }
    }

    /// <summary>Two DCS builds are the same when one starts with the other ("2.9.33" lists every 2.9.33.x).</summary>
    public static bool SameBuild(string listed, string build) => InDcsRange(new(listed, listed), build);

    /// <summary>"2.9.33.31054" as numbers: one to four parts, each 0-999999; null when it is not a DCS version.</summary>
    public static int[]? DcsParts(string? version)
    {
        if (version is null || !DcsVersionRegex().IsMatch(version.Trim())) return null;
        return [.. version.Trim().Split('.').Select(int.Parse)];
    }

    // ---- The pilot's side --------------------------------------------------------------------------------------------

    /// <summary>The route a notice can filter on, for the applied profile.</summary>
    public static string RouteKey(VrProfile profile) => profile.Desktop ? "desktop" : HeadsetRoute.RuntimeGuide(profile);

    /// <summary>The <see cref="FeatureKeys"/> that run with <paramref name="applied"/> (as launched).</summary>
    public static IReadOnlyList<string> Features(VrProfile applied)
    {
        var p = applied.ForLaunch(); var on = new List<string>();
        if (p.EngineOptimizations) on.Add("engine");
        if (p.UsesCpuOpt) on.Add("cpuOpt");
        if (p.FrameGen != FrameGeneration.Off && !p.Desktop) on.Add("frameGeneration");
        if (p.UsesCheeky) on.Add("dlss5");
        if (p.QuadViews != QuadProvider.None && !p.Desktop) on.Add("quadViews");
        if (p.UsesDepthBoost) on.Add("depthBoost");
        if (p.UsesPupilShift) on.Add("pupilShift");
        if (p.UsesBinauralAudio) on.Add("audio");
        if (p.CpuBoost) on.Add("cpuBoost");
        return on;
    }

    /// <summary>Remembers that the pilot dismissed <paramref name="id"/> (settings.json); the list keeps the newest
    /// <see cref="MaxDismissed"/>.</summary>
    public static void Dismiss(AppSettingsStore store, string id)
    {
        if (!IdRegex().IsMatch(id)) throw new ArgumentException("Not a notice id.", nameof(id));
        store.Update(settings =>
        {
            var list = (settings.DismissedNotices ?? []).Where(x => x != id).Append(id).ToList();
            if (list.Count > MaxDismissed) list = [.. list.Skip(list.Count - MaxDismissed)];
            return settings with { DismissedNotices = list };
        });
    }

    private static string? Text(JsonElement e, string name) => e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
    private static IReadOnlyList<string>? Strings(JsonElement e, string name) =>
        e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Array ? [.. v.EnumerateArray().Where(x => x.ValueKind == JsonValueKind.String).Select(x => x.GetString()!)] : null;
    private static string Clip(string text, int max) => text.Length <= max ? text : text[..max];
    [GeneratedRegex(@"^[a-z0-9][a-z0-9._-]{0,63}$", RegexOptions.CultureInvariant)] private static partial Regex IdRegex();
    // [0-9], not \d: \d takes any Unicode digit ("٢", "２"), which int.Parse refuses with a FormatException.
    [GeneratedRegex(@"^[0-9]{1,6}(\.[0-9]{1,6}){0,3}$", RegexOptions.CultureInvariant)] private static partial Regex DcsVersionRegex();
}
