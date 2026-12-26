using System.Globalization;

namespace DcsVr.Core;

/// <summary>The one spelling of a time in what the app writes: logs, file names, the diagnostic package and report. Never in
/// the PC's language: in Finnish the clock reads 14.05.33 and in Thai the year is 2569, and the readers of these lines
/// (<see cref="Diagnostics.ParseLastLaunch"/>) and whoever helps with a report expect neither.</summary>
public static class LogClock
{
    /// <summary>2026-12-26 14:05:33.120, the start of an app.log line.</summary>
    public static string Milliseconds(DateTimeOffset at) => at.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture);
    /// <summary>2026-12-26 14:05:33, the start of a line in the other logs.</summary>
    public static string Seconds(DateTimeOffset at) => at.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture);
    /// <summary>2026-12-26 14:05, in the diagnostic report.</summary>
    public static string Minutes(DateTime at) => at.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture);
    /// <summary>20261226-140533, in a file name.</summary>
    public static string FileName(DateTime at) => at.ToString("yyyyMMdd-HHmmss", CultureInfo.InvariantCulture);
}
