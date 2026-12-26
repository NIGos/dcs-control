using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace DcsVr.App;

/// <summary>The browser in the main window: the page, asleep while the window is minimised and small while DCS runs. When
/// the page or the whole browser ends (short of memory, a driver, ended by hand), it comes back by itself
/// (<see cref="BrowserRecovery"/>): the settings are the bridge's, so nothing but the page is lost.</summary>
internal sealed class AppBrowser : Border
{
    private readonly BrowserRecovery _recovery;
    private WebView2 _view = View();
    private string _folder = "", _arguments = "";
    private WebBridge? _bridge;
    private bool _minimised, _dcsRuns, _closed;

    /// <param name="gaveUp">The browser ended again and again: the window says so. The settings are saved.</param>
    public AppBrowser(Action gaveUp)
    {
        Child = _view;
        _recovery = new(() => !_minimised && !_closed, () => _view.Reload(), Rebuild, () => { Close(); gaveUp(); }, AppLog.Info);
    }
    private static WebView2 View() => new() { DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 38, 38, 38) };

    /// <summary>The browser's settings and processes; the manual's window uses the same ones.</summary>
    public CoreWebView2Environment? Environment { get; private set; }
    /// <summary>The page's browser; null until <see cref="Start"/> is done, and once it has ended.</summary>
    public CoreWebView2? Core { get { try { return _view.CoreWebView2; } catch (Exception e) when (e is InvalidOperationException or COMException) { return null; } } }

    /// <param name="folder">The browser's own data.</param>
    public async Task Start(string folder, string arguments = WebHost.BrowserArguments)
    {
        (_folder, _arguments) = (folder, arguments);
        // Composited in software: the page is plain text and controls, and the browser's GPU process otherwise keeps
        // graphics memory on the card DCS renders with (offline check 2026-11-29, the web smoke at 1320 x 920:
        // 488 MB dedicated with GPU compositing, 13 MB without; all 619 interface checks pass either way).
        Environment = await CoreWebView2Environment.CreateAsync(null, folder, new CoreWebView2EnvironmentOptions(arguments));
        await _view.EnsureCoreWebView2Async(Environment);
        _view.CoreWebView2.Settings.IsNonClientRegionSupportEnabled = true;
    }

    public async Task Show(WebBridge bridge)
    {
        var view = _view; var core = view.CoreWebView2; _bridge = bridge;
        await WebHost.ConfigureAsync(core, bridge);
        // A window minimised while its browser was being made: there was nothing to put to sleep yet.
        core.NavigationCompleted += async (_, _) => { if (_minimised && view == _view) await Sleep(true); };
        core.Navigate(WebHost.Address);
        // Later, on the window's thread: the browser must not be taken away inside its own event.
        core.ProcessFailed += (_, e) => { var (kind, reason, code) = (e.ProcessFailedKind, e.Reason, e.ExitCode); Dispatcher.BeginInvoke(() => { if (view == _view) Ended(kind, reason, code); }); };
    }

    /// <summary>A browser process ended. Its GPU, network and other helpers come back by themselves, and a page that does
    /// not answer for a while is only busy.</summary>
    private void Ended(CoreWebView2ProcessFailedKind kind, CoreWebView2ProcessFailedReason reason, int code)
    {
        if (_closed || kind == CoreWebView2ProcessFailedKind.RenderProcessUnresponsive) return;
        AppLog.Info($"Browser: {kind}, {reason}, exit code {code}.");
        if (kind is not (CoreWebView2ProcessFailedKind.RenderProcessExited or CoreWebView2ProcessFailedKind.BrowserProcessExited)) return;
        _ = _bridge!.KeepDraft();
        _ = _recovery.Ended(kind == CoreWebView2ProcessFailedKind.BrowserProcessExited ? BrowserEnd.Browser : BrowserEnd.Page);
    }

    /// <summary>A new browser on the same bridge, so the page shows what it showed.</summary>
    private async Task Rebuild()
    {
        // The new processes start at the app's own priority, which is lower while DCS runs: they start at the normal one, or
        // nothing would raise them after the flight.
        if (_dcsRuns) FlightPriority.App.Set(false);
        try
        {
            _view.Dispose();
            Child = _view = View();
            await Start(_folder, _arguments);
            await Show(_bridge!);
        }
        finally { if (_dcsRuns) DcsRunning(true); }
    }

    /// <summary>While DCS runs the browser keeps less memory (also on the graphics card DCS renders with) and runs below
    /// normal priority; both are normal again once DCS has exited.</summary>
    public void DcsRunning(bool running)
    {
        _dcsRuns = running;
        try
        {
            if (Core is not { } core) { FlightPriority.App.Set(running); return; }
            FlightPriority.App.Set(running, running ? Processes(core) : null);
            var level = running ? CoreWebView2MemoryUsageTargetLevel.Low : CoreWebView2MemoryUsageTargetLevel.Normal;
            if (core.MemoryUsageTargetLevel == level) return;
            core.MemoryUsageTargetLevel = level;
            AppLog.Info("Browser memory target: " + (running ? "low while DCS runs." : "normal."));
        }
        catch (Exception e) when (e is InvalidOperationException or COMException) { /* Closing or recreating the browser. */ }
    }

    /// <summary>The page sleeps while the window is minimised; one that ended meanwhile comes back with the window.</summary>
    public async Task Minimised(bool minimised)
    {
        _minimised = minimised;
        await Sleep(minimised);
        await _recovery.Recover();
    }
    private async Task Sleep(bool asleep)
    {
        if (Core is not { } core) return;
        try
        {
            if (asleep) { _view.Visibility = Visibility.Hidden; await core.TrySuspendAsync(); }
            else { core.Resume(); _view.Visibility = Visibility.Visible; }
        }
        catch (Exception e) when (e is InvalidOperationException or COMException) { /* Closing or recreating the browser. */ }
    }

    public void Close() { _closed = true; _view.Dispose(); }

    /// <summary>The browser's processes (its own, the page's, its GPU and utility processes), all this app's: the browser
    /// keeps its data in the app's own folder, so no other program shares them.</summary>
    private static List<int> Processes(CoreWebView2 core)
    {
        var pids = new List<int> { (int)core.BrowserProcessId };
        try { pids.AddRange(core.Environment.GetProcessInfos().Select(p => p.ProcessId)); }
        catch (Exception e) when (e is InvalidOperationException or COMException or NotImplementedException) { /* An older runtime: the browser process alone. */ }
        return pids;
    }
}
