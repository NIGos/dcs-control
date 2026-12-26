using System.IO;
using System.Net.Http;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

internal static partial class WebVerification
{
    /// <summary>Logs of one flight in the formats DCS Control reads (see LastFlight): 2× most of the time, 3× for a
    /// stretch, DLSS 5 on, CPU Boost restored with one service it could not move, the engine optimizations' prefetch fix
    /// skipping repeats (in <paramref name="savedGames"/>\Scripts\DcsQvCull).</summary>
    private static FlightSources WriteFlightFixture(string root, string savedGames, DateTimeOffset start, DateTimeOffset end)
    {
        var invariant = System.Globalization.CultureInfo.InvariantCulture;
        string Local(DateTimeOffset t, string format) => t.ToLocalTime().ToString(format, invariant);
        var pimax = Directory.CreateDirectory(Path.Combine(root, "pimax-runtime")).FullName;
        File.WriteAllLines(Path.Combine(pimax, "pvr_srv_log_" + Local(start.AddMinutes(-6), "yy-MM-dd-HH-mm-ss") + ".txt"), Enumerable.Range(0, 2400).Select(i =>
        {
            var t = start.AddSeconds(30 + i); var slow = i % 9 == 0; var loading = i < 20;
            var a = loading ? 0.04 : slow ? 79.84 : 89.97; var missed = loading ? 87 : slow ? 9 : 0;
            return $"[{Local(t, "yy-MM-dd HH:mm:ss.fff")}][26424][info][PSRV] 4242 {(missed > 0 ? "Warning" : "Normal")} rendering fps:(a:{a.ToString(invariant)},c:89.996) Missed:(a:{missed},c:0,bl:0) Stale:(a:0) Discard:(a:{(slow ? 3 : 0)}) GPU: 64% CPU: 71%";
        }));
        var ofxr = Directory.CreateDirectory(Path.Combine(root, "profiles", "pimax-qv-dlss5-fg-boost", "ofxr")).FullName;
        File.WriteAllLines(Path.Combine(ofxr, $"ofxr-bridge-flight-{Local(start.AddSeconds(40), "yyyyMMdd-HHmmss")}-pid4242.log"),
            ["seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=4242", "seq=14 ms=51876.732 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0",
             .. Enumerable.Range(0, 2200).Select(i => $"seq={100 + i} ms={60000 + i * 1000}.000 tid=31660 phase=I op=latency_status result={(i is >= 900 and < 1300 ? 13 : 12)} dur_us=0 a={(i is >= 900 and < 1300 ? 24800 + i % 7 * 300 : 15200 + i % 11 * 250)} b=90 c=11111"),
             "seq=9000 ms=960000.000 tid=31660 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=24581", "seq=9400 ms=1360000.000 tid=31660 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=16752"]);
        var boost = Path.Combine(Directory.CreateDirectory(Path.Combine(root, "boost")).FullName, "status.json");
        File.WriteAllText(boost, JsonData.Serialize(new { schemaVersion = 1, state = "restored", updatedAt = end.AddSeconds(5), dcsPid = 4242,
            changed = new[] { "DCS (PID 4242): priority AboveNormal", "DCS (PID 4242): affinity all CPUs 0xFFFF", "PimaxClient (PID 31476): Normal, affinity 0xFC03", "pi_server (PID 8736): High, affinity 0xFC03", "steamwebhelper (PID 32368): BelowNormal, affinity 0xC000" },
            closed = Array.Empty<string>(), restored = 3, errors = new[] { "platform_runtime_VR4PIMAXP3B_service (PID 32536): Access is denied. (it may need the administrator rights option)" } }));
        var bin = Directory.CreateDirectory(Path.Combine(root, "bin")).FullName;
        // The engine optimizations module's prefetch fix, in Saved Games\DCS\Scripts\DcsQvCull next to the Logs folder.
        var module = Directory.CreateDirectory(Path.Combine(savedGames, "Scripts", "DcsQvCull")).FullName;
        File.WriteAllLines(Path.Combine(module, "DcsQvCullPrefetch.log"), [Local(start.AddSeconds(4), "yyyy-MM-dd HH:mm:ss") + " prefetch fix started mode=skip window_ms=1000",
            .. Enumerable.Range(1, 250).Select(i => Local(start.AddSeconds(4 + i * 10), "yyyy-MM-dd HH:mm:ss") + $" calls/s={(i < 20 ? 0 : 150000 + i % 13 * 9000)} skipped={(i < 20 ? "0.0" : "99.4")}% pointers=1 imports=41 lookups=0 faults=0")]);
        // Its log (time of day only): all 18 optimizations on after a 95 s shader warm-up.
        const string all = " AllocSlabs=on BigPages=on FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=on ShadowInst=on ShadowBatch=on PlanAsync=on ShadowTexSkip=on ShadowRec=on GBufferRec=on SplitFilter=on Prefetch=on";
        var moduleLog = Path.Combine(module, "DcsQvCull.log");
        File.WriteAllLines(moduleLog, [Local(start.AddSeconds(2), "HH:mm:ss.fff") + " DcsQvCull loader started from DcsQvCull.dll",
            Local(start.AddSeconds(20), "HH:mm:ss.fff") + " features: 16 of 18 configured on;" + all.Replace("BigPages=on", "BigPages=idle(waiting)").Replace("ShadowRec=on", "ShadowRec=idle(starting)"),
            Local(start.AddSeconds(30), "HH:mm:ss.fff") + " warmup: shader variants compiling (40 keys queued, 4 in progress); shadow instancing, batching, the texture skip and the recorders are only partly active until done",
            Local(start.AddSeconds(125), "HH:mm:ss.fff") + " warmup: done after 95 s (cache: 30 hits, 14 compiled in this batch; 30 hits, 14 compiled since start)",
            .. Enumerable.Range(0, 40).Select(i => Local(start.AddSeconds(130 + i * 60), "HH:mm:ss.fff") + " features: 18 of 18 configured on;" + all),
            // 3D headphone audio running with the generic set, rendering 32 sounds at 0.21 ms per block (docs/BINAURAL_AUDIO.md, "Log lines the app reads").
            Local(start.AddSeconds(21), "HH:mm:ss.fff") + " audio: on (48000 Hz stereo, HRTF default: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)",
            Local(start.AddSeconds(2400), "HH:mm:ss.fff") + " audio: running, 32 sounds, p99 0.21 ms per block (budget 25% of a block, about 2.50 ms at 10 ms), limit 48; fades in/out 40/8, fallbacks 0, refused 0, torn 0, pan solves 912 (median 900, mismatch 0), overruns 0; head pose on"]);
        File.SetLastWriteTimeUtc(moduleLog, end.AddSeconds(-30).UtcDateTime);
        var cheeky = Directory.CreateDirectory(Path.Combine(bin, "CheekyFoveatedDLSS")).FullName;
        var standalone = Path.Combine(cheeky, "CheekyFoveatedDLSS-Standalone.log"); var host = Path.Combine(cheeky, "CheekyFoveatedDLSS-Host.log");
        // Cheeky appends every session to the same logs, with the time of day only: an earlier session that failed and
        // toggled DLSS 5 off comes first and must not count.
        File.WriteAllLines(standalone, ["11:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
            "11:02:40.836 [T1200] DLSS-NR feature creation failed error=-1160773628",
            "14:31:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
            "14:35:40.836 [T31660] DLSS-NR runtime search path=bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=0", "14:35:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"]);
        File.WriteAllLines(host, ["11:02:11.000 Initializing standalone host", "11:20:00.000 DLSS-NR hotkey toggled enabled=no",
            "14:31:24.332 Initializing standalone host", "14:31:25.729 Host ready; waiting for game graphics. F8 opens settings.", "14:52:56.971 DLSS-NR hotkey toggled enabled=no", "14:53:10.551 DLSS-NR hotkey toggled enabled=yes"]);
        foreach (var file in new[] { standalone, host }) File.SetLastWriteTimeUtc(file, end.AddSeconds(-30).UtcDateTime);
        return new(null, pimax, Path.Combine(root, "profiles"), boost, bin);
    }

