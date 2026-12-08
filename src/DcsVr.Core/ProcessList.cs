using System.ComponentModel;
using System.Diagnostics;

namespace DcsVr.Core;

/// <summary>The one place that lists running processes by name for the callers that treat a failed listing as "none
/// running" (the performance counters behind Process.GetProcessesByName can be missing or denied).</summary>
public static class ProcessList
{
    /// <summary>The processes called <paramref name="name"/>, or an empty array when Windows cannot list them. The
    /// caller disposes the returned processes.</summary>
    public static Process[] ByName(string name) => ByName(name, Process.GetProcessesByName);

    /// <summary>Same, with the lister injected (the test's way to make it fail).</summary>
    internal static Process[] ByName(string name, Func<string, Process[]> lister)
    {
        try { return lister(name); }
        catch (Exception e) when (e is InvalidOperationException or Win32Exception) { return []; }
    }
}
