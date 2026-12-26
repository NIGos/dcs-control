using System.Diagnostics;
using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// Notices and the DCS build line on Home: answered outside the command lock (the feed waits up to 10 s).
internal sealed partial class WebBridge
{
    private Task<string>? NoticesRequest(string json)
    {
        if (json.Length > 1024 || !json.Contains("\"notices", StringComparison.Ordinal)) return null;
        string? id = null, action; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            action = doc.RootElement.GetProperty("action").GetString();
            if (action is not ("notices" or "noticesDismiss" or "noticesSettings" or "noticesOpen")) return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.TryGetProperty("data", out var d) ? d.Clone() : default;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return Task.FromResult(JsonData.Serialize(new { id, ok = false, error = e.Message })); }
        string? Field(string name) => data.ValueKind == JsonValueKind.Object && data.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
        return Answer();
        async Task<string> Answer()
        {
            try
            {
                switch (action)
                {
                    case "noticesDismiss":
                        // An important notice stays while it matches: only the others are remembered as closed.
                        if (Field("notice") is not { } dismiss || !_shownNotices.TryGetValue(dismiss, out var closed) || closed.Severity == "important") throw new InvalidOperationException("This notice cannot be closed.");
                        Notices.Dismiss(Settings, dismiss);
                        break;
                    case "noticesSettings":
                        var on = data.ValueKind == JsonValueKind.Object && data.TryGetProperty("on", out var o) && o.ValueKind == JsonValueKind.True;
                        Settings.Update(s => s with { Notices = on });
                        break;
                    case "noticesOpen":
                        if (Field("notice") is not { } open || !_shownNotices.TryGetValue(open, out var notice) || notice.Link is not { } link || !Notices.AllowedLink(link)) throw new InvalidOperationException("This notice has no link.");
                        EnsureInteractive();
                        using (FlightPriority.App.Start(new ProcessStartInfo(link) { UseShellExecute = true })) { }
                        return Reply(id, new { });
                }
                return Reply(id, await NoticesView());
            }
            catch (Exception e)
            {
                if (e is not (IOException or InvalidOperationException or UnauthorizedAccessException or ArgumentException or System.ComponentModel.Win32Exception)) AppLog.Error("Notices", e);
                return JsonData.Serialize(new { id, ok = false, error = e.Message });
            }
        }
    }
    /// <summary>The notices that match this PC (none while they are off), and the line about the installed DCS build: what
    /// the last DCS start on it logged, or, before one, whether the notices list it as checked. Nothing while DCS runs:
    /// the line is about a finished session.</summary>
    private async Task<object> NoticesView()
    {
        var settings = Settings.Load();
        var feed = settings.Notices ? await _notices.Refresh() : null;
        return await Task.Run(() =>
        {
            var applied = service.ReadAppliedProfile();
            var options = EngineOptionsPath();
            var installed = DcsBuild.Installed(applied?.Executable ?? _dcs ?? _inventory.DcsExecutable);
            var session = DcsBuild.FromFile(DcsLogPath(options), moduleLog: false);
            var context = new NoticeContext(ProductInfo.Version, installed ?? session, applied is null ? null : Notices.RouteKey(applied.Profile),
                applied is null ? [] : Notices.Features(applied.Profile), DateTimeOffset.UtcNow);
            var shown = Notices.Select(feed, context, settings.DismissedNotices);
            _shownNotices = shown.ToDictionary(n => n.Id);
            DcsCompatibility? compat = null;
            var running = DcsRunning();
            if (!running)
            {
                var module = options is null ? null : EngineOptimizations.ModuleDirectory(options);
                var moduleBuild = module is null ? null : DcsBuild.FromFile(EngineOptimizations.ModuleLog(module), moduleLog: true);
                var engine = options is null ? null : EngineOptimizations.Read(options, DcsLogPath(options), false, EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), options));
                compat = DcsCompatibility.Assess(installed, session, moduleBuild, engine, Notices.IsVerified(feed, ProductInfo.Version, installed ?? session));
            }
            return (object)new
            {
                enabled = settings.Notices, checkedAt = settings.Notices ? _notices.LastCheck()?.CheckedAt : null, dcsRunning = running,
                notices = shown.Select(n => new { id = n.Id, severity = n.Severity, title = n.Title, body = n.Body, link = n.Link is not null, dismissible = n.Severity != "important" }),
                compat = compat is null ? null : new { kind = compat.Kind, build = compat.Build, @short = compat.Short, text = compat.Text, count = compat.Count, parts = compat.Parts }
            };
        });
    }
}
