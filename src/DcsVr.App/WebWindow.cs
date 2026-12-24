using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace DcsVr.App;

internal sealed class WebWindow : Window
{
    internal const int MinimumWidth = 850, MinimumHeight = 620;
    private readonly WebView2 _view = new();
    private WebBridge? _bridge;
    public WebWindow()
    {
        Title = "DCS Control"; Width = 1320; Height = 920; MinWidth = MinimumWidth; MinHeight = MinimumHeight;
        Icon = BitmapFrame.Create(new Uri("pack://application:,,,/Assets/app-icon.ico", UriKind.Absolute));
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Width = Math.Min(Width, SystemParameters.WorkArea.Width - 40); Height = Math.Min(Height, SystemParameters.WorkArea.Height - 40);
        MinWidth = Math.Min(MinWidth, Width); MinHeight = Math.Min(MinHeight, Height);
        _view.DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 38, 38, 38);
        // No Windows title bar, like the DCS launcher: the page draws its own window buttons and marks its drag areas
        // with app-region. The 4 px frame around the browser keeps the resize edges, which the browser window would cover.
        Background = new SolidColorBrush(Color.FromRgb(17, 17, 17));
        WindowChrome.SetWindowChrome(this, new WindowChrome { CaptionHeight = 0, ResizeBorderThickness = new Thickness(5), GlassFrameThickness = new Thickness(0, 0, 0, 1), CornerRadius = new CornerRadius(0), UseAeroCaptionButtons = false });
        var frame = new Border { Child = _view, Padding = new Thickness(4) };
        Content = frame;
        // Without a frame Windows would maximize the window past the screen edges and over the taskbar; the size is
        // limited to the monitor's work area instead, and the resize frame is not needed while maximized.
        SourceInitialized += (_, _) => HwndSource.FromHwnd(new WindowInteropHelper(this).Handle)?.AddHook(LimitMaximizedToWorkArea);
        StateChanged += (_, _) => frame.Padding = WindowState == WindowState.Maximized ? new Thickness(0) : new Thickness(4);
        Loaded += async (_, _) =>
        {
            try
            {
                var service = new ControlService(AppContext.BaseDirectory, ControlService.DefaultStateRoot);
                // Composited in software: the page is plain text and controls, and the browser's GPU process otherwise keeps
                // graphics memory on the card DCS renders with (offline check 2026-11-29, the web smoke at 1320 x 920:
                // 488 MB dedicated with GPU compositing, 13 MB without; all 619 interface checks pass either way).
                var environment = await CoreWebView2Environment.CreateAsync(null, Path.Combine(service.StateRoot, "webview"),
                    new CoreWebView2EnvironmentOptions(WebHost.BrowserArguments));
                await _view.EnsureCoreWebView2Async(environment);
                _view.CoreWebView2.Settings.IsNonClientRegionSupportEnabled = true;
                _bridge = new WebBridge(service, this, openManual: (folder, manualPage) => Dispatcher.InvokeAsync(() => ManualWindow.ShowPage(environment, folder, manualPage)).Task.Unwrap());
                // While DCS runs the app and its browser run below normal priority, normal again once DCS has exited
                // (FlightPriority; audit 2026-12-14). The watch tells also while the window is minimised.
                _bridge.DcsRunningWatched += running => FlightPriority.App.Set(running);
                // While DCS runs the browser keeps less memory (also on the graphics card DCS renders with); back to
                // normal once DCS has exited.
                _bridge.DcsRunningChanged += running => Dispatcher.InvokeAsync(() =>
                {
                    try
                    {
                        if (_view.CoreWebView2 is not { } core) { FlightPriority.App.Set(running); return; }
                        FlightPriority.App.Set(running, running ? BrowserProcesses(core) : null);
                        var level = running ? CoreWebView2MemoryUsageTargetLevel.Low : CoreWebView2MemoryUsageTargetLevel.Normal;
                        if (core.MemoryUsageTargetLevel == level) return;
                        core.MemoryUsageTargetLevel = level;
                        AppLog.Info("Browser memory target: " + (running ? "low while DCS runs." : "normal."));
                    }
                    catch (Exception e) when (e is InvalidOperationException or COMException) { /* Closing or recreating the browser. */ }
                });
                await WebHost.ConfigureAsync(_view.CoreWebView2, _bridge);
                _view.CoreWebView2.Navigate(WebHost.Address);
            }
            catch (Exception e)
            {
                Content = new TextBox { Text = "The web interface could not start.\n\n" + e.Message + "\n\nInstall Microsoft Edge WebView2 Evergreen Runtime, then reopen DCS Control.\nhttps://developer.microsoft.com/microsoft-edge/webview2/", IsReadOnly = true, TextWrapping = TextWrapping.Wrap, Foreground = Brushes.White, Background = Background, Margin = new Thickness(32) };
            }
        };
        StateChanged += async (_, _) =>
        {
            if (_view.CoreWebView2 is not { } core) return;
            try
            {
                if (WindowState == WindowState.Minimized) { _view.Visibility = Visibility.Hidden; await core.TrySuspendAsync(); }
                else { core.Resume(); _view.Visibility = Visibility.Visible; }
            }
            catch (Exception e) when (e is InvalidOperationException or System.Runtime.InteropServices.COMException) { /* Closing or recreating the browser. */ }
        };
        // Alt+F4 or the taskbar would otherwise close the app halfway through writing DCS's files (the title-bar
        // button waits for a running command to finish, then closes).
        Closing += (_, e) =>
        {
            if (_bridge?.Writing is { } writing)
            {
                e.Cancel = true;
                MessageBox.Show(this, (writing == "restore" ? "Back to stock DCS" : writing == "launch" ? "Launch DCS" : "DCS Control") + " is still changing files. Close DCS Control when it has finished.",
                    "DCS Control", MessageBoxButton.OK, MessageBoxImage.Information);
                return;
            }
            // The last edit is saved 700 ms after it is made: the first close asks the page to save it now and close
            // again (code review 2026-12-11, 02). The page's own close, or the fallback below, then goes through.
            if (_closeFlushing || _view.CoreWebView2 is not { } core) return;
            e.Cancel = true;
            _closeFlushing = true;
            _ = FlushThenClose(core);
        };
        Closed += (_, _) => { _closed = true; ManualWindow.CloseOpen(); _view.Dispose(); };
    }

    /// <summary>The browser's processes (its own, the page's, its GPU and utility processes), all this app's: the browser
    /// keeps its data in the app's own folder, so no other program shares them.</summary>
    private static List<int> BrowserProcesses(CoreWebView2 core)
    {
        var pids = new List<int> { (int)core.BrowserProcessId };
        try { pids.AddRange(core.Environment.GetProcessInfos().Select(p => p.ProcessId)); }
        catch (Exception e) when (e is InvalidOperationException or COMException or NotImplementedException) { /* An older runtime: the browser process alone. */ }
        return pids;
    }

    private bool _closeFlushing, _closed;
    /// <summary>Asks the page to save its pending edit and close (dcsUi.closeAfterFlush); a page that does not answer
    /// (a hang, a script error) still lets the window close after 2.5 s.</summary>
    private async Task FlushThenClose(CoreWebView2 core)
    {
        var asked = false;
        try
        {
            // Minimised, the page is suspended (StateChanged) and would run nothing.
            if (core.IsSuspended) core.Resume();
            asked = await core.ExecuteScriptAsync("window.dcsUi && window.dcsUi.closeAfterFlush ? (window.dcsUi.closeAfterFlush(), 1) : 0") == "1";
        }
        catch (Exception e) when (e is InvalidOperationException or COMException) { /* Closing or recreating the browser. */ }
        // A page that took the request closes the window itself once its save has answered.
        if (asked) await Task.Delay(2500);
        if (_closed) return;
        // A launch started meanwhile: its own Closing refusal applies; a later close asks the page again.
        if (_bridge?.Writing is not null) { _closeFlushing = false; return; }
        Close();
    }

    private static IntPtr LimitMaximizedToWorkArea(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        const int WM_GETMINMAXINFO = 0x0024, MONITOR_DEFAULTTONEAREST = 2;
        if (message != WM_GETMINMAXINFO) return IntPtr.Zero;
        var monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        if (monitor == IntPtr.Zero || !GetMonitorInfo(monitor, ref info)) return IntPtr.Zero;
        var limits = Marshal.PtrToStructure<MinMaxInfo>(lParam);
        limits.MaxPosition = new(info.Work.Left - info.Monitor.Left, info.Work.Top - info.Monitor.Top);
        limits.MaxSize = new(info.Work.Right - info.Work.Left, info.Work.Bottom - info.Work.Top);
        Marshal.StructureToPtr(limits, lParam, false);
        return IntPtr.Zero;
    }
    [StructLayout(LayoutKind.Sequential)] private record struct Point32(int X, int Y);
    [StructLayout(LayoutKind.Sequential)] private struct Rect32 { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] private struct MinMaxInfo { public Point32 Reserved, MaxSize, MaxPosition, MinTrackSize, MaxTrackSize; }
    [StructLayout(LayoutKind.Sequential)] private struct MonitorInfo { public int Size; public Rect32 Monitor, Work; public uint Flags; }
    [DllImport("user32.dll")] private static extern IntPtr MonitorFromWindow(IntPtr hwnd, int flags);
    [DllImport("user32.dll")] private static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);
}

