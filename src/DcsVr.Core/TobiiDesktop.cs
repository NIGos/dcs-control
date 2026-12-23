using System.Diagnostics;
using Microsoft.Win32;

namespace DcsVr.Core;

/// <summary>A desktop Tobii eye tracker (Tobii Eye Tracker 5 or 4C with Tobii Experience) next to a Pimax Crystal.
/// Tobii Experience discovers every Tobii device on the PC, the headset's eye chip included (its log lists
/// tobii-prp://XR5DA-… next to tobii-prp://IS50F-…), and while it holds the headset's tracker Pimax's eye tracking does
/// not work. While DCS runs, the boost helper (elevated) stops the desktop tracker's services and starts them again when
/// DCS exits. The headset's own runtimes (installed by Pimax: VR4PIMAX…, XR5EYECHIP…) are never touched.</summary>
public static class TobiiDesktop
{
    /// <summary>Tobii Experience's service; Tobii.EyeX.Engine and Tobii.EyeX.Interaction are its children.</summary>
    public const string ExperienceService = "Tobii Service";
    public const string MarkerFile = "tobii-paused.json";

    /// <summary>A service of the desktop tracker: Tobii Experience, or a desktop tracker's platform runtime installed by its
    /// Windows driver (platform_runtime_IS…, e.g. IS5LEYETRACKER5). Never a service installed by Pimax or a headset's
    /// runtime (VR…, XR…).</summary>
    public static bool IsDesktopService(string name, string? imagePath)
    {
        var image = imagePath ?? "";
        if (image.Contains(@"\Pimax\", StringComparison.OrdinalIgnoreCase) || name.Contains("PIMAX", StringComparison.OrdinalIgnoreCase)
            || image.Contains("platform_runtime_VR", StringComparison.OrdinalIgnoreCase) || image.Contains("platform_runtime_XR", StringComparison.OrdinalIgnoreCase))
            return false;
        if (name.Equals(ExperienceService, StringComparison.OrdinalIgnoreCase)) return image.Contains("Tobii.Service.exe", StringComparison.OrdinalIgnoreCase);
        return name.StartsWith("Tobii", StringComparison.OrdinalIgnoreCase) && Path.GetFileName(image.Trim('"')).StartsWith("platform_runtime_IS", StringComparison.OrdinalIgnoreCase);
    }

    /// <summary>The desktop tracker's installed services (registry), Tobii Experience first.</summary>
    public static IReadOnlyList<string> InstalledServices()
    {
        var found = new List<string>();
        try
        {
            using var services = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Services");
            if (services is null) return found;
            foreach (var name in services.GetSubKeyNames().Where(n => n.StartsWith("Tobii", StringComparison.OrdinalIgnoreCase)))
            {
                using var key = services.OpenSubKey(name);
                if (IsDesktopService(name, key?.GetValue("ImagePath") as string)) found.Add(name);
            }
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { }
        return [.. found.OrderBy(n => n.Equals(ExperienceService, StringComparison.OrdinalIgnoreCase) ? 0 : 1).ThenBy(n => n, StringComparer.OrdinalIgnoreCase)];
    }

    /// <summary>Stops the running desktop services; returns the ones it stopped (to start again) and what went wrong.
    /// <paramref name="record"/> gets them before each stop, so a helper ended while a service stops leaves its name behind.
    /// <paramref name="earlier"/>: stopped by an earlier helper and not started again since; they stay recorded.</summary>
    public static (IReadOnlyList<string> Stopped, IReadOnlyList<string> Errors) Pause(IReadOnlyList<string> earlier, Action<IReadOnlyList<string>> record)
    {
        var (stopped, errors) = Pause(InstalledServices(), State, Sc, ControlWait, earlier, record);
        // Tobii Experience's user-session processes end with its service; any left over would keep the device open.
        if (stopped.Any(s => s.Equals(ExperienceService, StringComparison.OrdinalIgnoreCase)))
            foreach (var name in new[] { "Tobii.EyeX.Engine", "Tobii.EyeX.Interaction" })
                foreach (var process in ProcessList.ByName(name))
                    using (process) try { process.Kill(); process.WaitForExit(5000); } catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception) { }
        return (stopped, errors);
    }

    /// <summary>The stop itself, over the service's state and sc.exe, so it is testable without a service.
    /// One that accepted the stop counts as stopped, also when it takes longer than <paramref name="wait"/>: it stops a
    /// moment later, and nothing else would start it again.</summary>
    internal static (IReadOnlyList<string> Stopped, IReadOnlyList<string> Errors) Pause(IReadOnlyList<string> services, Func<string, string?> state,
        Func<string, string, (int Exit, string Output)> sc, TimeSpan wait, IReadOnlyList<string>? earlier = null, Action<IReadOnlyList<string>>? record = null)
    {
        var stopped = new List<string>((earlier ?? []).Where(e => services.Contains(e, StringComparer.OrdinalIgnoreCase) && state(e) != "RUNNING")); var errors = new List<string>();
        foreach (var service in services)
        {
            if (state(service) != "RUNNING") continue;
            record?.Invoke([.. stopped, service]);
            var (ok, message, accepted) = Control("stop", service, "STOPPED", state, sc, wait);
            if (accepted) stopped.Add(service);
            if (!ok) errors.Add($"Stop {service}: {message}");
        }
        return (stopped, errors);
    }

    /// <summary>Starts the services <see cref="Pause"/> stopped; returns what went wrong. Without <paramref name="wait"/>
    /// the start is only requested (logoff and shutdown leave a few seconds for everything).</summary>
    public static IReadOnlyList<string> Resume(IEnumerable<string> services, bool wait = true)
    {
        var errors = new List<string>();
        foreach (var service in services)
        {
            if (State(service) == "RUNNING") continue;
            var (ok, message, _) = Control("start", service, "RUNNING", State, Sc, wait ? ControlWait : null);
            if (!ok) errors.Add($"Start {service}: {message}");
        }
        return errors;
    }

    /// <summary>The service's state ("RUNNING", "STOPPED", …, the names sc.exe prints); null when it cannot be queried.
    /// Read from the Service Control Manager (QueryServiceStatusEx), not from sc.exe's text, which Windows translates
    /// ("ÉTAT", "ESTADO"): on a French or Spanish Windows that parse found nothing, so Pause stopped nothing (C1).</summary>
    public static string? State(string service) => QueryState(service) is { } state ? StateName(state) : null;

    /// <summary>sc.exe's name for a SERVICE_STATUS dwCurrentState value; null for an unknown one.</summary>
    internal static string? StateName(uint state) => state switch
    {
        1 => "STOPPED", 2 => "START_PENDING", 3 => "STOP_PENDING", 4 => "RUNNING",
        5 => "CONTINUE_PENDING", 6 => "PAUSE_PENDING", 7 => "PAUSED", _ => null
    };

    /// <summary>dwCurrentState of <paramref name="service"/>, with query rights only (no administrator rights needed).</summary>
    private static uint? QueryState(string service)
    {
        var manager = OpenSCManagerW(null, null, ScManagerConnect);
        if (manager == IntPtr.Zero) return null;
        try
        {
            var handle = OpenServiceW(manager, service, ServiceQueryStatus);
            if (handle == IntPtr.Zero) return null;
            try
            {
                var buffer = new byte[36]; // SERVICE_STATUS_PROCESS: nine DWORDs
                if (!QueryServiceStatusEx(handle, ScStatusProcessInfo, buffer, (uint)buffer.Length, out _)) return null;
                return BitConverter.ToUInt32(buffer, 4); // dwServiceType @0, dwCurrentState @4
            }
            finally { CloseServiceHandle(handle); }
        }
        finally { CloseServiceHandle(manager); }
    }

    private const uint ScManagerConnect = 0x0001, ServiceQueryStatus = 0x0004, ScStatusProcessInfo = 0;
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true, CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern IntPtr OpenSCManagerW(string? machine, string? database, uint access);
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true, CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern IntPtr OpenServiceW(IntPtr manager, string service, uint access);
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool QueryServiceStatusEx(IntPtr service, uint level, byte[] buffer, uint size, out uint needed);
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool CloseServiceHandle(IntPtr handle);

    private static readonly TimeSpan ControlWait = TimeSpan.FromSeconds(20);

    private static (bool Ok, string Message, bool Accepted) Control(string verb, string service, string target, Func<string, string?> state,
        Func<string, string, (int Exit, string Output)> sc, TimeSpan? wait)
    {
        var (exit, output) = sc(verb, service);
        // 1062: not started (stop), 1056: already running (start).
        if (exit != 0 && exit != 1062 && exit != 1056) return (false, output.Trim().Split('\n').LastOrDefault()?.Trim() ?? $"sc {verb} failed ({exit})", false);
        if (wait is not { } limit) return (true, "requested", true);
        var deadline = DateTime.UtcNow + limit;
        while (DateTime.UtcNow < deadline)
        {
            if (state(service) == target) return (true, target, true);
            Thread.Sleep(250);
        }
        return (false, $"still not {target} after {limit.TotalSeconds:0} s", true);
    }

    private static (int Exit, string Output) Sc(string verb, string service)
    {
        var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "sc.exe")) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
        start.ArgumentList.Add(verb); start.ArgumentList.Add(service);
        try
        {
            using var process = Process.Start(start) ?? throw new IOException("sc.exe could not be started.");
            var error = process.StandardError.ReadToEndAsync();
            var output = process.StandardOutput.ReadToEnd();
            if (!process.WaitForExit(30000)) { try { process.Kill(); } catch (InvalidOperationException) { } return (-1, "sc.exe did not answer within 30 s."); }
            return (process.ExitCode, output + error.Result);
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or IOException or InvalidOperationException) { return (-1, "sc.exe: " + e.Message); }
    }
}
