using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace DcsVr.App;

/// <summary>The user manual in a window of its own, in the browser's PDF viewer and without the network. One window: a
/// second request turns to its page. It shows only that file; a link in it opens in the browser when it leads to one of
/// the sites the app links to.</summary>
internal sealed class ManualWindow : Window
{
    internal const string Host = "dcs-manual.example";
    private static ManualWindow? _open;
    private readonly WebView2 _view = new();
    private int _request, _page;
    private bool _ready, _closed;

    /// <summary>Opens the manual at a page, in the browser environment of the main window.</summary>
    public static async Task ShowPage(CoreWebView2Environment environment, string folder, int page)
    {
        if (_open is not { } window)
        {
            _open = window = new ManualWindow { _page = page };
            window.Show();
            try { await window.Prepare(environment, folder); }
            // Closed while the browser was starting: nothing to say.
            catch when (window._closed) { return; }
            catch { window.Close(); throw; }
            if (window._closed) return;
            window._ready = true;
        }
        else window._page = page;
        if (window.WindowState == WindowState.Minimized) window.WindowState = WindowState.Normal;
        window.Activate();
        // Asked again while the browser starts: the first request opens the page asked for last.
        if (window._ready) window._view.CoreWebView2.Navigate(window.Address(window._page));
    }

    public static void CloseOpen() => _open?.Close();

    /// <summary>The address of a page. Each request has its own number: the viewer keeps its place when only the part
    /// after # changes.</summary>
    internal static string Address(int page, int request) => $"https://{Host}/{ManualPages.FileName}?{request}#page={page}&view=FitH";
    private string Address(int page) => Address(page, ++_request);

    private ManualWindow()
    {
        Title = "DCS Control User Manual";
        Icon = BitmapFrame.Create(new Uri("pack://application:,,,/Assets/app-icon.ico", UriKind.Absolute));
        Width = Math.Min(1000, SystemParameters.WorkArea.Width - 40); Height = Math.Min(1100, SystemParameters.WorkArea.Height - 40);
        MinWidth = 500; MinHeight = 400; WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Background = new SolidColorBrush(Color.FromRgb(17, 17, 17));
        _view.DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 38, 38, 38);
        Content = _view;
        Closed += (_, _) => { _closed = true; if (_open == this) _open = null; _view.Dispose(); };
    }

    private async Task Prepare(CoreWebView2Environment environment, string folder)
    {
        await _view.EnsureCoreWebView2Async(environment);
        Configure(_view.CoreWebView2, folder);
        // Without its browser the window is dead: closed, so the next request opens a new one.
        _view.CoreWebView2.ProcessFailed += (_, e) => { if (e.ProcessFailedKind == CoreWebView2ProcessFailedKind.BrowserProcessExited) Dispatcher.BeginInvoke(Close); };
    }

    internal static void Configure(CoreWebView2 core, string folder)
    {
        core.SetVirtualHostNameToFolderMapping(Host, folder, CoreWebView2HostResourceAccessKind.DenyCors);
        core.Settings.AreDevToolsEnabled = false; core.Settings.IsStatusBarEnabled = false;
        core.Settings.IsGeneralAutofillEnabled = false; core.Settings.IsPasswordAutosaveEnabled = false;
        core.NavigationStarting += (_, e) =>
        {
            if (e.Uri.StartsWith($"https://{Host}/{ManualPages.FileName}", StringComparison.Ordinal)) return;
            e.Cancel = true; OpenLink(e.Uri);
        };
        core.NewWindowRequested += (_, e) => { e.Handled = true; OpenLink(e.Uri); };
        core.PermissionRequested += (_, e) => e.State = CoreWebView2PermissionState.Deny;
    }

    private static void OpenLink(string address)
    {
        if (SupportLinks.Usable(address) is not { } url) return;
        try { using (FlightPriority.App.Start(new ProcessStartInfo(url) { UseShellExecute = true })) { } }
        catch (Exception e) when (e is Win32Exception or IOException or InvalidOperationException) { AppLog.Error("Manual link", e); }
    }
}