internal static class WebHost
{
    public const string Address = "https://dcs-vr.example/index.html";
    /// <summary>The browser's command line (see WebWindow): no GPU compositing.</summary>
    public const string BrowserArguments = "--disable-gpu-compositing";
    /// <param name="sent">Gets every reply just before it goes to the page (the offline verification checks them).</param>
    public static async Task ConfigureAsync(CoreWebView2 core, WebBridge bridge, Action<string>? sent = null)
    {
        // The tables the page builds controls from before its first state arrives (PageCatalog: DLSS improvements' parts).
        await core.AddScriptToExecuteOnDocumentCreatedAsync(PageCatalog.Script);
        // .example avoids the mDNS lookup delay WebView2 documents for .local host names.
        core.SetVirtualHostNameToFolderMapping("dcs-vr.example", Path.Combine(AppContext.BaseDirectory, "ui"), CoreWebView2HostResourceAccessKind.DenyCors);
        core.Settings.AreDefaultContextMenusEnabled = false; core.Settings.AreDevToolsEnabled = false;
        core.Settings.AreBrowserAcceleratorKeysEnabled = false; core.Settings.IsStatusBarEnabled = false;
        core.Settings.IsGeneralAutofillEnabled = false; core.Settings.IsPasswordAutosaveEnabled = false;
        core.NavigationStarting += (_, e) => { if (e.Uri != Address) e.Cancel = true; };
        core.NewWindowRequested += (_, e) => e.Handled = true;
        core.DownloadStarting += (_, e) => e.Cancel = true;
        core.PermissionRequested += (_, e) => e.State = CoreWebView2PermissionState.Deny;
        // An async void handler: anything it lets through would end the app, so every step is caught, logged and
        // answered as an error reply.
        core.WebMessageReceived += async (_, e) =>
        {
            string? json = null, response;
            try
            {
                if (e.Source != Address) return;
                json = e.WebMessageAsJson;
                using (var document = System.Text.Json.JsonDocument.Parse(json))
                    if (document.RootElement.ValueKind != System.Text.Json.JsonValueKind.Object || !document.RootElement.TryGetProperty("action", out System.Text.Json.JsonElement _)) return;
                response = await bridge.Handle(json);
            }
            catch (Exception error)
            {
                AppLog.Error("Interface message", error);
                response = JsonData.Serialize(new { id = json is null ? null : WebBridge.RequestId(json), ok = false, error = "Unexpected error: " + error.Message });
            }
            sent?.Invoke(response);
            try { core.PostWebMessageAsJson(response); }
            catch (Exception exception) when (exception is InvalidOperationException or System.Runtime.InteropServices.COMException or ObjectDisposedException) { /* Window closed while a command finished. */ }
        };
    }
}
