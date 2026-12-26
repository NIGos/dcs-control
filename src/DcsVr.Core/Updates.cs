using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>A release version as tagged on GitHub: v&lt;major&gt;.&lt;minor&gt;.&lt;patch&gt;[-suffix] (the v is optional).
/// Ordered like semantic versions: a release without a suffix comes after its pre-releases (0.5.6 &gt; 0.5.6-preview), and
/// suffixes compare part by part, numbers as numbers (preview.10 &gt; preview.9).</summary>
public sealed partial record ReleaseVersion(int Major, int Minor, int Patch, string Suffix) : IComparable<ReleaseVersion>
{
    // ASCII digits only: \d also matches other scripts' digits, which int.Parse would then reject for the whole check.
    [GeneratedRegex(@"^v?([0-9]{1,6})\.([0-9]{1,6})\.([0-9]{1,6})(?:-([0-9A-Za-z]+(?:\.[0-9A-Za-z]+)*))?$", RegexOptions.CultureInvariant)]
    private static partial Regex Pattern();

    /// <summary>The version of a tag or product version; null when it is not one (a malformed tag is ignored, never guessed).</summary>
    public static ReleaseVersion? Parse(string? text)
    {
        if (text is null || text.Length > 80) return null;
        var match = Pattern().Match(text.Trim());
        if (!match.Success) return null;
        return new(int.Parse(match.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture), int.Parse(match.Groups[2].Value, System.Globalization.CultureInfo.InvariantCulture),
            int.Parse(match.Groups[3].Value, System.Globalization.CultureInfo.InvariantCulture), match.Groups[4].Value);
    }

    /// <summary>Major.minor.patch without the suffix, as the rail and the banner show it.</summary>
    public string Short => $"{Major}.{Minor}.{Patch}";
    public override string ToString() => Suffix.Length == 0 ? Short : Short + "-" + Suffix;

    public int CompareTo(ReleaseVersion? other)
    {
        if (other is null) return 1;
        var numbers = (Major, Minor, Patch).CompareTo((other.Major, other.Minor, other.Patch));
        if (numbers != 0) return numbers;
        if (Suffix.Length == 0 || other.Suffix.Length == 0) return (Suffix.Length == 0).CompareTo(other.Suffix.Length == 0);
        var mine = Suffix.Split('.'); var theirs = other.Suffix.Split('.');
        for (var i = 0; i < Math.Min(mine.Length, theirs.Length); i++)
        {
            var a = mine[i]; var b = theirs[i];
            var aNumber = a.All(char.IsAsciiDigit); var bNumber = b.All(char.IsAsciiDigit);
            var order = aNumber && bNumber ? a.TrimStart('0').Length != b.TrimStart('0').Length ? a.TrimStart('0').Length.CompareTo(b.TrimStart('0').Length) : string.CompareOrdinal(a.TrimStart('0'), b.TrimStart('0'))
                : aNumber != bNumber ? (aNumber ? -1 : 1) : string.Compare(a, b, StringComparison.OrdinalIgnoreCase);
            if (order != 0) return order;
        }
        return mine.Length.CompareTo(theirs.Length);
    }

    /// <summary>Whether <paramref name="candidate"/> is a later release than <paramref name="current"/>; false when either is not a version.</summary>
    public static bool IsNewer(string? candidate, string? current) => Parse(candidate) is { } a && Parse(current) is { } b && a.CompareTo(b) > 0;
}

/// <summary>A newer release found on GitHub. <paramref name="Notes"/> is the release's markdown body, untrusted text; the
/// setup and its signature are null when the release has no installer to download (then only its page can be opened).</summary>
public sealed record UpdateInfo(string Version, string Tag, string PageUrl, string Notes, DateTimeOffset? Published,
    string? SetupName, string? SetupUrl, long SetupBytes, string? SignatureUrl)
{
    [System.Text.Json.Serialization.JsonIgnore] public string Short => ReleaseVersion.Parse(Version)?.Short ?? Version;
    [System.Text.Json.Serialization.JsonIgnore] public bool CanInstall => SetupName is not null && SetupUrl is not null && SignatureUrl is not null;
}

/// <summary>The last check (state root\updates.json): when, for which installed version, what it found and, when GitHub
/// could not be reached, why. An update found earlier is kept through a failed check.</summary>
public sealed record UpdateCheck(DateTimeOffset CheckedAt, string CurrentVersion, UpdateInfo? Update, string? Error);

