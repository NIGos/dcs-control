using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The project's signed notices (Notices) and the DCS build line on Home (DcsCompatibility, DcsBuild): the
/// signature, the filters, dismissal, offline, and the line from sample logs.</summary>
static class NoticesTests
{
    /// <summary>Fixed answers by URL; every request is recorded with its headers. Null bytes: the network is down.</summary>
    sealed class FeedHandler : HttpMessageHandler
    {
        public Dictionary<string, byte[]?> Answers { get; } = new();
        public List<HttpRequestMessage> Requests { get; } = [];
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancel)
        {
            Requests.Add(request);
            var url = request.RequestUri!.AbsoluteUri;
            if (!Answers.TryGetValue(url, out var bytes)) return Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound));
            if (bytes is null) throw new HttpRequestException("No such host is known.");
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(bytes) });
        }
    }

    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string workspace)
    {
        // Kept for the whole run: the tests run after Register returns.
        var key = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        var pem = key.ExportSubjectPublicKeyInfoPem();
        byte[] Sign(byte[] data) => Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(data, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
        byte[] Feed(params object[] notices) => Encoding.UTF8.GetBytes(JsonSerializer.Serialize(new { schema = 1, notices,
            verifiedDcsBuilds = new object[] { new { app = new { min = "0.7.5", max = "0.7.5" }, builds = new[] { "2.9.32.30490", "2.9.33" } } } }));
        object Info(string id, string title = "Note") => new { id, severity = "info", title, body = "Body." };
        string Root(string name) => Directory.CreateDirectory(Path.Combine(root, "notices", name)).FullName;
        NoticeContext Context(string app = "0.7.5-preview", string? dcs = "2.9.33.31054", string? route = "pimax", string[]? features = null, DateTimeOffset? now = null) =>
            new(app, dcs, route, features ?? ["engine", "frameGeneration"], now ?? new DateTimeOffset(2026, 12, 10, 12, 0, 0, TimeSpan.Zero));

        test("Notices: a feed with a valid signature is cached and read; the request is a plain GET with no header that identifies the PC", () =>
        {
            var handler = new FeedHandler(); var feed = Feed(Info("a"), Info("b"));
            handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Sign(feed);
            var notices = new Notices(Root("valid"), handler, publicKeyPem: pem);
            var read = notices.Refresh().GetAwaiter().GetResult();
            require(read is { Notices.Count: 2 } && read.Notices[0].Id == "a" && notices.Cached() is { Notices.Count: 2 }, "the signed feed is read and kept");
            require(File.ReadAllBytes(notices.CachePath).SequenceEqual(feed), "the cache holds the bytes as signed");
            require(handler.Requests.Select(r => r.RequestUri!.AbsoluteUri).SequenceEqual([Notices.FeedUrl, Notices.SignatureUrl]), "only the feed and its signature");
            require(handler.Requests.All(r => r.Method == HttpMethod.Get && r.Content is null && !r.Headers.Any() && r.RequestUri!.Query.Length == 0), "a plain GET: no header, no body, no query");
            require(Notices.FeedUrl.StartsWith("https://raw.githubusercontent.com/NIGos/dcs-control/main/docs/notices/", StringComparison.Ordinal), "the feed's address");
        });

        test("Notices: a tampered feed, a missing signature or a signature by another key is dropped and said once; the last verified copy stays", () =>
        {
            var handler = new FeedHandler(); var feed = Feed(Info("good")); var logged = new List<string>();
            var notices = new Notices(Root("tampered"), handler, publicKeyPem: pem, log: logged.Add);
            // Missing signature, nothing cached yet.
            handler.Answers[Notices.FeedUrl] = feed;
            require(notices.Refresh(force: true).GetAwaiter().GetResult() is null && !File.Exists(notices.CachePath), "no signature: nothing kept");
            // Tampered: one byte of the feed changed after signing.
            var tampered = (byte[])feed.Clone(); tampered[^3] ^= 0x20;
            handler.Answers[Notices.FeedUrl] = tampered; handler.Answers[Notices.SignatureUrl] = Sign(feed);
            require(notices.Refresh(force: true).GetAwaiter().GetResult() is null && notices.Refresh(force: true).GetAwaiter().GetResult() is null, "tampered: dropped");
            require(logged.Count(l => l.Contains("does not match", StringComparison.Ordinal)) == 1, "said once: " + string.Join(" | ", logged));
            // Signed by another key.
            using (var other = ECDsa.Create(ECCurve.NamedCurves.nistP256))
            {
                handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Encoding.ASCII.GetBytes(Convert.ToBase64String(other.SignData(feed, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
                require(notices.Refresh(force: true).GetAwaiter().GetResult() is null, "another key: dropped");
            }
            // A valid feed, then a tampered one: the valid copy stays.
            handler.Answers[Notices.SignatureUrl] = Sign(feed);
            require(notices.Refresh(force: true).GetAwaiter().GetResult() is { Notices: [{ Id: "good" }] }, "the valid feed is kept");
            handler.Answers[Notices.FeedUrl] = tampered;
            require(notices.Refresh(force: true).GetAwaiter().GetResult() is { Notices: [{ Id: "good" }] } && File.ReadAllBytes(notices.CachePath).SequenceEqual(feed), "the verified copy stays");
            require(notices.LastCheck() is { Error: { } error } && error.Contains("dropped", StringComparison.Ordinal), "the check records why");
            // The cache changed on disk: not used.
            var cached = File.ReadAllBytes(notices.CachePath); cached[^3] ^= 0x20; File.WriteAllBytes(notices.CachePath, cached);
            require(notices.Cached() is null, "a changed cache is not used");
            File.WriteAllText(notices.CacheSignaturePath, "not base64 !");
            require(notices.Cached() is null, "an unreadable signature is not used");
            require(notices.Verified(feed, []) is { } missing && missing.Contains("missing", StringComparison.Ordinal), "an empty signature is missing");
        });

        test("Notices: offline keeps the cached notices (or none), asks again after 30 minutes, and every 6 hours after a success", () =>
        {
            var handler = new FeedHandler(); var feed = Feed(Info("cached"));
            var now = new DateTimeOffset(2026, 12, 10, 8, 0, 0, TimeSpan.Zero);
            var notices = new Notices(Root("offline"), handler, () => now, pem);
            handler.Answers[Notices.FeedUrl] = null;
            require(notices.Refresh().GetAwaiter().GetResult() is null && notices.LastCheck() is { Error: not null }, "offline and nothing cached: no notices");
            var asked = handler.Requests.Count;
            now = now.AddMinutes(20); notices.Refresh().GetAwaiter().GetResult();
            require(handler.Requests.Count == asked, "not asked again within 30 minutes of a failure");
            handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Sign(feed);
            now = now.AddMinutes(11);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices: [{ Id: "cached" }] } && notices.LastCheck() is { Error: null }, "asked again after 30 minutes");
            asked = handler.Requests.Count;
            handler.Answers[Notices.FeedUrl] = null;
            now = now.AddHours(5);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices: [{ Id: "cached" }] } && handler.Requests.Count == asked, "within 6 hours: the cache, no request");
            now = now.AddHours(1.1);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices: [{ Id: "cached" }] } && handler.Requests.Count == asked + 1, "after 6 hours: asked, offline, the cache stays");
            // A new start without any network: the cache alone.
            require(new Notices(Root("offline"), new FeedHandler(), () => now, pem).Cached() is { Notices: [{ Id: "cached" }] }, "the cache works with no network at all");
        });

        test("Notices: the feed reader keeps well-formed notices only, drops links outside the project, and reads the verified builds", () =>
        {
            var feed = Notices.Parse(Encoding.UTF8.GetBytes(JsonSerializer.Serialize(new
            {
                schema = 1, future = new { field = true },
                notices = new object[]
                {
                    new { id = "ok", severity = "Warning", title = " Title ", body = "Line one.\nLine two.", link = "https://github.com/NIGos/dcs-control/releases/tag/v0.7.6-preview", extra = 1 },
                    new { id = "bad severity", severity = "info", title = "x" }, new { id = "sev", severity = "urgent", title = "x" }, new { id = "no-title", severity = "info", title = "" },
                    new { id = "bad-date", severity = "info", title = "x", start = "tomorrow" }, new { id = "bad-range", severity = "info", title = "x", filters = new { app = new { min = "seven" } } },
                    new { id = "bad-dcs", severity = "info", title = "x", filters = new { dcs = new { max = "2.9.x" } } },
                    new { id = "ok", severity = "info", title = "duplicate" },
                    new { id = "http", severity = "info", title = "x", link = "http://github.com/NIGos/dcs-control/releases" },
                    new { id = "other-repo", severity = "info", title = "x", link = "https://github.com/someone/else" },
                    new { id = "climb", severity = "info", title = "x", link = "https://github.com/NIGos/dcs-control/../../evil" },
                    new { id = "other-host", severity = "info", title = "x", link = "https://github.com.evil.example/NIGos/dcs-control/" },
                    new { id = "user", severity = "info", title = "x", link = "https://github.com/NIGos/dcs-control@evil.example/" },
                    new { id = "long", severity = "important", title = new string('t', 500), body = new string('b', 5000) },
                },
                verifiedDcsBuilds = new object[] { new { app = new { min = "0.7.5", max = "0.7.5" }, builds = new[] { "2.9.33.31054", "not a build" } }, new { app = new { min = "x" }, builds = new[] { "2.9.32" } } }
            })));
            require(string.Join(",", feed.Notices.Select(n => n.Id)) == "ok,http,other-repo,climb,other-host,user,long", "well-formed notices only: " + string.Join(",", feed.Notices.Select(n => n.Id)));
            var ok = feed.Notices[0];
            require(ok is { Severity: "warning", Title: "Title", Body: "Line one.\nLine two.", Link: "https://github.com/NIGos/dcs-control/releases/tag/v0.7.6-preview" }, "the notice as written, severity in lower case");
            require(feed.Notices.Skip(1).Take(5).All(n => n.Link is null), "links outside the project are dropped, the notices stay");
            require(feed.Notices[^1].Title.Length == 120 && feed.Notices[^1].Body.Length == 1200, "long text is cut");
            require(feed.Verified is [{ Builds: ["2.9.33.31054"] }], "verified builds: readable ranges and builds only");
            var threw = false; try { Notices.Parse(Encoding.UTF8.GetBytes("[1,2]")); } catch (JsonException) { threw = true; }
            require(threw, "a list is not a feed");
        });

        test("Notices: filters by app version range, DCS build range, dates, route and features", () =>
        {
            Notice N(NoticeFilters? f = null, DateTimeOffset? start = null, DateTimeOffset? end = null) => new("n", "info", "t", "b", null, start, end, f ?? new());
            var now = new DateTimeOffset(2026, 12, 10, 12, 0, 0, TimeSpan.Zero);
            require(Notices.Matches(N(), Context()), "no filter matches");
            // App versions: inclusive, the suffix ignored.
            require(Notices.Matches(N(new(App: new("0.7.5", "0.7.5"))), Context()) && Notices.Matches(N(new(App: new("0.7.0", null))), Context()) && Notices.Matches(N(new(App: new(null, "0.7.5-preview"))), Context()), "0.7.5-preview is in 0.7.5..0.7.5");
            require(!Notices.Matches(N(new(App: new("0.7.6", null))), Context()) && !Notices.Matches(N(new(App: new(null, "0.7.4"))), Context()), "outside the app range");
            // DCS builds: a bound with fewer parts covers every build that starts with it.
            require(Notices.Matches(N(new(Dcs: new("2.9.33", "2.9.33"))), Context()) && Notices.Matches(N(new(Dcs: new("2.9.33.31054", null))), Context()) && Notices.Matches(N(new(Dcs: new(null, "2.9"))), Context()), "2.9.33.31054 is in 2.9.33..2.9.33");
            require(!Notices.Matches(N(new(Dcs: new("2.9.34", null))), Context()) && !Notices.Matches(N(new(Dcs: new(null, "2.9.32"))), Context()) && !Notices.Matches(N(new(Dcs: new("2.9.33.31055", null))), Context()), "outside the DCS range");
            require(!Notices.Matches(N(new(Dcs: new("2.9.33", null))), Context(dcs: null)), "a DCS filter needs a known build");
            // Dates: start inclusive, end exclusive.
            require(Notices.Matches(N(start: now), Context(now: now)) && !Notices.Matches(N(start: now.AddSeconds(1)), Context(now: now)) && !Notices.Matches(N(end: now), Context(now: now)) && Notices.Matches(N(end: now.AddSeconds(1)), Context(now: now)), "start and end");
            // Route and features.
            require(Notices.Matches(N(new(Routes: ["SteamVR", "pimax"])), Context()) && !Notices.Matches(N(new(Routes: ["steamvr"])), Context()) && !Notices.Matches(N(new(Routes: ["pimax"])), Context(route: null)), "routes");
            require(Notices.Matches(N(new(Features: ["audio", "engine"])), Context()) && !Notices.Matches(N(new(Features: ["audio"])), Context()) && Notices.Matches(N(new(Features: [])), Context()), "features: any of them");
            require(Notices.RouteKey(new VrProfile()) == "pimax" && Notices.RouteKey(new VrProfile { Runtime = RuntimeKind.SboysSteamVr }) == "steamvr" && Notices.RouteKey(new VrProfile { Desktop = true }) == "desktop", "route names");
            require(Notices.Features(new VrProfile { EngineOptimizations = true, CpuBoost = true }) is var on && on.Contains("engine") && on.Contains("cpuBoost") && on.All(Notices.FeatureKeys.Contains), "features of a profile");
            // Verified builds for this app version.
            var feed = Notices.Parse(Feed());
            require(Notices.IsVerified(feed, "0.7.5-preview", "2.9.33.31054") && Notices.IsVerified(feed, "0.7.5", "2.9.32.30490") && !Notices.IsVerified(feed, "0.7.5", "2.9.34.1") && !Notices.IsVerified(feed, "0.7.6", "2.9.33.31054") && !Notices.IsVerified(null, "0.7.5", "2.9.33.31054") && !Notices.IsVerified(feed, "0.7.5", null), "verified builds");
        });

        test("Notices: a closed notice stays closed after a restart; an important one stays while it matches; ordering", () =>
        {
            var state = Root("dismiss"); var store = new AppSettingsStore(state);
            store.Save(new AppSettings(CheckForUpdates: false, SkippedVersion: "0.7.4-preview"));
            var feed = Notices.Parse(Feed(Info("first"), new { id = "imp", severity = "important", title = "Important" }, new { id = "warn", severity = "warning", title = "Warning" }, Info("second")));
            require(string.Join(",", Notices.Select(feed, Context(), store.Load().DismissedNotices).Select(n => n.Id)) == "imp,warn,first,second", "important, warning, then info, each in the feed's order");
            Notices.Dismiss(store, "first"); Notices.Dismiss(store, "imp"); Notices.Dismiss(store, "first");
            var reloaded = new AppSettingsStore(state).Load();
            require(reloaded.DismissedNotices is ["imp", "first"] && reloaded is { CheckForUpdates: false, SkippedVersion: "0.7.4-preview", Notices: true }, "remembered once each, the other settings kept");
            require(string.Join(",", Notices.Select(feed, Context(), reloaded.DismissedNotices).Select(n => n.Id)) == "imp,warn,second", "the closed one stays closed, the important one stays");
            store.Save(reloaded with { Notices = false });
            require(new AppSettingsStore(state).Load() is { Notices: false, DismissedNotices.Count: 2 }, "the setting is kept");
            require(new AppSettingsStore(Root("fresh")).Load() is { Notices: true, DismissedNotices: null }, "on by default");
            var threw = false; try { Notices.Dismiss(store, "../x"); } catch (ArgumentException) { threw = true; }
            require(threw, "only notice ids are stored");
            for (var i = 0; i < 250; i++) Notices.Dismiss(store, "n" + i);
            require(store.Load().DismissedNotices is { Count: 200 } list && list[^1] == "n249", "the newest 200 are kept");
        });

        test("DCS build line: the builds in dcs.log, the module log and the fixture of 2.9.32", () =>
        {
            require(DcsBuild.FromDcsLog(["=== Log opened UTC 2026-12-09 19:40:00", "2026-12-09 19:40:01.000 INFO    EDCORE (Main): DCS/2.9.33.31054 (x86_64; MT; Windows NT 10.0.26300)"]) == "2.9.33.31054", "dcs.log");
            require(DcsBuild.FromModuleLog(["[19:40:02.000] env: DCS 2.9.33.31054 (dcs.log: x); CPU y"]) == "2.9.33.31054" && DcsBuild.FromModuleLog(["env: DCS ? ; CPU"]) is null, "module log");
            var fixture = Path.Combine(workspace, "tests", "DcsVr.Tests", "fixtures", "engine-2.9.32", "DcsQvCull.log.txt");
            require(DcsBuild.FromFile(fixture, moduleLog: true) == "2.9.32.30490", "the 2.9.32 fixture");
            require(DcsBuild.Installed(Path.Combine(root, "no-such-dcs.exe")) is null && DcsBuild.FromFile(null, false) is null, "nothing to read");
        });

        test("DCS build line from sample logs: all resolved, some refused, an unknown build, a build not flown yet", () =>
        {
            var sg = Root("sg"); var options = Path.Combine(sg, "DCS", "Config", "options.lua");
            var module = EngineOptimizations.ModuleDirectory(options);
            Directory.CreateDirectory(Path.GetDirectoryName(options)!); File.WriteAllText(options, "options={}");
            Directory.CreateDirectory(module); File.WriteAllText(Path.Combine(module, "DcsQvCull.dll"), "loader");
            Directory.CreateDirectory(Path.Combine(sg, "DCS", "Scripts", "Hooks")); File.WriteAllText(Path.Combine(sg, "DCS", "Scripts", "Hooks", "DcsQvCull.lua"), "hook");
            var log = Path.Combine(module, "DcsQvCull.log");
            string[] head = ["[19:40:02.000] loader: starting payload active_1.dll (generation 1)", "[19:40:02.100] env: DCS 2.9.33.31054 (dcs.log: DCS/2.9.33.31054 (x86_64; MT; Windows NT 10.0)); CPU x", "[19:40:03.000] scene: DCSScene at 0000"];
            EngineStatus Engine(params string[] lines) { File.WriteAllLines(log, [.. head, .. lines]); File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(1)); return EngineOptimizations.Read(options, null, dcsRunning: false); }
            string? Module() => DcsBuild.FromFile(log, moduleLog: true);
            // All resolved: no line.
            var resolved = Engine("[19:40:04.000] water skip status: on", "[19:40:05.000] billboard spread status: on");
            require(resolved.State == "loaded" && Module() == "2.9.33.31054" && DcsCompatibility.Assess("2.9.33.31054", "2.9.33.31054", Module(), resolved, verified: false) is null, "all resolved: nothing to say");
            // Some refused on this build: the count and what.
            var refused = Engine("[19:40:04.000] water skip status: off (unknown build: Visualizer.dll timestamp 0x6b127d20)", "[19:40:05.000] symbology: record render point NOT hooked (bytes differ)",
                "[19:40:06.000] frame start: Visualizer.dll is not an analysed build; off");
            var line = DcsCompatibility.Assess("2.9.33.31054", "2.9.33.31054", Module(), refused, verified: true);
            require(line is { Kind: "refused", Count: 3, Short: "2.9.33" } && line.Text == "DCS 2.9.33 detected. 3 engine optimizations could not find their code and are off; everything else works."
                && line.Parts.Any(p => p.Contains("Skip hidden water", StringComparison.Ordinal)) && line.Parts.Any(p => p.Contains("Sharp HUD", StringComparison.Ordinal)), "some refused: " + line?.Text);
            var one = Engine("[19:40:04.000] water skip status: off (unknown build: x)");
            require(DcsCompatibility.Assess(null, "2.9.33.31054", Module(), one, false)?.Text == "DCS 2.9.33 detected. 1 engine optimization could not find its code and is off; everything else works.", "one, from the logs alone");
            // DCS updated since: the module's warnings are of the old build and do not count; the new build has not started.
            require(DcsCompatibility.Assess("2.9.34.40000", "2.9.33.31054", Module(), refused, verified: false) is { Kind: "unchecked", Count: 0, Build: "2.9.34.40000" } u
                && u.Text == "DCS 2.9.34 has not been checked with this version of DCS Control yet.", "an unknown build before a flight");
            require(DcsCompatibility.Assess("2.9.34.40000", "2.9.33.31054", Module(), refused, verified: true) is null, "listed as checked by the notices: no line");
            require(DcsCompatibility.Assess("2.9.34.40000", null, null, null, verified: false) is { Kind: "unchecked" }, "no flight recorded: not checked yet");
            require(DcsCompatibility.Assess("2.9.33.31054", "2.9.33.31054", null, null, verified: false) is null && DcsCompatibility.Assess(null, null, null, refused, false) is null, "flown without the module, or no build known: nothing");
            // An unknown build that did start: the module's own lines say what stayed off.
            var unknown = Engine("[19:40:06.000] frame start: Visualizer.dll is not an analysed build; off", "[19:40:07.000] view profile: Visualizer.dll is not an analysed build; off");
            require(DcsCompatibility.Assess("2.9.33.31054", "2.9.33.31054", Module(), unknown, verified: false) is { Kind: "refused", Count: 1 }, "an unknown build after a flight: what the logs say");
            // The CPU optimizations count part by part.
            var cpu = resolved with { VersionWarnings = ["Some CPU optimizations are off: DCS Control has not checked them on this DCS version. DCS runs that code as usual.", "Skip hidden water is off."],
                CpuOpt = [new("Faster asset decompression", "off", "not checked on this DCS version", true), new("Faster ground vehicle routes", "off", "not checked on this DCS version", true), new("Reduce sound update frequency", "on", null)] };
            require(DcsCompatibility.Assess("2.9.33.31054", "2.9.33.31054", null, cpu, false) is { Count: 3 } c && c.Parts.Any(p => p.StartsWith("Faster asset decompression is off", StringComparison.Ordinal)) && !c.Parts.Any(p => p.StartsWith("Some CPU", StringComparison.Ordinal)), "CPU optimizations one by one");
        });

        test("Notices: the sample feed in docs/notices parses, links stay in the project, and any signature next to it verifies with the release key", () =>
        {
            var path = Path.Combine(workspace, "docs", "notices", "notices.json");
            require(File.Exists(path), "docs/notices/notices.json is in the repository");
            var bytes = File.ReadAllBytes(path);
            var feed = Notices.Parse(bytes);
            using var raw = JsonDocument.Parse(bytes);
            var written = raw.RootElement.TryGetProperty("notices", out var list) ? list.GetArrayLength() : 0;
            require(feed.Notices.Count == written, "every notice in docs/notices/notices.json is well formed");
            require(raw.RootElement.GetProperty("notices").EnumerateArray().All(n => !n.TryGetProperty("link", out var l) || Notices.AllowedLink(l.GetString()!)), "every link stays in the project");
            if (File.Exists(path + ".sig")) require(new Notices(Root("repo")).Verified(bytes, File.ReadAllBytes(path + ".sig")) is null, "the committed signature verifies with the release key");
        });

        // ---- Replay and age (audit 2026-12-12, 02 F3 / 06 finding 4) ----
        byte[] Issued(string? issued, params object[] notices) => Encoding.UTF8.GetBytes(issued is null
            ? JsonSerializer.Serialize(new { schema = 1, notices, verifiedDcsBuilds = Array.Empty<object>() })
            : JsonSerializer.Serialize(new { schema = 1, issued, notices, verifiedDcsBuilds = Array.Empty<object>() }));
        object Important(string id, string title) => new { id, severity = "important", title, body = "Body." };

        test("Notices replay: an earlier signed feed never replaces a newer one, from GitHub or put into the cache", () =>
        {
            var handler = new FeedHandler(); var logged = new List<string>();
            var now = new DateTimeOffset(2026, 12, 12, 18, 30, 0, TimeSpan.Zero);
            var notices = new Notices(Root("replay"), handler, () => now, pem, logged.Add);
            void Serve(byte[] feed) { handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Sign(feed); }
            NoticeFeed? Ask() => notices.Refresh(force: true).GetAwaiter().GetResult();
            // Last month's pair (in git history for ever) and today's, which warns about a DCS build.
            var november = Issued("2026-11-20T21:14:05Z", Info("welcome-075"));
            var today = Issued("2026-12-12T17:02:41Z", Important("dcs-2934-engine", "Engine Optimizations and DCS 2.9.34"));
            Serve(today);
            var at = new DateTimeOffset(2026, 12, 12, 17, 2, 41, TimeSpan.Zero);
            require(Ask() is { Issued: { } read, Notices: [{ Id: "dcs-2934-engine" }] } && read == at, "today's feed is kept with its issue time");
            require(notices.LastCheck() is { Error: null, Issued: { } mark, FetchedAt: { } fetched } && mark == at && fetched == now, "the record holds the issue time and the fetch");
            // GitHub (or whoever answers for it) serves last month's pair: it verifies, and it is dropped.
            Serve(november);
            require(Ask() is { Notices: [{ Id: "dcs-2934-engine" }] } && File.ReadAllBytes(notices.CachePath).SequenceEqual(today), "the older signed feed is dropped, the warning stays");
            require(notices.LastCheck() is { Error: { } error, Issued: { } kept } && error.Contains("older than the copy already here", StringComparison.Ordinal) && kept == at, "the check says why: " + notices.LastCheck()?.Error);
            require(logged.Count(l => l.Contains("older than the copy", StringComparison.Ordinal)) == 1, "said once in the log");
            // A pair signed before the field existed is an earlier one too.
            Serve(Issued(null, Info("old-format")));
            require(Ask() is { Notices: [{ Id: "dcs-2934-engine" }] }, "a feed without an issue time does not replace one with it");
            // The same feed again, and a newer one, are read as usual.
            Serve(today);
            require(Ask() is { Notices: [{ Id: "dcs-2934-engine" }] } && notices.LastCheck() is { Error: null }, "the same feed again is fine");
            var later = Issued("2026-12-12T17:02:42Z", Info("dcs-2934-ok"));
            Serve(later); now = now.AddHours(7);
            require(Ask() is { Notices: [{ Id: "dcs-2934-ok" }] } && notices.LastCheck() is { Issued: { } newer, FetchedAt: { } then } && newer == at.AddSeconds(1) && then == now, "one second newer replaces it");
            // The record is gone (deleted by hand): the saved copy's own issue time still holds the line.
            File.Delete(notices.CheckPath); Serve(today);
            require(Ask() is { Notices: [{ Id: "dcs-2934-ok" }] } && File.ReadAllBytes(notices.CachePath).SequenceEqual(later), "without the record, the saved copy decides");
            // The older pair copied over the cache files: it verifies, and it is not shown.
            Serve(later); Ask();
            File.WriteAllBytes(notices.CachePath, november); File.WriteAllBytes(notices.CacheSignaturePath, Sign(november));
            require(notices.Cached() is null && new Notices(Root("replay"), new FeedHandler(), () => now, pem).Cached() is null, "an older pair in the cache is not used");
            // The next answer from GitHub puts the current feed back.
            require(Ask() is { Notices: [{ Id: "dcs-2934-ok" }] }, "the next fetch restores the current feed");
        });

        test("Notices replay: feeds signed before the issue time existed keep working until one with it is read", () =>
        {
            var handler = new FeedHandler(); var now = new DateTimeOffset(2026, 12, 12, 18, 30, 0, TimeSpan.Zero);
            var notices = new Notices(Root("replay-legacy"), handler, () => now, pem);
            void Serve(byte[] feed) { handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Sign(feed); }
            NoticeFeed? Ask() => notices.Refresh(force: true).GetAwaiter().GetResult();
            Serve(Feed(Info("first")));
            require(Ask() is { Issued: null, Notices: [{ Id: "first" }] } && notices.LastCheck() is { Error: null, Issued: null }, "no issue time: read as before");
            Serve(Feed(Info("second")));
            require(Ask() is { Notices: [{ Id: "second" }] }, "another one without it replaces it, as 0.7.6 does");
            // A check.json written by 0.7.6 (two fields) is read, and the cache it describes is shown.
            File.WriteAllText(notices.CheckPath, "{\"checkedAt\":\"2026-12-12T18:30:00+00:00\",\"error\":null}");
            require(notices.LastCheck() is { FetchedAt: null, Issued: null } && notices.Cached() is { Notices: [{ Id: "second" }] }, "0.7.6's record");
            Serve(Issued("2026-12-13T08:00:00+01:00", Info("third")));
            require(Ask() is { Issued: { } at, Notices: [{ Id: "third" }] } && at.UtcDateTime == new DateTime(2026, 12, 13, 7, 0, 0, DateTimeKind.Utc), "the first feed with an issue time is taken (read as UTC)");
            Serve(Feed(Info("second")));
            require(Ask() is { Notices: [{ Id: "third" }] }, "from then on a feed without it is dropped");
            // An issue time that is not a date: not a feed (the signer never writes one).
            var threw = false; try { Notices.Parse(Encoding.UTF8.GetBytes("{\"schema\":1,\"issued\":\"last tuesday\",\"notices\":[]}")); } catch (JsonException) { threw = true; }
            var number = false; try { Notices.Parse(Encoding.UTF8.GetBytes("{\"schema\":1,\"issued\":20261212,\"notices\":[]}")); } catch (JsonException) { number = true; }
            require(threw && number && Notices.Parse(Encoding.UTF8.GetBytes("{\"schema\":1,\"notices\":[]}")).Issued is null, "an unreadable issue time is refused; none is fine");
        });

        test("Notices age: the saved copy is shown for 30 days after the last feed GitHub gave, then not until GitHub answers again", () =>
        {
            var handler = new FeedHandler(); var logged = new List<string>();
            var start = new DateTimeOffset(2026, 12, 12, 18, 30, 0, TimeSpan.Zero); var now = start;
            var notices = new Notices(Root("age"), handler, () => now, pem, logged.Add);
            var feed = Issued("2026-12-12T17:02:41Z", Important("dcs-2934-engine", "Engine Optimizations and DCS 2.9.34"));
            handler.Answers[Notices.FeedUrl] = feed; handler.Answers[Notices.SignatureUrl] = Sign(feed);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices.Count: 1 }, "read");
            // The address stops answering (blocked, the repository renamed): failed checks do not move the date.
            handler.Answers[Notices.FeedUrl] = null;
            now = start.AddDays(29).AddHours(23);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices.Count: 1 } && notices.LastCheck() is { Error: not null, FetchedAt: { } fetched } && fetched == start, "29 days offline: still shown");
            now = start.AddDays(30).AddMinutes(1);
            require(notices.Refresh().GetAwaiter().GetResult() is null && notices.Cached() is null, "past 30 days: no notices rather than stale ones");
            require(logged.Count(l => l.Contains("30 days", StringComparison.Ordinal)) == 1, "said once: " + string.Join(" | ", logged));
            require(File.Exists(notices.CachePath), "the copy stays on disk (its issue time still guards against an older feed)");
            // GitHub answers again with the same feed: shown again.
            handler.Answers[Notices.FeedUrl] = feed; now = now.AddMinutes(31);
            require(notices.Refresh().GetAwaiter().GetResult() is { Notices.Count: 1 } && notices.LastCheck() is { FetchedAt: { } again } && again == now, "a new answer shows it again");
            // A PC whose clock went back: not expired.
            now = start.AddYears(-1);
            require(notices.Cached() is { Notices.Count: 1 }, "a clock set back does not hide the notices");
        });
    }
}
