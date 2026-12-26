using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows.Interop;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;

namespace DcsVr.App;

internal static partial class WebVerification
{
    /// <summary>The main window's browser when its page or the whole browser ends, while the window is shown and while it is
    /// minimised: the page comes back by itself with the last edit it told the bridge, and that edit is on disk although the
    /// page never saved it. A page made while the window is being minimised sleeps like any other.</summary>
    private static async Task BrowserEnds(string root, string arguments, InventorySnapshot inventory, FlightSources flight, string links, Action<string> log)
    {
        var state = Path.Combine(root, "state");
        var update = UpdateFixture(Path.Combine(root, "updates"), state);
        var drafts = new DraftStore(state);
        drafts.Save(new VrProfile { FrameGen = FrameGeneration.Off, QuadViews = QuadProvider.None }, inventory.DcsExecutable, inventory.OptionsPath);
        var bridge = new WebBridge(new ControlService(AppContext.BaseDirectory, state), capture: (_, _) => inventory, offline: true, flightSources: (_, _) => flight,
            updates: update.Updates, releaseNotesPath: update.NotesPath, linksPath: links, notices: NoticesFixture(state, serve: false).Notices);
        using var source = new HwndSource(new HwndSourceParameters("DCS Control offline browser check") { Width = 900, Height = 700, WindowStyle = unchecked((int)0x80000000), PositionX = -32000, PositionY = -32000 });
        var gaveUp = false; var browser = new AppBrowser(() => gaveUp = true); source.RootVisual = browser;
        try
        {
            await browser.Start(Path.Combine(root, "browser"), arguments);
            await browser.Show(bridge);
            await Shows(FrameGeneration.Off, "it was opened");
            await Edit(FrameGeneration.Nvidia);
            _ = browser.Core!.CallDevToolsProtocolMethodAsync("Page.crash", "{}").ContinueWith(crash => crash.Exception, TaskScheduler.Default); // never answered
            await Shows(FrameGeneration.Nvidia, "its process ended");
            // Minimised: the page alone ends, its browser lives on.
            await Edit(FrameGeneration.Off);
            await browser.Minimised(true);
            await Ended(CoreWebView2ProcessFailedKind.RenderProcessExited, core => core.Environment.GetProcessInfos().Where(p => p.Kind == CoreWebView2ProcessKind.Renderer).Select(p => p.ProcessId));
            await browser.Minimised(false);
            await Shows(FrameGeneration.Off, "its process ended while the window was minimised");
            // Minimised: the whole browser ends.
            await Edit(FrameGeneration.Nvidia);
            await browser.Minimised(true);
            await Ended(CoreWebView2ProcessFailedKind.BrowserProcessExited, core => [(int)core.BrowserProcessId]);
            if (browser.Core is not null) throw new IOException("A new browser started while the window was minimised.");
            await browser.Minimised(false);
            await Shows(FrameGeneration.Nvidia, "the browser ended");
            if (gaveUp) throw new IOException("The browser was given up although it came back.");
        }
        finally { browser.Close(); }

        // Minimised while the new browser is still being made. On a browser of its own: no more than three ends count.
        browser = new AppBrowser(() => gaveUp = true); source.RootVisual = browser;
        try
        {
            await browser.Start(Path.Combine(root, "browser"), arguments);
            await browser.Show(bridge);
            await Shows(FrameGeneration.Nvidia, "it was opened again");
            await Edit(FrameGeneration.Off);
            var before = browser.Child;
            await Ended(CoreWebView2ProcessFailedKind.BrowserProcessExited, core => [(int)core.BrowserProcessId]);
            for (var watch = Stopwatch.StartNew(); browser.Child == before; await Task.Delay(10))
                if (watch.Elapsed > TimeSpan.FromSeconds(30)) throw new IOException("No new browser was made.");
            await browser.Minimised(true);
            for (var watch = Stopwatch.StartNew(); !Sleeps(); await Task.Delay(100))
                if (watch.Elapsed > TimeSpan.FromSeconds(30)) throw new IOException("A page made while the window was minimised stays awake.");
            await browser.Minimised(false);
            await Shows(FrameGeneration.Off, "it was made while the window was minimised");
            if (gaveUp) throw new IOException("The browser was given up although it came back.");
            log("Browser: the page comes back with its edits after its process or the whole browser ended, shown and minimised, and sleeps when it was made for a minimised window");
        }
        finally { browser.Close(); }

        async Task Ended(CoreWebView2ProcessFailedKind kind, Func<CoreWebView2, IEnumerable<int>> pids)
        {
            var told = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            browser.Core!.ProcessFailed += (_, e) => { if (e.ProcessFailedKind == kind) told.TrySetResult(); };
            foreach (var pid in pids(browser.Core!).ToArray()) { using var process = Process.GetProcessById(pid); process.Kill(); }
            await told.Task.WaitAsync(TimeSpan.FromSeconds(20));
        }
        bool Sleeps() { try { return browser.Core?.IsSuspended == true; } catch (Exception e) when (e is InvalidOperationException or COMException) { return false; } }
        async Task Edit(FrameGeneration value)
        {
            var reply = await bridge.Handle(JsonData.Serialize(new { id = "edit", action = "changed", data = new { profile = new VrProfile { FrameGen = value, QuadViews = QuadProvider.None }, dcs = inventory.DcsExecutable, options = inventory.OptionsPath } }));
            using var answer = JsonDocument.Parse(reply);
            if (!answer.RootElement.GetProperty("ok").GetBoolean()) throw new IOException("The edit was refused: " + reply);
        }
        async Task Shows(FrameGeneration value, string after)
        {
            for (var watch = Stopwatch.StartNew(); watch.Elapsed < TimeSpan.FromSeconds(30); await Task.Delay(100))
                try
                {
                    if (browser.Core is not { } core || await core.ExecuteScriptAsync("window.dcsUi?.draft?.().profile?.frameGen").WaitAsync(TimeSpan.FromSeconds(2)) != $"\"{value}\"") continue;
                    if (drafts.Load()?.Profile.FrameGen != value) throw new IOException($"The page came back after {after}, but its last edit was not saved.");
                    return;
                }
                catch (Exception e) when (e is InvalidOperationException or COMException or TimeoutException) { /* Between two browsers. */ }
            throw new IOException($"The page does not show its settings after {after}.");
        }
    }
}