    /// <summary>GitHub's release list as the update check sees it, served without network: a newer pre-release (this
    /// version's patch + 1) with its setup and signature, a higher draft and a malformed tag that must be ignored, an older
    /// release. The setup is signed with a throwaway key that replaces the release key for this run only, and its first
    /// download arrives altered (the signature must refuse it). The release notes carry markup that must stay text. This
    /// version's release notes come from a fixture RELEASE_NOTES.md, and the settings record an earlier version, so What's
    /// new opens at start like after an update.</summary>
    private static (Updates Updates, string NotesPath, string Version, UpdateFixtureHandler Handler) UpdateFixture(string root, string stateRoot)
    {
        var current = ReleaseVersion.Parse(ProductInfo.Version) ?? throw new InvalidOperationException("The product version is not a release version.");
        var next = (current with { Patch = current.Patch + 1 }).ToString();
        using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
        var setup = System.Text.Encoding.UTF8.GetBytes("Offline update fixture. Never executed.");
        var signature = Convert.ToBase64String(key.SignData(setup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation));
        var name = $"DcsControl-{next}-Setup.exe"; var download = $"https://github.com/NIGos/dcs-control/releases/download/v{next}/";
        // The version before this one, with its own signed setup: what Go back downloads when no setup is kept on this PC.
        var previous = WebBridge.OfflinePrevious(); var previousName = $"DcsControl-{previous}-Setup.exe"; var previousDownload = $"https://github.com/NIGos/dcs-control/releases/download/v{previous}/";
        var previousSetup = System.Text.Encoding.UTF8.GetBytes("Offline earlier-version fixture. Never executed.");
        var previousSignature = Convert.ToBase64String(key.SignData(previousSetup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation));
        const string notes = "**Hostile notes check** <img src=x onerror=\"window.notesInjected=true\"> <script>window.notesInjected=true</script>\n\n- First bullet with `code`\n  - Nested bullet\n- Second bullet\n\nA [link](https://example.invalid/) in a paragraph.";
        object Release(string tag, bool draft, string body, object[] assets) => new { tag_name = tag, draft, prerelease = true, html_url = Updates.ReleasesPage + "/tag/" + tag, body, published_at = "2026-10-11T12:00:00Z", assets };
        var releases = JsonSerializer.Serialize(new[] {
            Release("v99.0.0", true, "A draft is never offered.", []), Release("nightly", false, "Not a version.", []),
            Release("v" + next, false, notes, [new { name, browser_download_url = download + name, size = setup.Length }, new { name = name + ".sig", browser_download_url = download + name + ".sig", size = signature.Length }]),
            Release("v" + previous, false, "The version before.", [new { name = previousName, browser_download_url = previousDownload + previousName, size = previousSetup.Length }, new { name = previousName + ".sig", browser_download_url = previousDownload + previousName + ".sig", size = previousSignature.Length }]),
            Release("v0.4.0-preview", false, "Older.", []) });
        var handler = new UpdateFixtureHandler(new Dictionary<string, byte[]> { [Updates.ReleasesUrl] = System.Text.Encoding.UTF8.GetBytes(releases),
            [download + name] = setup, [download + name + ".sig"] = System.Text.Encoding.ASCII.GetBytes(signature),
            [previousDownload + previousName] = previousSetup, [previousDownload + previousName + ".sig"] = System.Text.Encoding.ASCII.GetBytes(previousSignature) }, download + name);
        var notesPath = Path.Combine(Directory.CreateDirectory(Path.Combine(root, "release-notes")).FullName, "RELEASE_NOTES.md");
        File.WriteAllText(notesPath, $"# {current.Short}{(current.Suffix.Length > 0 ? " " + current.Suffix : "")}\n\n## Added\n\n- **Fixture notes** for this version, <b>not markup</b>.\n\n## Fixed\n\n- Two\n\n# 0.4.0 preview\n\nOlder notes that must not show.\n");
        new AppSettingsStore(stateRoot).Save(new(true, "0.4.0-preview"));
        return (new Updates(stateRoot, handler, publicKeyPem: key.ExportSubjectPublicKeyInfoPem(), downloadRoot: Path.Combine(root, "update-downloads")), notesPath, next, handler);
    }

