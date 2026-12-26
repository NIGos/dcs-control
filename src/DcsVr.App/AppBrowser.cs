using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace DcsVr.App;

/// <summary>The browser in the main window: the page, asleep while the window is minimised and small while DCS runs.</summary>
internal sealed class AppBrowser : Border
{
    private readonly WebView2 _view = new() { DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 38, 38, 38) };
    public AppBrowser() => Child = _view;

    /// <summary>The browser's settings and processes; the manual's window uses the same ones.</summary>
    public CoreWebView2Environment? Environment { get; private set; }
    /// <summary>The page's browser; null until <see cref="Start"/> is done.</summary>
    public CoreWebView2? Core => _view.CoreWebView2;

    /// <param name="folder">The browser's own data.</param>
    public async Task Start(string folder, string arguments = WebHost.BrowserArguments)
    {
        // Composited in software: the page is plain text and controls, and the browser's GPU process otherwise keeps
        // graphics memory on the card DCS renders with (offline check 2026-11-29, the web smoke at 1320 x 920:
        // 488 MB dedicated with GPU compositing, 13 MB without; all 619 interface checks pass either way).
        Environment = await CoreWebView2Environment.CreateAsync(null, folder, new CoreWebView2EnvironmentOptions(arguments));
        await _view.EnsureCoreWebView2Async(Environment);
        _view.CoreWebView2.Settings.IsNonClientRegionSupportEnabled = true;
    }

    public async Task Show(WebBridge bridge)
    {
        await WebHost.ConfigureAsync(_view.CoreWebView2, bridge);
        _view.CoreWebView2.Navigate(WebHost.Address);
    }

    /// <summary>While DCS runs the browser keeps less memory (also on the graphics card DCS renders with) and runs below
    /// normal priority; both are normal again once DCS has exited.</summary>
    public void DcsRunning(bool running)
    {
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

    /// <summary>The page sleeps while the window is minimised.</summary>
    public async Task Minimised(bool minimised)
    {
        if (Core is not { } core) return;
        try
        {
            if (minimised) { _view.Visibility = Visibility.Hidden; await core.TrySuspendAsync(); }
            else { core.Resume(); _view.Visibility = Visibility.Visible; }
        }
        catch (Exception e) when (e is InvalidOperationException or COMException) { /* Closing or recreating the browser. */ }
    }

    public void Close() => _view.Dispose();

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