/// <summary>
/// Looks for a newer DCS Control on GitHub and downloads its setup. Network goes only to api.github.com (the release list)
/// and to the release's own asset URLs on github.com (and the githubusercontent.com hosts GitHub redirects downloads to);
/// redirects are followed by hand so no other host is ever contacted. A check runs at most once every 6 hours unless the
/// pilot asks (Check now), and never throws: offline simply means no update. A downloaded setup is kept only when its
/// ECDSA P-256 signature (SHA-256, IEEE P1363 r‖s, base64 in the .sig asset) verifies with the release key below.
/// </summary>
public sealed partial class Updates
{
    public const string ReleasesUrl = "https://api.github.com/repos/NIGos/dcs-control/releases?per_page=10";
    public const string ReleasesPage = "https://github.com/NIGos/dcs-control/releases";
    /// <summary>The public half of the release signing key. scripts/sign-release.ps1 signs each release's setup and ZIP with
    /// the private half, which never leaves the release machine; scripts/verify-release-archives.ps1 reads this constant.</summary>
    public const string PublicKeyPem = """
        -----BEGIN PUBLIC KEY-----
        MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE0Q3e8ZCEM8wmZQ0j37ewqUQu+bJY
        G13jufU3cUMj1Oclab/Yq/0r6EtVXeFjd3juV0Ktsh53vWr+TK/04gw2Tg==
        -----END PUBLIC KEY-----
        """;
    public static readonly TimeSpan Interval = TimeSpan.FromHours(6);
    private static readonly TimeSpan ApiTimeout = TimeSpan.FromSeconds(10);
    /// <summary>A check that failed (offline, GitHub's rate limit) is tried again sooner than a successful one.</summary>
    public static readonly TimeSpan RetryInterval = TimeSpan.FromMinutes(30);
    /// <summary>A download that receives nothing for this long stops (HttpClient's timeout covers only the headers).</summary>
    private static readonly TimeSpan IdleTimeout = TimeSpan.FromSeconds(60);
    private const long MaxSetupBytes = 1L << 30, MaxListBytes = 4 << 20, MaxSignatureBytes = 4096;
    private const string AssetPath = "/NIGos/dcs-control/releases/download/";
    /// <summary>Hosts a download may be redirected to: GitHub's release asset storage.</summary>
    private static readonly string[] DownloadHosts = ["github.com", "objects.githubusercontent.com", "release-assets.githubusercontent.com"];

    private readonly string _stateRoot;
    private readonly HttpMessageHandler? _handler;
    private readonly Func<DateTimeOffset> _clock;
    private readonly string _publicKeyPem;

    /// <param name="handler">Replaces the network (tests and the offline verification); null uses HTTPS.</param>
    /// <param name="currentVersion">The installed version; <see cref="ProductInfo.Version"/> by default.</param>
    /// <param name="publicKeyPem">The release key; <see cref="PublicKeyPem"/> by default (the offline verification signs its fixture with its own).</param>
    /// <param name="downloadRoot">Where setups are downloaded; %TEMP%\DcsControl-update by default.</param>
    public Updates(string stateRoot, HttpMessageHandler? handler = null, Func<DateTimeOffset>? clock = null, string? currentVersion = null, string? publicKeyPem = null, string? downloadRoot = null)
    {
        _stateRoot = Path.GetFullPath(stateRoot); _handler = handler; _clock = clock ?? (() => DateTimeOffset.UtcNow);
        CurrentVersion = currentVersion ?? ProductInfo.Version; _publicKeyPem = publicKeyPem ?? PublicKeyPem;
        DownloadRoot = Path.GetFullPath(downloadRoot ?? Path.Combine(Path.GetTempPath(), "DcsControl-update"));
    }
    public string CurrentVersion { get; }
    public string DownloadRoot { get; }
    public string CachePath => Path.Combine(_stateRoot, "updates.json");

    /// <summary>The last check for this installed version, with an update that is no longer newer dropped; null when there is none.</summary>
    public UpdateCheck? Cached()
    {
        try
        {
            if (!File.Exists(CachePath)) return null;
            var check = JsonData.Deserialize<UpdateCheck>(File.ReadAllText(CachePath));
            if (check is null || check.CurrentVersion != CurrentVersion) return null;
            return check.Update is { } u && !ReleaseVersion.IsNewer(u.Version, CurrentVersion) ? check with { Update = null } : check;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or NotSupportedException or ArgumentException) { return null; }
    }

