using System.Diagnostics;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>The line on Home about the installed DCS build.</summary>
/// <param name="Kind">"refused": at the last DCS start on this build some engine optimizations did not find their code
/// and stayed off (from the logs). "unchecked": DCS has not started on this build since it was installed, and the
/// project's notices do not list it as checked with this version.</param>
/// <param name="Build">The DCS build ("2.9.33.31054").</param>
/// <param name="Count">How many optimizations stayed off ("refused"); 0 for "unchecked".</param>
/// <param name="Parts">What stayed off, one line each, as the Engine page says it ("refused").</param>
public sealed record DcsCompatibility(string Kind, string Build, string Text, int Count, IReadOnlyList<string> Parts)
{
    /// <summary>"2.9.33" for "2.9.33.31054".</summary>
    public string Short => string.Join('.', Build.Split('.').Take(3));

    /// <summary>The line for Home, or null when there is nothing to say: no DCS build known, the last start on this build
    /// found everything, or the build is listed as checked and has not started yet. Only what the logs say counts:
    /// <paramref name="engine"/>'s warnings are used only when the module's log is of <paramref name="installedBuild"/>.</summary>
    /// <param name="installedBuild">DCS.exe's version (<see cref="DcsBuild.Installed"/>), or null.</param>
    /// <param name="sessionBuild">The build of the last DCS start, from dcs.log (<see cref="DcsBuild.FromDcsLog"/>), or null.</param>
    /// <param name="moduleBuild">The build the engine module's log names (<see cref="DcsBuild.FromModuleLog"/>), or null.</param>
    /// <param name="engine">The engine module's status (<see cref="EngineOptimizations.Read"/>), or null.</param>
    /// <param name="verified">The project's notices list the build as checked with this version.</param>
    public static DcsCompatibility? Assess(string? installedBuild, string? sessionBuild, string? moduleBuild, EngineStatus? engine, bool verified)
    {
        var build = installedBuild ?? sessionBuild;
        if (build is null) return null;
        // What the module said, if it ran on this build (no build line: an older module, read with dcs.log's).
        var engineBuild = moduleBuild ?? sessionBuild;
        if (engine is { State: "loaded" or "installed" } && engineBuild is not null && Notices.SameBuild(engineBuild, build) && Notices.SameBuild(build, engineBuild))
        {
            var parts = RefusedParts(engine);
            if (parts.Count > 0)
            {
                var v = new DcsCompatibility("refused", build, "", parts.Count, parts);
                if (parts.Contains(EngineOptimizations.AllOffOnThisBuild)) return v with { Text = $"DCS {v.Short} detected. The engine optimizations could not find their code and are off; everything else works." };
                return v with { Text = $"DCS {v.Short} detected. {parts.Count} engine optimization{(parts.Count == 1 ? " could not find its code and is" : "s could not find their code and are")} off; everything else works." };
            }
        }
        // DCS already started on this build: nothing to report.
        if (sessionBuild is not null && Notices.SameBuild(sessionBuild, build) && Notices.SameBuild(build, sessionBuild)) return null;
        if (installedBuild is null || verified) return null;
        var u = new DcsCompatibility("unchecked", installedBuild, "", 0, []);
        return u with { Text = $"DCS {u.Short} has not been checked with this version of DCS Control yet." };
    }

    /// <summary>The engine status's version warnings, with the CPU optimizations' one line replaced by each part it stands for.</summary>
    public static IReadOnlyList<string> RefusedParts(EngineStatus engine)
    {
        var cpu = engine.CpuOpt.Where(p => p.UnknownBuild).Select(p => $"{p.Name} is off: {p.Reason}.").ToList();
        var parts = engine.VersionWarnings.Where(w => !(cpu.Count > 0 && w.StartsWith("Some CPU optimizations are off", StringComparison.Ordinal))).ToList();
        parts.AddRange(cpu);
        return parts;
    }
}

/// <summary>Which DCS build is installed, and which one the logs were written by.</summary>
public static partial class DcsBuild
{
    /// <summary>DCS.exe's file version ("2.9.33.31054"), or null when the file is missing or has none.</summary>
    public static string? Installed(string? dcsExecutable)
    {
        try
        {
            if (dcsExecutable is null || !File.Exists(dcsExecutable)) return null;
            var version = FileVersionInfo.GetVersionInfo(dcsExecutable).FileVersion?.Trim();
            return version is not null && FullBuild().IsMatch(version) ? version : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { return null; }
    }

    /// <summary>The build in dcs.log's start lines ("… DCS/2.9.33.31054 (x86_64; MT; …)").</summary>
    public static string? FromDcsLog(IEnumerable<string> lines) => First(lines.Take(400), DcsLogBuild());

    /// <summary>The build in the engine module's environment line ("env: DCS 2.9.33.31054 (dcs.log: …)").</summary>
    public static string? FromModuleLog(IEnumerable<string> lines) => First(lines, ModuleLogBuild());

    /// <summary><see cref="FromDcsLog"/> / <see cref="FromModuleLog"/> for a file DCS may still hold open; null when it cannot be read.</summary>
    public static string? FromFile(string? path, bool moduleLog)
    {
        try
        {
            if (path is null || !File.Exists(path)) return null;
            using var stream = SharedFile.Open(path);
            using var reader = new StreamReader(stream);
            return moduleLog ? FromModuleLog(Lines(reader).Take(2000)) : FromDcsLog(Lines(reader));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
        static IEnumerable<string> Lines(StreamReader reader) { while (reader.ReadLine() is { } line) yield return line; }
    }

    private static string? First(IEnumerable<string> lines, Regex regex)
    {
        foreach (var line in lines) if (regex.Match(line) is { Success: true } m) return m.Groups[1].Value;
        return null;
    }
    [GeneratedRegex(@"^\d+\.\d+\.\d+\.\d+$", RegexOptions.CultureInvariant)] private static partial Regex FullBuild();
    [GeneratedRegex(@"\bDCS/(\d+\.\d+\.\d+\.\d+)\b", RegexOptions.CultureInvariant)] private static partial Regex DcsLogBuild();
    [GeneratedRegex(@"\benv: DCS (\d+\.\d+\.\d+\.\d+)\b", RegexOptions.CultureInvariant)] private static partial Regex ModuleLogBuild();
}
