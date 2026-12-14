using System.ComponentModel;
using System.Diagnostics;

namespace DcsVr.Core;

/// <summary>While DCS runs, DCS Control's own processes (the app and its browser's) run below normal priority, so the
/// little they do in flight (the page's polling, the stuck watch, a file read) never takes a CPU from DCS or its VR
/// runtime first; back to normal once DCS has exited. Only what was at normal priority is lowered, and only what is still
/// at below normal (what this set) is raised again. DCS's own priority is never touched here (CPU Boost decides that).
/// A program the app starts in flight (a link, a folder, End DCS) starts at normal priority, as before: Windows would
/// otherwise give it the app's below-normal class (<see cref="Start"/>).</summary>
public sealed class FlightPriority
{
    /// <summary>The app's own: its process, and the browser processes the window adds.</summary>
    public static FlightPriority App { get; } = new(SelfPriority, SetSelfPriority);

    private readonly Lock _lock = new();
    private readonly Func<ProcessPriorityClass?> _getSelf;
    private readonly Action<ProcessPriorityClass> _setSelf;
    private readonly Dictionary<int, Process> _others = [];
    private bool _flying, _selfLowered;

    /// <param name="getSelf">The app's own priority class; null when it cannot be read.</param>
    /// <param name="setSelf">Sets it (may throw <see cref="Win32Exception"/>: then nothing changed).</param>
    internal FlightPriority(Func<ProcessPriorityClass?> getSelf, Action<ProcessPriorityClass> setSelf) { _getSelf = getSelf; _setSelf = setSelf; }

    /// <summary>DCS runs now (as last told).</summary>
    public bool Flying { get { lock (_lock) return _flying; } }
    /// <summary>The app's own process is below normal because of this (tests).</summary>
    internal bool SelfLowered { get { lock (_lock) return _selfLowered; } }
    /// <summary>The other processes lowered and not yet raised again (tests).</summary>
    internal IReadOnlyCollection<int> Lowered { get { lock (_lock) return [.. _others.Keys]; } }

    /// <summary>DCS runs (<paramref name="flying"/>) or not. Called as often as wanted: only a change does anything.
    /// <paramref name="others"/>: more of the app's processes (the browser's) to lower while DCS runs; any not yet lowered
    /// is lowered now, also when DCS was already known to run.</summary>
    public void Set(bool flying, IEnumerable<int>? others = null)
    {
        lock (_lock)
        {
            if (flying)
            {
                if (!_flying)
                {
                    _flying = true;
                    // A program starting now (Starting): lowered when that start is done.
                    if (_starting > 0) _selfLowered = _getSelf() == ProcessPriorityClass.Normal;
                    else if (_getSelf() == ProcessPriorityClass.Normal)
                        try { _setSelf(ProcessPriorityClass.BelowNormal); _selfLowered = true; }
                        catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { }
                }
                if (others is not null) foreach (var pid in others) LowerOther(pid);
                return;
            }
            if (!_flying) return;
            _flying = false;
            if (_selfLowered)
            {
                _selfLowered = false;
                // Something else changed it meanwhile (the pilot, in Task Manager): left as it is.
                if (_getSelf() == ProcessPriorityClass.BelowNormal)
                    try { _setSelf(ProcessPriorityClass.Normal); }
                    catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { }
            }
            foreach (var other in _others.Values)
                using (other)
                    try { if (!other.HasExited && other.PriorityClass == ProcessPriorityClass.BelowNormal) other.PriorityClass = ProcessPriorityClass.Normal; }
                    catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { }
            _others.Clear();
        }
    }

    /// <summary>Lowers one more process, kept open (its handle, not its id, raises it again: an id can be reused).</summary>
    private void LowerOther(int pid)
    {
        if (pid <= 0 || pid == Environment.ProcessId || _others.ContainsKey(pid)) return;
        Process? process = null;
        try
        {
            process = Process.GetProcessById(pid);
            if (process.HasExited || process.PriorityClass != ProcessPriorityClass.Normal) return;
            process.PriorityClass = ProcessPriorityClass.BelowNormal;
            _others[pid] = process; process = null;
        }
        catch (Exception e) when (e is ArgumentException or Win32Exception or InvalidOperationException or NotSupportedException) { }
        finally { process?.Dispose(); }
    }

    /// <summary><see cref="Process.Start(ProcessStartInfo)"/> at the app's normal priority: while it is lowered, it is
    /// normal for the moment the program starts (Windows gives a new process the below-normal class of the one that starts
    /// it), so what the pilot opens in flight runs as it did before.</summary>
    public Process? Start(ProcessStartInfo start) => Starting(() => Process.Start(start));

    /// <summary>Runs <paramref name="start"/> (which starts a program) with the app at normal priority. Not under the lock:
    /// a start can wait for a Windows prompt.</summary>
    internal T Starting<T>(Func<T> start)
    {
        lock (_lock)
        {
            if (_starting++ == 0 && _selfLowered)
                try { _setSelf(ProcessPriorityClass.Normal); }
                catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { }
        }
        try { return start(); }
        finally
        {
            lock (_lock)
                if (--_starting == 0 && _selfLowered)
                    try { _setSelf(ProcessPriorityClass.BelowNormal); }
                    catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { }
        }
    }
    private int _starting;

    private static ProcessPriorityClass? SelfPriority()
    {
        try { using var self = Process.GetCurrentProcess(); return self.PriorityClass; }
        catch (Exception e) when (e is Win32Exception or InvalidOperationException or NotSupportedException) { return null; }
    }
    private static void SetSelfPriority(ProcessPriorityClass priority) { using var self = Process.GetCurrentProcess(); self.PriorityClass = priority; }
}
