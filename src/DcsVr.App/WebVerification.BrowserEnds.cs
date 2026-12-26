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
    /// <summary>The main window's browser when its page ends, and when the whole browser ends while the window is minimised:
    /// the page comes back by itself with the last edit it told the bridge, and that edit is on disk although the page never
    /// saved it.</summary>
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
            await Edit(FrameGeneration.Off);
            await browser.Minimised(true);
            var ended = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            browser.Core!.ProcessFailed += (_, e) => { if (e.ProcessFailedKind == CoreWebView2ProcessFailedKind.BrowserProcessExited) ended.TrySetResult(); };
            using (var process = Process.GetProcessById((int)browser.Core!.BrowserProcessId)) process.Kill();
            await ended.Task.WaitAsync(TimeSpan.FromSeconds(20));
            if (browser.Core is not null) throw new IOException("A new browser started while the window was minimised.");
            await browser.Minimised(false);
            await Shows(FrameGeneration.Off, "the browser ended");
            if (gaveUp) throw new IOException("The browser was given up although it came back.");
            log("Browser: the page comes back with its edits after its process ended, and after the whole browser ended while minimised");
        }
        finally { browser.Close(); }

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
