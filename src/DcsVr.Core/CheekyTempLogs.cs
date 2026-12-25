namespace DcsVr.Core;

/// <summary>Cheeky's OpenXR layer writes one startup log per process in %TEMP% (CheekyOpenXR-&lt;pid&gt;-&lt;creation
/// stamp&gt;.log) and never removes them: they piled up by the hundred (blind-spot audit C7). Pruned at each DCS start
/// like the OFXR flight logs. Its crash log (CheekyFoveatedDLSS_crash.log) needs nothing here: Cheeky's
/// dcs_log_roll.hpp (native/cheeky/source/src) rolls it to .prev.log above 1 MiB.</summary>
public static class CheekyTempLogs
{
    /// <summary>Deletes all but the newest <paramref name="keep"/> CheekyOpenXR-&lt;pid&gt;-&lt;stamp&gt;.log files in
    /// <paramref name="temp"/> (default: this user's %TEMP%). Newest by the stamp in the name (the process's creation
    /// time), then by write time. A file in use (a DCS running now) is left alone. Returns how many were deleted.</summary>
    public static int Prune(string? temp = null, int keep = 10)
    {
        var deleted = 0;
        try
        {
            temp ??= Path.GetTempPath();
            if (!Directory.Exists(temp)) return 0;
            var old = Directory.EnumerateFiles(temp, "CheekyOpenXR-*.log")
                .Select(f => (Path: f, Match: System.Text.RegularExpressions.Regex.Match(Path.GetFileName(f), @"^CheekyOpenXR-[0-9]+-([0-9]+)\.log$", System.Text.RegularExpressions.RegexOptions.CultureInvariant)))
                .Where(x => x.Match.Success)
                .OrderByDescending(x => ulong.TryParse(x.Match.Groups[1].Value, System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var s) ? s : 0UL)
                .ThenByDescending(x => File.GetLastWriteTimeUtc(x.Path))
                .Skip(Math.Max(0, keep)).Select(x => x.Path).ToList();
            foreach (var file in old)
                try { File.Delete(file); deleted++; }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException) { }
        return deleted;
    }
}