    /// <summary>The project's notices as the app fetches them, served without network and signed with a throwaway key that
    /// replaces the release key for this run only: an info notice with a link, an important one for this version, a
    /// warning for an old version and an ended notice (neither may show), and one whose body is markup and whose link
    /// leaves the project (shown as text, without the link). The documentation views get no notices (404).</summary>
    private static (Notices Notices, UpdateFixtureHandler Handler) NoticesFixture(string stateRoot, bool serve)
    {
        using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
        var current = ReleaseVersion.Parse(ProductInfo.Version)!.Short;
        var feed = System.Text.Encoding.UTF8.GetBytes(JsonSerializer.Serialize(new
        {
            schema = 1,
            notices = new object[] {
                new { id = "fixture-info", severity = "info", title = "Fixture notice", body = "A short note.\nSecond line.", link = "https://github.com/NIGos/dcs-control/releases" },
                new { id = "fixture-old-app", severity = "warning", title = "Only for old versions", body = "Must not show.", filters = new { app = new { max = "0.1.0" } } },
                new { id = "fixture-ended", severity = "info", title = "Ended", body = "Must not show.", end = "2020-01-01T00:00:00Z" },
                new { id = "fixture-important", severity = "important", title = "Fixture important notice", body = "Stays while it matches.", filters = new { app = new { min = current, max = current } } },
                new { id = "fixture-hostile", severity = "info", title = "Markup <b>stays</b> text", body = "<img src=x onerror=\"window.noticeInjected=true\">", link = "https://example.invalid/" } },
            verifiedDcsBuilds = new[] { new { app = new { min = current, max = current }, builds = new[] { "2.9.32.30490" } } }
        }));
        var signature = System.Text.Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(feed, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
        var handler = new UpdateFixtureHandler(serve ? new Dictionary<string, byte[]> { [Notices.FeedUrl] = feed, [Notices.SignatureUrl] = signature } : new Dictionary<string, byte[]>(), "none");
        return (new Notices(stateRoot, handler, publicKeyPem: key.ExportSubjectPublicKeyInfoPem()), handler);
    }
}

/// <summary>The update check's network in the offline verification: fixed answers by URL, every request recorded. The
/// setup's first download arrives with one byte changed.</summary>
internal sealed class UpdateFixtureHandler(IReadOnlyDictionary<string, byte[]> answers, string alteredOnce) : HttpMessageHandler
{
    private int _altered;
    public System.Collections.Concurrent.ConcurrentQueue<string> Requests { get; } = new();
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        var url = request.RequestUri!.AbsoluteUri; Requests.Enqueue(url);
        if (!answers.TryGetValue(url, out var bytes)) return Task.FromResult(new HttpResponseMessage(System.Net.HttpStatusCode.NotFound));
        if (url == alteredOnce && Interlocked.Exchange(ref _altered, 1) == 0) { bytes = (byte[])bytes.Clone(); bytes[0] ^= 1; }
        return Task.FromResult(new HttpResponseMessage(System.Net.HttpStatusCode.OK) { Content = new ByteArrayContent(bytes) });
    }
}