    /// <summary>Asks GitHub for the releases, unless the last check is under 6 hours old (<paramref name="force"/> asks anyway).
    /// Never throws: a failure is returned as the check's error, with the update found earlier kept.</summary>
    public async Task<UpdateCheck> Check(bool force = false, CancellationToken cancel = default)
    {
        var now = _clock(); var cached = Cached();
        if (!force && cached is not null && cached.CheckedAt <= now && now - cached.CheckedAt < (cached.Error is null ? Interval : RetryInterval)) return cached;
        UpdateCheck result;
        try
        {
            using var client = Client(ApiTimeout);
            // The whole check, the answer's body included, within the timeout.
            using var whole = CancellationTokenSource.CreateLinkedTokenSource(cancel);
            whole.CancelAfter(ApiTimeout);
            using var response = await Send(client, new Uri(ReleasesUrl), ["api.github.com"], whole.Token);
            var json = Encoding.UTF8.GetString(await ReadLimited(response, MaxListBytes, whole.Token));
            result = new(now, CurrentVersion, Select(json, CurrentVersion), null);
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            result = new(now, CurrentVersion, cached?.Update, e is OperationCanceledException ? "GitHub did not answer within 10 s." : "GitHub could not be reached: " + e.Message);
        }
        try { AtomicFile.WriteText(CachePath, JsonData.Serialize(result)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return result;
    }

    /// <summary>The highest release newer than <paramref name="current"/> in GitHub's release list: drafts and malformed
    /// tags are ignored, pre-releases count. Its setup (DcsControl-…-Setup.exe) and signature (the same name + .sig) are
    /// taken from its assets when both are on the release's own download path.</summary>
    public static UpdateInfo? Select(string json, string current)
    {
        var installed = ReleaseVersion.Parse(current);
        using var document = JsonDocument.Parse(json);
        if (document.RootElement.ValueKind != JsonValueKind.Array) throw new InvalidDataException("GitHub's release list is not a list.");
        (ReleaseVersion Version, JsonElement Release)? best = null;
        foreach (var release in document.RootElement.EnumerateArray())
        {
            if (release.ValueKind != JsonValueKind.Object || Bool(release, "draft") || Text(release, "tag_name") is not { } tag || ReleaseVersion.Parse(tag) is not { } version) continue;
            if (installed is not null && version.CompareTo(installed) <= 0) continue;
            if (best is null || version.CompareTo(best.Value.Version) > 0) best = (version, release);
        }
        return best is { } chosen ? Describe(chosen.Version, chosen.Release) : null;
    }

    /// <summary>The release to go back to in GitHub's release list: <paramref name="exact"/> when given, else the highest
    /// release older than <paramref name="current"/> that this version can go back to (<see cref="Rollback.Oldest"/>).
    /// Drafts and malformed tags are ignored; null when the list has none.</summary>
    public static UpdateInfo? SelectOlder(string json, string current, string? exact = null)
    {
        var installed = ReleaseVersion.Parse(current); var wanted = ReleaseVersion.Parse(exact);
        if (installed is null || (exact is not null && wanted is null)) return null;
        using var document = JsonDocument.Parse(json);
        if (document.RootElement.ValueKind != JsonValueKind.Array) throw new InvalidDataException("GitHub's release list is not a list.");
        (ReleaseVersion Version, JsonElement Release)? best = null;
        foreach (var release in document.RootElement.EnumerateArray())
        {
            if (release.ValueKind != JsonValueKind.Object || Bool(release, "draft") || Text(release, "tag_name") is not { } tag || ReleaseVersion.Parse(tag) is not { } version) continue;
            if (version.CompareTo(installed) >= 0 || (version.Major, version.Minor, version.Patch).CompareTo(Rollback.Oldest) < 0) continue;
            if (wanted is not null ? version.CompareTo(wanted) != 0 : best is not null && version.CompareTo(best.Value.Version) <= 0) continue;
            best = (version, release);
        }
        return best is { } chosen ? Describe(chosen.Version, chosen.Release) : null;
    }

    private static UpdateInfo Describe(ReleaseVersion chosenVersion, JsonElement r)
    {
        string? setupName = null, setupUrl = null, signatureUrl = null; long setupBytes = 0;
        if (r.TryGetProperty("assets", out var assets) && assets.ValueKind == JsonValueKind.Array)
        {
            var list = assets.EnumerateArray().Where(a => a.ValueKind == JsonValueKind.Object && Text(a, "name") is not null && Text(a, "browser_download_url") is { } url && AllowedAssetUrl(url)).ToList();
            if (list.FirstOrDefault(a => SetupName().IsMatch(Text(a, "name")!)) is { ValueKind: JsonValueKind.Object } setup
                && list.FirstOrDefault(a => string.Equals(Text(a, "name"), Text(setup, "name") + ".sig", StringComparison.OrdinalIgnoreCase)) is { ValueKind: JsonValueKind.Object } signature)
            {
                setupName = Text(setup, "name"); setupUrl = Text(setup, "browser_download_url"); signatureUrl = Text(signature, "browser_download_url");
                setupBytes = setup.TryGetProperty("size", out var size) && size.TryGetInt64(out var bytes) ? bytes : 0;
            }
        }
        var page = Text(r, "html_url") is { } html && html.StartsWith(ReleasesPage + "/", StringComparison.Ordinal) && Uri.TryCreate(html, UriKind.Absolute, out _) ? html : ReleasesPage;
        var notes = Text(r, "body") ?? "";
        if (notes.Length > 64 * 1024) notes = notes[..(64 * 1024)];
        var published = Text(r, "published_at") is { } at && DateTimeOffset.TryParse(at, System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.AssumeUniversal, out var p) ? p : (DateTimeOffset?)null;
        return new(chosenVersion.ToString(), Text(r, "tag_name")!, page, notes, published, setupName, setupUrl, setupBytes, signatureUrl);
    }
    [GeneratedRegex(@"^DcsControl-[0-9A-Za-z.-]+-Setup\.exe$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex SetupName();
    private static string? Text(JsonElement e, string name) => e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
    private static bool Bool(JsonElement e, string name) => e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.True;

    /// <summary>A release asset of this repository on github.com (https only).</summary>
    public static bool AllowedAssetUrl(string url) =>
        Uri.TryCreate(url, UriKind.Absolute, out var uri) && uri.Scheme == Uri.UriSchemeHttps && uri.Host.Equals("github.com", StringComparison.OrdinalIgnoreCase)
        && uri.IsDefaultPort && uri.AbsolutePath.StartsWith(AssetPath, StringComparison.Ordinal) && !uri.AbsolutePath.Contains("..", StringComparison.Ordinal);

    /// <summary>
    /// Downloads the update's setup and signature into DownloadRoot\&lt;version&gt;\ and verifies the signature. A setup whose
    /// signature does not verify is deleted with its signature and InvalidDataException is thrown; nothing else is kept.
    /// Returns the verified setup's path.
    /// </summary>
    public async Task<string> Download(UpdateInfo update, IProgress<(long Done, long Total)>? progress = null, CancellationToken cancel = default)
    {
        if (!update.CanInstall || !AllowedAssetUrl(update.SetupUrl!) || !AllowedAssetUrl(update.SignatureUrl!) || !SetupName().IsMatch(update.SetupName!))
            throw new InvalidOperationException("This release has no installer to download. Open its page on GitHub instead.");
        if (ReleaseVersion.Parse(update.Version) is not { } version) throw new InvalidDataException("The update has no valid version.");
        var folder = Path.Combine(DownloadRoot, version.ToString());
        Directory.CreateDirectory(folder);
        var setup = Path.Combine(folder, update.SetupName!); var signaturePath = setup + ".sig"; var partial = setup + ".partial";
        using var client = Client(TimeSpan.FromMinutes(30));
        byte[] signature; var written = false;
        using (var response = await Send(client, new Uri(update.SignatureUrl!), DownloadHosts, cancel))
            signature = ParseSignature(await ReadLimited(response, MaxSignatureBytes, cancel));
        try
        {
            using (var response = await Send(client, new Uri(update.SetupUrl!), DownloadHosts, cancel))
            {
                var total = response.Content.Headers.ContentLength ?? update.SetupBytes;
                if (total > MaxSetupBytes) throw new InvalidDataException("The update is larger than expected.");
                await using var input = await response.Content.ReadAsStreamAsync(cancel);
                await using var output = new FileStream(partial, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, FileOptions.Asynchronous);
                var buffer = new byte[1 << 16]; long done = 0; int read;
                using var idle = CancellationTokenSource.CreateLinkedTokenSource(cancel);
                while (true)
                {
                    idle.CancelAfter(IdleTimeout);
                    try { read = await input.ReadAsync(buffer, idle.Token); }
                    catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { throw new IOException("The download stalled (nothing received for 60 s). Try again."); }
                    if (read <= 0) break;
                    done += read;
                    if (done > MaxSetupBytes) throw new InvalidDataException("The update is larger than expected.");
                    await output.WriteAsync(buffer.AsMemory(0, read), cancel);
                    progress?.Report((done, total));
                }
                if (update.SetupBytes > 0 && done != update.SetupBytes) throw new IOException("The download was incomplete. Try again.");
            }
            written = true;
            bool valid;
            await using (var stream = File.OpenRead(partial)) valid = Verify(stream, signature, _publicKeyPem);
            if (!valid) throw new InvalidDataException("The downloaded update's signature does not match DCS Control's release key. It was deleted; nothing was installed.");
            File.Move(partial, setup, overwrite: true);
            File.WriteAllText(signaturePath, Convert.ToBase64String(signature), Encoding.ASCII);
            return setup;
        }
        catch (Exception failure)
        {
            foreach (var path in new[] { partial, setup, signaturePath }) try { File.Delete(path); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            // Complete on disk and then not usable any more, or refused as infected while it was written.
            if (failure is IOException or UnauthorizedAccessException && (written || IsVirusError(failure)) && !IsDiskFull(failure)) throw Blocked(failure);
            throw;
        }
    }

    /// <summary>Asks GitHub for the release to go back to (<see cref="SelectOlder"/>). Throws with a sentence for the pilot
    /// when GitHub cannot be reached or lists no such release with a signed setup.</summary>
    public async Task<UpdateInfo> Earlier(string? exact, CancellationToken cancel = default)
    {
        string json;
        try
        {
            using var client = Client(ApiTimeout);
            using var whole = CancellationTokenSource.CreateLinkedTokenSource(cancel);
            whole.CancelAfter(ApiTimeout);
            using var response = await Send(client, new Uri(ReleasesUrl), ["api.github.com"], whole.Token);
            json = Encoding.UTF8.GetString(await ReadLimited(response, MaxListBytes, whole.Token));
        }
        catch (OperationCanceledException) when (cancel.IsCancellationRequested) { throw; }
        catch (Exception e) when (e is HttpRequestException or IOException or InvalidDataException or OperationCanceledException)
        { throw new InvalidOperationException("The earlier version is not on this PC and GitHub could not be reached. Try again when you are online."); }
        UpdateInfo? found;
        try { found = SelectOlder(json, CurrentVersion, exact); }
        catch (Exception e) when (e is JsonException or InvalidDataException) { found = null; }
        var name = ReleaseVersion.Parse(exact) is { } v ? "DCS Control " + v.Short : "An earlier version";
        if (found is null) throw new InvalidOperationException(name + " is not among the latest releases on GitHub. Its setup may still be on the Releases page.");
        return found.CanInstall ? found : throw new InvalidOperationException(name + " has no signed setup on GitHub, so it cannot be put back from here.");
    }

    /// <summary>Signed setups kept on this PC (state root\setups\&lt;version&gt;\): this version's, taken from the update
    /// that installed it, becomes the way back after the next update.</summary>
    public string SetupsRoot => Path.Combine(_stateRoot, "setups");

    /// <summary>The kept setup of <paramref name="version"/> when its signature still verifies; a copy that does not is
    /// deleted and null is returned (going back then downloads it again). A copy that cannot be read right now (an
    /// antivirus scan holding it open) is kept and null is returned.</summary>
    public string? KeptSetup(string? version)
    {
        if (ReleaseVersion.Parse(version) is not { } v) return null;
        var folder = Path.Combine(SetupsRoot, v.ToString());
        try
        {
            if (!Directory.Exists(folder)) return null;
            var setup = Directory.EnumerateFiles(folder, "*.exe").FirstOrDefault(f => SetupName().IsMatch(Path.GetFileName(f)));
            var check = setup is null ? KeptCheck.Invalid : CheckKept(setup);
            if (check == KeptCheck.Valid) return setup;
            if (check == KeptCheck.Invalid) Directory.Delete(folder, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return null;
    }

    /// <summary>Whether a setup of <paramref name="version"/> is kept (not verified: <see cref="KeptSetup"/> does that).</summary>
    public bool HasKeptSetup(string? version) => ReleaseVersion.Parse(version) is { } v && Directory.Exists(Path.Combine(SetupsRoot, v.ToString()));

    /// <summary>
    /// Once per start, before <see cref="CleanDownloads"/>: the setup that installed this version (downloaded by the
    /// version before, verified again here) moves from the download folder into <see cref="SetupsRoot"/>. Kept besides it:
    /// only the setup of <paramref name="previous"/>, the version this installation replaced, while
    /// <paramref name="keepPrevious"/>. Best effort.
    /// </summary>
    public void KeepSetups(string? previous, bool keepPrevious)
    {
        try
        {
            if (ReleaseVersion.Parse(CurrentVersion) is not { } current) return;
            var mine = Path.Combine(SetupsRoot, current.ToString()); var downloaded = Path.Combine(DownloadRoot, current.ToString());
            if (!Directory.Exists(mine) && Directory.Exists(downloaded)
                && Directory.EnumerateFiles(downloaded, "*.exe").FirstOrDefault(f => SetupName().IsMatch(Path.GetFileName(f))) is { } setup && VerifyFile(setup))
            {
                var building = mine + ".new";
                if (Directory.Exists(building)) Directory.Delete(building, true);
                Directory.CreateDirectory(building);
                File.Copy(setup, Path.Combine(building, Path.GetFileName(setup))); File.Copy(setup + ".sig", Path.Combine(building, Path.GetFileName(setup) + ".sig"));
                Directory.Move(building, mine);
            }
            if (!Directory.Exists(SetupsRoot)) return;
            var keep = new List<string> { current.ToString() };
            if (keepPrevious && ReleaseVersion.Parse(previous) is { } p) keep.Add(p.ToString());
            foreach (var folder in Directory.EnumerateDirectories(SetupsRoot))
                if (!keep.Contains(Path.GetFileName(folder), StringComparer.OrdinalIgnoreCase))
                    try { Directory.Delete(folder, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>What a check announces: an update to the version the pilot went back from (<paramref name="skipped"/>) is
    /// not offered by the check at start, only when the pilot asks (Check now); anything newer always is.</summary>
    public static UpdateCheck Announced(UpdateCheck check, string? skipped, bool asked) =>
        !asked && check.Update is { } update && ReleaseVersion.Parse(update.Version) is { } found && ReleaseVersion.Parse(skipped) is { } left && found.CompareTo(left) == 0 ? check with { Update = null } : check;

    /// <summary>Verifies a setup downloaded earlier against its .sig file again (just before it is started).</summary>
    public bool VerifyFile(string path)
    {
        try
        {
            var signature = ParseSignature(File.ReadAllBytes(path + ".sig"));
            using var stream = File.OpenRead(path);
            return Verify(stream, signature, _publicKeyPem);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { return false; }
    }

    /// <summary>Opens a downloaded setup so nothing can write or delete it, and verifies it again. Throws with
    /// <paramref name="changed"/> when its signature no longer matches, and with <see cref="Blocked"/> when it is gone or
    /// cannot be read. Dispose the stream once the setup runs.</summary>
    public FileStream HoldVerified(string setup, string changed)
    {
        FileStream? hold = null;
        try
        {
            hold = new FileStream(setup, FileMode.Open, FileAccess.Read, FileShare.Read);
            switch (CheckKept(setup))
            {
                case KeptCheck.Valid: return hold;
                case KeptCheck.Unreadable: throw Blocked(null);
                default: throw new InvalidDataException(changed);
            }
        }
        catch (Exception e)
        {
            hold?.Dispose();
            if (hold is null && e is IOException or UnauthorizedAccessException) throw Blocked(e);
            throw;
        }
    }

    /// <summary>The name the setup and the uninstaller hold while they run (native/setup/setup.cpp).</summary>
    internal const string SetupMutex = @"Local\DcsControl.Setup";
    /// <summary>A setup's window is still open, for example with the reason an update failed. It holds its downloaded file, so
    /// a new download cannot take its place, and a second setup would not run.</summary>
    public static bool SetupOpen(string name = SetupMutex)
    {
        try { if (!Mutex.TryOpenExisting(name, out var held)) return false; held.Dispose(); return true; }
        catch (UnauthorizedAccessException) { return true; }   // one that runs as administrator
        catch (IOException) { return false; }
    }
    public const string SetupOpenMessage = "DCS Control's setup is still open. Close its window, then try again.";

    /// <summary>Starts the setup, which waits for this app to exit. Throws <see cref="Blocked"/> when it does not start, or
    /// ends within <paramref name="wait"/>: closing the app would then only leave the pilot without it.</summary>
    public static async Task StartSetup(Func<System.Diagnostics.Process?> start, TimeSpan wait)
    {
        System.Diagnostics.Process? setup;
        try { setup = start(); }
        catch (System.ComponentModel.Win32Exception e) { throw Blocked(e); }
        if (setup is null) throw Blocked(null);
        using (setup)
        using (var limit = new CancellationTokenSource(wait))
        {
            try { await setup.WaitForExitAsync(limit.Token); }
            catch (OperationCanceledException) { return; }
            throw Blocked(null);
        }
    }

    /// <summary>The downloaded setup is gone, cannot be read or does not run (GitHub #83).</summary>
    private static IOException Blocked(Exception? cause) =>
        new("Windows Security or another antivirus may have blocked the setup. Download it from its page on GitHub and run it yourself. Your installed version stays as it is.", cause);
    // ERROR_VIRUS_INFECTED, ERROR_VIRUS_DELETED; ERROR_HANDLE_DISK_FULL, ERROR_DISK_FULL.
    private static bool IsVirusError(Exception e) => (e.HResult & 0xFFFF) is 225 or 226;
    private static bool IsDiskFull(Exception e) => (e.HResult & 0xFFFF) is 39 or 112;

    private enum KeptCheck { Valid, Invalid, Unreadable }

    /// <summary><see cref="VerifyFile"/> for a kept setup, telling a bad or missing signature (Invalid) apart from a file
    /// that cannot be read right now (Unreadable), so only the first deletes the copy.</summary>
    private KeptCheck CheckKept(string path)
    {
        try
        {
            // No File.Exists first: it is false for access denied too. A missing .sig throws FileNotFoundException.
            var signature = ParseSignature(File.ReadAllBytes(path + ".sig"));
            using var stream = File.OpenRead(path);
            return Verify(stream, signature, _publicKeyPem) ? KeptCheck.Valid : KeptCheck.Invalid;
        }
        catch (InvalidDataException) { return KeptCheck.Invalid; }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) { return KeptCheck.Invalid; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return KeptCheck.Unreadable; }
    }

    /// <summary>A .sig file: the base64 of the 64-byte IEEE P1363 signature (r‖s).</summary>
    public static byte[] ParseSignature(byte[] file)
    {
        try
        {
            var signature = Convert.FromBase64String(Encoding.ASCII.GetString(file).Trim());
            return signature.Length == 64 ? signature : throw new InvalidDataException("The update's signature has the wrong length.");
        }
        catch (FormatException) { throw new InvalidDataException("The update's signature is not readable."); }
    }

    /// <summary>ECDSA P-256 with SHA-256 over the whole file, signature in IEEE P1363 form. A key that is not P-256 never verifies.</summary>
    public static bool Verify(Stream data, byte[] signature, string publicKeyPem)
    {
        using var key = ECDsa.Create();
        key.ImportFromPem(publicKeyPem);
        return key.KeySize == 256 && key.VerifyData(data, signature, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
    }

    /// <summary>Removes setups downloaded for earlier updates (best effort: a setup still running is left for next time).</summary>
    public void CleanDownloads()
    {
        try { if (Directory.Exists(DownloadRoot)) foreach (var folder in Directory.EnumerateDirectories(DownloadRoot)) try { Directory.Delete(folder, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { } }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>A setup's working folder is this old only when the setup was ended before it could remove it.</summary>
    public static readonly TimeSpan SetupLeftoverAge = TimeSpan.FromDays(1);
    [GeneratedRegex(@"^DcsControl-Setup-[0-9]+-[0-9]+$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex SetupWorkFolder();

    /// <summary>
    /// A setup unpacks its package into %TEMP%\DcsControl-Setup-&lt;process&gt;-&lt;ticks&gt; (about 180 MB) and removes it when it
    /// ends; one that was ended while it worked (Task Manager, a restart) leaves it. Once per start those older than
    /// <see cref="SetupLeftoverAge"/> go: no setup works that long, so one that is running is never touched. Only folders
    /// with exactly that name, never a link. Best effort; returns how many were removed.
    /// </summary>
    public int CleanSetupLeftovers(string? temp = null)
    {
        var removed = 0;
        try
        {
            var root = temp ?? Path.GetTempPath(); var now = _clock();
            if (!Directory.Exists(root)) return 0;
            foreach (var folder in Directory.EnumerateDirectories(root, "DcsControl-Setup-*"))
                try
                {
                    var info = new DirectoryInfo(folder);
                    if (!SetupWorkFolder().IsMatch(info.Name) || info.Attributes.HasFlag(FileAttributes.ReparsePoint)) continue;
                    var touched = info.CreationTimeUtc > info.LastWriteTimeUtc ? info.CreationTimeUtc : info.LastWriteTimeUtc;
                    if (now - new DateTimeOffset(touched, TimeSpan.Zero) < SetupLeftoverAge) continue;
                    // Like the setup's own clean-up: a read-only file does not keep the folder.
                    foreach (var file in info.EnumerateFiles("*", new EnumerationOptions { RecurseSubdirectories = true, AttributesToSkip = FileAttributes.ReparsePoint }))
                        if (file.Attributes.HasFlag(FileAttributes.ReadOnly)) file.Attributes = FileAttributes.Normal;
                    info.Delete(true); removed++;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return removed;
    }

    /// <summary>The section of RELEASE_NOTES.md for <paramref name="version"/>: from its "# 0.5.6 preview" heading to the
    /// next "# " heading, trimmed; null when there is none. A dotted suffix is found written either way, "# 0.7.8 preview.2"
    /// (what the release preflight asks for) or "# 0.7.8 preview 2".</summary>
    public static string? ReleaseNotesSection(string markdown, string version)
    {
        if (ReleaseVersion.Parse(version) is not { } v) return null;
        var heading = "# " + v.Short + (v.Suffix.Length > 0 ? " " + v.Suffix : "");
        var spaced = "# " + v.Short + (v.Suffix.Length > 0 ? " " + v.Suffix.Replace('.', ' ') : "");
        var lines = markdown.Replace("\r\n", "\n", StringComparison.Ordinal).Split('\n');
        var start = Array.FindIndex(lines, l => l.TrimEnd().Equals(heading, StringComparison.OrdinalIgnoreCase) || l.TrimEnd().Equals(spaced, StringComparison.OrdinalIgnoreCase));
        if (start < 0) return null;
        var end = Array.FindIndex(lines, start + 1, l => l.StartsWith("# ", StringComparison.Ordinal));
        var text = string.Join("\n", lines[(start + 1)..(end < 0 ? lines.Length : end)]).Trim();
        return text.Length == 0 ? null : text;
    }

    private HttpClient Client(TimeSpan timeout)
    {
        var client = _handler is null ? new HttpClient(new SocketsHttpHandler { AllowAutoRedirect = false, AutomaticDecompression = DecompressionMethods.All }, disposeHandler: true) : new HttpClient(_handler, disposeHandler: false);
        client.Timeout = timeout;
        client.DefaultRequestHeaders.UserAgent.Add(new ProductInfoHeaderValue("DcsControl", ReleaseVersion.Parse(CurrentVersion)?.ToString() ?? "0"));
        return client;
    }

    /// <summary>GET with redirects followed by hand, each hop https and on <paramref name="hosts"/> only.</summary>
    private static async Task<HttpResponseMessage> Send(HttpClient client, Uri uri, IReadOnlyCollection<string> hosts, CancellationToken cancel)
    {
        for (var hop = 0; hop < 6; hop++)
        {
            if (uri.Scheme != Uri.UriSchemeHttps || !hosts.Contains(uri.Host, StringComparer.OrdinalIgnoreCase)) throw new InvalidDataException("Refused to contact " + uri.Host + ".");
            using var request = new HttpRequestMessage(HttpMethod.Get, uri);
            if (uri.Host.Equals("api.github.com", StringComparison.OrdinalIgnoreCase)) request.Headers.Accept.Add(new("application/vnd.github+json"));
            var response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancel);
            if ((int)response.StatusCode is 301 or 302 or 303 or 307 or 308 && response.Headers.Location is { } location)
            {
                uri = location.IsAbsoluteUri ? location : new Uri(uri, location); response.Dispose(); continue;
            }
            if (!response.IsSuccessStatusCode) { var code = (int)response.StatusCode; response.Dispose(); throw new HttpRequestException("HTTP " + code + " from " + uri.Host + "."); }
            return response;
        }
        throw new HttpRequestException("Too many redirects.");
    }

    private static async Task<byte[]> ReadLimited(HttpResponseMessage response, long limit, CancellationToken cancel)
    {
        await using var stream = await response.Content.ReadAsStreamAsync(cancel);
        using var memory = new MemoryStream();
        var buffer = new byte[16384]; int read;
        while ((read = await stream.ReadAsync(buffer, cancel)) > 0)
        {
            if (memory.Length + read > limit) throw new InvalidDataException("The answer is larger than expected.");
            memory.Write(buffer, 0, read);
        }
        return memory.ToArray();
    }
}

/// <param name="CheckForUpdates">Look for a newer release when DCS Control starts (Diagnostics page); on by default.</param>
/// <param name="LastSeenVersion">The version whose "What's new" was last shown at start.</param>
/// <param name="SupportDue">When the Ko-fi note may show again at start; null until the first start that records it.</param>
/// <param name="SupportOff">The pilot chose never to see the Ko-fi note again.</param>
/// <param name="SkippedVersion">The version the pilot went back from (<see cref="Rollback"/>): the check at start does not
/// offer it again; newer ones are offered, and Check now shows it.</param>
/// <param name="Notices">Show notices from the DCS Control project on Home (<see cref="DcsVr.Core.Notices"/>); on by default. Off,
/// the feed is never asked for.</param>
/// <param name="DismissedNotices">The ids of the notices the pilot closed: they do not show again.</param>
/// <param name="IntroducedFeature">The new feature last presented at the first start after an update (catalog.js, introduction).</param>
public sealed record AppSettings(bool CheckForUpdates = true, string? LastSeenVersion = null, DateTimeOffset? SupportDue = null, bool SupportOff = false, string? SkippedVersion = null,
    bool Notices = true, IReadOnlyList<string>? DismissedNotices = null, string? IntroducedFeature = null);

/// <summary>The app's own settings (state root\settings.json), apart from profiles. Read leniently: a missing or unreadable
/// file, or keys a later version added, give the defaults for what is missing. Every change goes through
/// <see cref="Update"/> / <see cref="TryUpdate"/>: read, change and write happen under one lock per file (shared by every
/// store of this process on that file: the update channel, the notices channel and the going back each make their own),
/// so two changes at the same moment are both kept. The write is a temporary file renamed over the old one.</summary>
/// <param name="log">Told when a damaged settings file is set aside.</param>
public sealed class AppSettingsStore(string stateRoot, Action<string>? log = null)
{
    public string Path { get; } = System.IO.Path.Combine(stateRoot, "settings.json");
    public const string Unreadable = "DCS Control's settings file could not be read just now. Try again.";
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, Lock> Gates = new(StringComparer.OrdinalIgnoreCase);
    private Lock Gate => Gates.GetOrAdd(System.IO.Path.GetFullPath(Path), _ => new Lock());

    public AppSettings Load() => Read() ?? new();

    /// <summary>The settings, or null when the file exists but cannot be read now (then nothing is saved over it, so a
    /// briefly locked file never loses the pilot's choices). A damaged one is set aside (<see cref="KeepDamaged"/>).</summary>
    public AppSettings? Read()
    {
        lock (Gate) return ReadNow();
    }

    private AppSettings? ReadNow()
    {
        try
        {
            if (!File.Exists(Path)) return new();
            using var document = JsonDocument.Parse(File.ReadAllText(Path));
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return new();
            return new(!root.TryGetProperty("checkForUpdates", out var check) || check.ValueKind != JsonValueKind.False,
                root.TryGetProperty("lastSeenVersion", out var seen) && seen.ValueKind == JsonValueKind.String ? seen.GetString() : null,
                root.TryGetProperty("supportDue", out var due) && due.ValueKind == JsonValueKind.String && due.TryGetDateTimeOffset(out var when) ? when : null,
                root.TryGetProperty("supportOff", out var off) && off.ValueKind == JsonValueKind.True,
                root.TryGetProperty("skippedVersion", out var skipped) && skipped.ValueKind == JsonValueKind.String ? skipped.GetString() : null,
                !root.TryGetProperty("notices", out var notices) || notices.ValueKind != JsonValueKind.False,
                root.TryGetProperty("dismissedNotices", out var dismissed) && dismissed.ValueKind == JsonValueKind.Array
                    ? [.. dismissed.EnumerateArray().Where(d => d.ValueKind == JsonValueKind.String).Select(d => d.GetString()!)] : null,
                root.TryGetProperty("introducedFeature", out var introduced) && introduced.ValueKind == JsonValueKind.String ? introduced.GetString() : null);
        }
        catch (JsonException e) { return KeepDamaged(e); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>A file that is not JSON (cut by a power loss, edited by hand) never reads again: left in place, every change
    /// (a dismissed notice, Go back) would fail for good while the page shows the defaults. It is renamed to
    /// settings.json.damaged-&lt;UTC time&gt; next to it and the app goes on from the defaults; <paramref name="log"/> says
    /// where. When the rename fails (the file is held), it stays unreadable for now, as a locked file.</summary>
    private AppSettings? KeepDamaged(JsonException error)
    {
        try
        {
            var kept = Path + ".damaged-" + DateTime.UtcNow.ToString("yyyyMMdd-HHmmss", System.Globalization.CultureInfo.InvariantCulture);
            if (File.Exists(kept)) kept += "-" + Guid.NewGuid().ToString("N")[..6];
            AtomicFile.Retry(() => File.Move(Path, kept));
            log?.Invoke("DCS Control's settings file could not be read (" + error.Message + "); it was kept as " + kept + " and the settings start from their defaults.");
            return new();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Writes the whole record. Only for a record that does not come from an earlier <see cref="Read"/> (a new
    /// file); a change to what is saved goes through <see cref="Update"/>, or another writer's change is lost.</summary>
    public void Save(AppSettings settings)
    {
        lock (Gate) AtomicFile.WriteText(Path, JsonData.Serialize(settings));
    }

    /// <summary>Changes the saved settings in one step: <paramref name="change"/> gets what the file holds now and returns
    /// what to save, or null to leave the file alone. False when the file cannot be read now (nothing is saved over
    /// it).</summary>
    public bool TryUpdate(Func<AppSettings, AppSettings?> change)
    {
        lock (Gate)
        {
            if (ReadNow() is not { } settings) return false;
            if (change(settings) is { } changed) AtomicFile.WriteText(Path, JsonData.Serialize(changed));
            return true;
        }
    }

    /// <summary>As <see cref="TryUpdate"/>; a file that cannot be read now is an IOException the pilot can read.</summary>
    public void Update(Func<AppSettings, AppSettings?> change)
    {
        if (!TryUpdate(change)) throw new IOException(Unreadable);
    }

    /// <summary>Whether this start should show <paramref name="version"/>'s release notes, and records it as seen so they
    /// show once. A first start without a version on record shows them only when the app was used before
    /// (<paramref name="usedBefore"/>: an update from a version that did not record it), not on a new installation.</summary>
    public bool TakeWhatsNew(string version, bool usedBefore) => TakeWhatsNew(version, usedBefore, null, out _);
    /// <param name="feature">The new feature this version presents, or null.</param>
    /// <param name="introduce">It was not presented on this PC yet: once with the first start that shows the notes, whichever
    /// version that is. A new installation counts it as seen.</param>
    public bool TakeWhatsNew(string version, bool usedBefore, string? feature, out bool introduce)
    {
        bool show = false, isNew = false;
        TryUpdate(settings =>
        {
            if (settings.LastSeenVersion == version) return null;
            show = settings.LastSeenVersion is not null || usedBefore;
            isNew = show && feature is not null && settings.IntroducedFeature != feature;
            return settings with { LastSeenVersion = version, IntroducedFeature = feature ?? settings.IntroducedFeature };
        });
        introduce = isNew;
        return show;
    }

    /// <summary>Days from the first start to the first Ko-fi note, and between two notes.</summary>
    public const int SupportFirstDays = 7, SupportEveryDays = 30;

    /// <summary>Whether this start shows the Ko-fi note, and records when it may show next. The first start only sets the
    /// date (a week on, so a new pilot first gets to fly); then the note shows at most once a month, and never again once
    /// the pilot turns it off.</summary>
    public bool TakeSupport(DateTimeOffset now)
    {
        var show = false;
        TryUpdate(settings =>
        {
            if (settings.SupportOff) return null;
            show = settings.SupportDue is { } due && now >= due;
            return settings.SupportDue is null || show ? settings with { SupportDue = now.AddDays(show ? SupportEveryDays : SupportFirstDays) } : null;
        });
        return show;
    }
}
