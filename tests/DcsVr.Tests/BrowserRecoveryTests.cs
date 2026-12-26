using DcsVr.Core;
using static DcsVr.Tests.Suite;

namespace DcsVr.Tests;

/// <summary>The app's page after its browser ended (WebView2's ProcessFailed, told here by the test).</summary>
internal static class BrowserRecoveryTests
{
    /// <summary>A window with a page, whose browser ends when the test says so.</summary>
    private sealed class Window
    {
        public readonly List<string> Did = [];
        public DateTimeOffset Now = new(2026, 12, 26, 12, 0, 0, TimeSpan.Zero);
        public bool Shown = true;
        public Action? OnReload; public Func<Task>? OnRebuild;
        public readonly BrowserRecovery Recovery;
        public Window() => Recovery = new(() => Shown, () => { Did.Add("reload"); OnReload?.Invoke(); }, () => { Did.Add("rebuild"); return OnRebuild?.Invoke() ?? Task.CompletedTask; },
            () => Did.Add("message"), _ => { }, () => Now) { Pause = TimeSpan.Zero };
        public string Saw { get { var did = string.Join(" ", Did); Did.Clear(); return did; } }
    }
    private static void End(this Window window, BrowserEnd end) => window.Recovery.Ended(end).GetAwaiter().GetResult();

    public static void Register()
    {
        Test("The app's page comes back when its process or its whole browser ends, and stops with one message when it ends again at once", () =>
        {
            var window = new Window();
            window.End(BrowserEnd.Page); Require(window.Saw == "reload", "a page alone is loaded again");
            window.End(BrowserEnd.Browser); Require(window.Saw == "rebuild", "a browser is made again");
            // Hours of flying later it is no loop.
            for (var i = 0; i < 5; i++) { window.Now += TimeSpan.FromHours(1); window.End(BrowserEnd.Page); }
            Require(window.Saw == "reload reload reload reload reload", "each one on its own");
            window.Now += TimeSpan.FromHours(1);
            for (var i = 0; i < 6; i++) window.End(BrowserEnd.Page);
            Require(window.Saw is "reload reload reload message", "three times within a minute, then the message, once");
        });
        Test("The app's page: a new browser that cannot start or ends while it starts is tried again, up to the message", () =>
        {
            var window = new Window(); var fails = 1;
            window.OnRebuild = () => fails-- > 0 ? Task.FromException(new InvalidOperationException("The browser ended.")) : Task.CompletedTask;
            window.End(BrowserEnd.Browser); Require(window.Saw == "rebuild rebuild", "the second try");
            // The page's process and its browser end together: the reload finds no browser.
            window.Now += TimeSpan.FromHours(1); window.OnRebuild = null; window.OnReload = () => throw new InvalidOperationException("The browser ended.");
            window.End(BrowserEnd.Page); Require(window.Saw == "reload rebuild", "a browser in place of the reload");
            window.Now += TimeSpan.FromHours(1); var again = true;
            window.OnRebuild = () => { if (again) { again = false; window.End(BrowserEnd.Browser); } return Task.CompletedTask; };
            window.End(BrowserEnd.Browser); Require(window.Saw == "rebuild rebuild", "one that ends while it starts");
            window.Now += TimeSpan.FromHours(1); window.OnRebuild = () => Task.FromException(new InvalidOperationException("No."));
            window.End(BrowserEnd.Browser); Require(window.Saw == "rebuild rebuild rebuild message", "never for ever");
        });
        Test("The app's page: what ended while the window is minimised comes back when it is shown, and never once it is closed", () =>
        {
            var window = new Window { Shown = false };
            window.End(BrowserEnd.Page); window.End(BrowserEnd.Browser); window.End(BrowserEnd.Page);
            Require(window.Saw == "", "nothing runs in flight");
            window.Shown = true; window.Recovery.Recover().GetAwaiter().GetResult(); Require(window.Saw == "rebuild", "once, for the worse of them");
            window.Recovery.Recover().GetAwaiter().GetResult(); Require(window.Saw == "", "nothing ended: nothing to do");
            window.Shown = false; window.End(BrowserEnd.Browser); Require(window.Saw == "", "closed");
        });
    }
}
