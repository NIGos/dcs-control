using System.IO;
using DcsVr.Core;

namespace DcsVr.App;

/// <summary>Unexpected errors the interface survived, appended to %LOCALAPPDATA%\DcsControl\app.log (kept under 1 MB).
/// Logging never throws.</summary>
internal static class AppLog
{
    private static readonly Lock Gate = new();
    public static string Path { get; set; } = System.IO.Path.Combine(ControlService.DefaultStateRoot, "app.log");

    public static void Error(string context, Exception error) => Write($"{context}: {error}");

    /// <summary>Something the app did on its own at start (such as setting a monitor mode back), for the record.</summary>
    public static void Info(string message) => Write(message);

    private static void Write(string text)
    {
        try
        {
            lock (Gate) Diagnostics.AppendAppLog(Path, text);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException) { }
    }
}
