using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json.Serialization;

namespace DcsVr.Core;

/// <summary>One running DCS.exe: its process id and full image path (null when it cannot be read).</summary>
/// <param name="SessionId">Its Windows session; -1 when unknown (counted as this session's).</param>
public sealed record RunningDcs(int Pid, string? ImagePath, int SessionId = -1);

/// <summary>One DCS.exe as the stuck watch judged it: its process id and start time (UTC ticks, 0 when it cannot be read).
/// End DCS ends only the DCS it warned about (review 07): a DCS started since, also under a reused id, is another one.</summary>
// StartTicks (about 6.4e17) goes to the page as a string: a JavaScript number keeps only 53 bits, so the ticks came back
// rounded and End DCS took every stuck DCS for one started since (0.7.6 review, audit 02).
public sealed record DcsInstance(int Pid, [property: JsonNumberHandling(JsonNumberHandling.WriteAsString | JsonNumberHandling.AllowReadingFromString)] long StartTicks)
{
    /// <summary>The same process: the same id and, when both are known, the same start time.</summary>
    public bool Same(DcsInstance other) => Pid == other.Pid && (StartTicks == 0 || other.StartTicks == 0 || StartTicks == other.StartTicks);
    public static bool SameSet(IReadOnlyCollection<DcsInstance> a, IReadOnlyCollection<DcsInstance> b) =>
        a.Count == b.Count && a.All(x => b.Any(x.Same)) && b.All(y => a.Any(y.Same));
    /// <summary>"pid:ticks", for the elevated end-dcs command line.</summary>
    public override string ToString() => FormattableString.Invariant($"{Pid}:{StartTicks}");
    /// <summary>"4242:638900000000000000,4243:0" back to instances; null when empty or malformed.</summary>
    public static IReadOnlyList<DcsInstance>? ParseList(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        var list = new List<DcsInstance>();
        foreach (var part in text.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            var pair = part.Split(':');
            if (pair.Length != 2 || !int.TryParse(pair[0], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var pid)
                || !long.TryParse(pair[1], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var ticks)) return null;
            list.Add(new(pid, ticks));
        }
        return list.Count == 0 ? null : list;
    }

    /// <summary>The largest whole number a JavaScript number holds exactly (2^53 - 1): the page's JSON numbers past it are rounded.</summary>
    public const long MaxPageInteger = 9007199254740991;

    /// <summary>The instances the page sent back with End DCS (<c>{"instances":[{"pid":18764,"startTicks":"639012345678901234"}]}</c>);
    /// null when it sent none. The start time is read exactly or refused: digits in a string, as it was sent, or a number
    /// small enough to have crossed the page unrounded (0 = unknown). A missing, malformed or rounded one is never
    /// taken for "unknown", which would match by the id alone.</summary>
    /// <exception cref="InvalidDataException">A process id or start time that cannot be read exactly.</exception>
    public static IReadOnlyList<DcsInstance>? FromPage(System.Text.Json.JsonElement data)
    {
        if (data.ValueKind != System.Text.Json.JsonValueKind.Object || !data.TryGetProperty("instances", out var list) || list.ValueKind != System.Text.Json.JsonValueKind.Array) return null;
        var judged = new List<DcsInstance>();
        foreach (var item in list.EnumerateArray())
        {
            if (item.ValueKind != System.Text.Json.JsonValueKind.Object || !item.TryGetProperty("pid", out var pid) || pid.ValueKind != System.Text.Json.JsonValueKind.Number || !pid.TryGetInt32(out var id) || id < 0)
                throw new InvalidDataException("End DCS: an unreadable process id.");
            long started = 0;
            var read = item.TryGetProperty("startTicks", out var ticks) && ticks.ValueKind switch
            {
                System.Text.Json.JsonValueKind.String => long.TryParse(ticks.GetString(), System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out started),
                System.Text.Json.JsonValueKind.Number => ticks.TryGetInt64(out started) && started is >= 0 and <= MaxPageInteger,
                _ => false,
            };
            if (!read) throw new InvalidDataException("End DCS: an unreadable start time.");
            judged.Add(new(id, started));
        }
        return judged;
    }
}

/// <summary>A running DCS_updater.exe or DCS_server.exe (<see cref="DcsProcess.BinHelperNames"/>), or a DCS.exe started as a
/// dedicated server (<see cref="DcsProcess.ServerName"/>, GitHub #62): Name without ".exe".</summary>
/// <param name="SavedGames">The Saved Games folder name a dedicated server was started with (<c>-w DCS_Server</c>); null when
/// not given or not known.</param>
public sealed record RunningDcsHelper(int Pid, string Name, string? ImagePath, string? SavedGames = null)
{
    /// <summary>A dedicated server: DCS_server.exe or a DCS.exe started with --server or --norender.</summary>
    public bool Server => !Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase);
    /// <summary>"DCS_server.exe", or "DCS.exe" for a DCS.exe started as a server.</summary>
    public string FileName => Name + ".exe";
}

/// <summary>What a DCS.exe command line says about how it runs (<see cref="DcsProcess.ParseCommandLine"/>).</summary>
/// <param name="Server">Started with --server/-server or --norender/-norender: a dedicated server, not a game the pilot flies.</param>
/// <param name="SavedGames">The value of -w (the Saved Games folder name), null when not given.</param>
public sealed record DcsCommandLine(bool Server, string? SavedGames);

/// <summary>Crashed: DCS shows its own crash window in place of the game window (it answers Windows, so it is not NotResponding).</summary>
public enum DcsHealth { NotRunning, Healthy, NoWindow, NotResponding, Crashed }

/// <summary>Says when a running DCS has looked stuck for long enough to offer ending it. DCS has no window for a few
/// seconds while it starts, and for longer while it closes after a large mission (a DCS that exits normally but slowly
/// must not be offered: the notice is on every page and counted while the app is minimised), and it stops answering
/// Windows for minutes while a mission loads, so each state has its own patience; any healthy reading starts again. So does a pause in the readings: DCS may have answered, closed or started
/// again in between. <see cref="DcsStuckWatch"/> keeps the readings coming while the page is hidden or busy.</summary>
public sealed class DcsStuckTracker
{
    public static readonly TimeSpan NoWindowPatience = TimeSpan.FromSeconds(60), NotRespondingPatience = TimeSpan.FromMinutes(4);
    /// <summary>A crash window is not a passing state: two readings in a row are enough.</summary>
    public static readonly TimeSpan CrashedPatience = TimeSpan.FromSeconds(8);
    /// <summary>Readings further apart than this are not one stretch of the same state.</summary>
    public static readonly TimeSpan MaxGap = TimeSpan.FromSeconds(20);
    private DcsHealth _state = DcsHealth.NotRunning; private DateTimeOffset _since, _last;
    private IReadOnlyList<DcsInstance> _instances = [];

    /// <summary>The DCS processes of the current stretch, as last given to <see cref="Update"/>.</summary>
    public IReadOnlyList<DcsInstance> Instances => _instances;

    /// <summary>Null while DCS is fine or not yet stuck for long enough; otherwise why it is offered.</summary>
    /// <param name="instances">The DCS processes this reading judged; another set (an old DCS gone and a new one without
    /// a window yet) starts the count again (review 07). Null: not known, not compared.</param>
    public DcsHealth? Update(DcsHealth health, DateTimeOffset now, IReadOnlyList<DcsInstance>? instances = null)
    {
        var changed = instances is not null && !DcsInstance.SameSet(instances, _instances);
        if (health != _state || now - _last > MaxGap || changed) { _state = health; _since = now; }
        _instances = instances ?? [];
        _last = now;
        return health switch
        {
            DcsHealth.NoWindow when now - _since >= NoWindowPatience => DcsHealth.NoWindow,
            DcsHealth.NotResponding when now - _since >= NotRespondingPatience => DcsHealth.NotResponding,
            DcsHealth.Crashed when now - _since >= CrashedPatience => DcsHealth.Crashed,
            _ => null
        };
    }
}

/// <summary>Reads how DCS looks on its own clock, for as long as the app runs. The page asks every few seconds, but not
/// while the window is minimised (the page is suspended) or a command runs: left to the page alone, the patience would
/// start again each time the window comes back, and a pilot who looks now and then would never be told (GitHub #21).</summary>
public sealed class DcsStuckWatch : IDisposable
{
    /// <summary>Well inside <see cref="DcsStuckTracker.MaxGap"/>, also when one reading waits for a DCS that does not answer.</summary>
    public static readonly TimeSpan Interval = TimeSpan.FromSeconds(8);
    private readonly DcsStuckTracker _tracker = new(); private readonly Func<DateTimeOffset> _now; private readonly Timer? _timer;
    private DcsHealth? _last; private int _reading; private IReadOnlyList<DcsInstance> _judged = [];

    /// <param name="interval">Between the watch's own readings; <see cref="Timeout.InfiniteTimeSpan"/> for none (a test calls <see cref="Read"/> itself).</param>
    /// <param name="now">The clock, replaceable for tests.</param>
    public DcsStuckWatch(TimeSpan? interval = null, Func<DateTimeOffset>? now = null)
    {
        _now = now ?? (() => DateTimeOffset.UtcNow);
        var every = interval ?? Interval;
        if (every != Timeout.InfiniteTimeSpan) _timer = new Timer(_ => Tick(), null, every, every);
    }

    /// <summary>What the last reading said: null while DCS is fine, gone or not yet stuck for long enough.</summary>
    public DcsHealth? Last { get { lock (_tracker) return _last; } }

    /// <summary>The DCS processes <see cref="Last"/> is about (empty while nothing is offered): the page sends them back
    /// with End DCS, which ends only those (review 07).</summary>
    public IReadOnlyList<DcsInstance> Judged { get { lock (_tracker) return _judged; } }

    /// <summary>After each reading: whether a DCS runs (any health but NotRunning). Raised on the reading's thread, the
    /// watch's timer for its own readings: the app lowers its own priority while DCS runs (<see cref="FlightPriority"/>),
    /// also while its window is minimised and the page asks nothing.</summary>
    public event Action<bool>? RunningRead;

    /// <summary>Reads DCS now. <paramref name="running"/>: what the caller already knows, so the processes are not listed twice.</summary>
    public DcsHealth? Read(bool? running = null)
    {
        var health = running is { } known ? known ? DcsProcess.Health() : DcsHealth.NotRunning : DcsProcess.HealthIfRunning();
        // Which DCS looks stuck: listed only then (a healthy DCS is answered from its held window, without a listing).
        IReadOnlyList<DcsInstance> instances = health is DcsHealth.NoWindow or DcsHealth.NotResponding or DcsHealth.Crashed ? DcsProcess.Instances() : [];
        DcsHealth? last;
        lock (_tracker)
        {
            _last = last = _tracker.Update(health, _now(), instances);
            _judged = _last is null ? [] : _tracker.Instances;
        }
        RunningRead?.Invoke(health != DcsHealth.NotRunning);
        return last;
    }

    private void Tick()
    {
        // One reading at a time: asking a DCS that does not answer can take seconds.
        if (Interlocked.Exchange(ref _reading, 1) != 0) return;
        // A timer thread has nobody to report to: a reading that fails is missed, and the next one counts.
        try { Read(); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException or UnauthorizedAccessException) { }
        finally { Volatile.Write(ref _reading, 0); }
    }

    public void Dispose() => _timer?.Dispose();
}

/// <summary>What ending DCS did (<see cref="DcsProcess.EndAll"/>): how many DCS.exe ended, how many Windows refused to end
/// (access denied: a DCS with administrator rights, GitHub #21) and how many were told to end and were still there 5 s later.
/// <paramref name="Exited"/>: DCS.exe entries that had already exited and were only still listed (GitHub #49).
/// <paramref name="Restarted"/>: a DCS other than the one End DCS warned about runs now, so nothing was ended (review 07).</summary>
public sealed record DcsEndResult(int Ended, int Denied, int Lingering, int Exited = 0, bool Restarted = false)
{
    /// <summary>Nothing was there to end: every DCS.exe Windows still listed had already exited.</summary>
    public bool OnlyExited => Exited > 0 && Ended == 0 && Denied == 0 && Lingering == 0 && !Restarted;
}

/// <summary>A DCS main window as <see cref="DcsProcess.Classify"/> reads it.</summary>
public sealed record DcsWindow(string? Class, string? Title, bool Responding);

/// <summary>One DCS.exe as Windows lists it. The process list can hold a DCS that has already exited: while another
/// program (OpenKneeboard, for example) keeps a handle to it, Windows keeps the entry, with no threads and no window
/// (GitHub #49). <see cref="Exited"/> tells it apart; everything else is read only when asked (a window check can take seconds).</summary>
public interface IDcsProcessEntry : IDisposable
{
    int Pid { get; }
    /// <summary>Its Windows session; -1 when it cannot be read.</summary>
    int SessionId { get; }
    /// <summary>It has ended and is only still listed. False when that cannot be told: then it counts as running.</summary>
    bool Exited { get; }
    string? ImagePath();
    /// <summary>When it started, in UTC ticks; 0 when that cannot be read (then its id alone identifies it).</summary>
    long StartTicks() => 0;
    /// <summary>Its command line; null when it cannot be read (then it counts as a game DCS, as before GitHub #62).</summary>
    string? CommandLine() => null;
    /// <summary>Null: it has no main window. Throws <see cref="System.ComponentModel.Win32Exception"/> or
    /// <see cref="InvalidOperationException"/> when the window cannot be read.</summary>
    DcsWindow? MainWindow();
    /// <summary>Ends it and waits up to <paramref name="wait"/>; true when it is gone. Throws Win32Exception 5 when refused.</summary>
    bool Kill(TimeSpan wait);
}

/// <summary>The running DCS processes, in one place: every "is DCS running" check asks here.</summary>
public static class DcsProcess
{
    /// <summary>Every DCS.exe Windows lists, exited or not. Replaceable so tests read a fake process list (a DCS that has
    /// exited but is still listed, one with no window, a crash window) through the same code as the real one.</summary>
    public static Func<IReadOnlyList<IDcsProcessEntry>> Source { get; set; } = ListSystem;

    /// <summary>Replaceable so tests never depend on a DCS running on the build machine.</summary>
    public static Func<IReadOnlyList<RunningDcs>> Provider { get; set; } = ReadRunning;

    public static IReadOnlyList<RunningDcs> Running() => Provider();

    /// <summary>A DCS runs. While one found by the last listing has not exited, the answer is that one (one handle, opened
    /// then and closed the moment it exits): the page asks every 4 s and the Engine and Audio pages every 5 s, and a listing
    /// reads every DCS.exe's command line from its memory. Without a held DCS the processes are listed as before.</summary>
    public static bool AnyRunning()
    {
        // Tests replace the listing: they get it every time.
        if (!Equals(Provider, (Func<IReadOnlyList<RunningDcs>>)ReadRunning)) return Running().Count > 0;
        if (Volatile.Read(ref _held) is { } held && !held.Exited) return true;
        var running = Running();
        if (running.Count > 0) Hold(running[0].Pid);
        return running.Count > 0;
    }

    /// <summary>The DCS <see cref="AnyRunning"/> answers from; its wait closes the handle as soon as DCS exits, so this app
    /// never keeps an exited DCS listed (GitHub #49).</summary>
    private sealed class HeldDcs(Process process)
    {
        public Process Process => process;
        private int _exited;
        /// <summary>Its Windows session, read once: a process never changes session. Read again at every 8 s reading it
        /// cost a snapshot of every process and thread on the system (the held process's own information is dropped by
        /// the Refresh that finds its window again; audit 2026-12-14).</summary>
        public int SessionId { get { var known = Volatile.Read(ref _session); if (known != Unread) return known; known = SessionReader(process); if (known >= 0) Volatile.Write(ref _session, known); return known; } }
        private const int Unread = int.MinValue;
        private int _session = Unread;
        private RegisteredWaitHandle? _wait;
        public bool Exited => Volatile.Read(ref _exited) != 0;
        public void Watch()
        {
            var handle = new BoostRuntime.ProcessExitWaitHandle(process.SafeHandle);
            _wait = ThreadPool.RegisterWaitForSingleObject(handle, (_, _) => Release(handle), null, Timeout.Infinite, executeOnlyOnce: true);
        }
        public void Release(WaitHandle? handle = null)
        {
            if (Interlocked.Exchange(ref _exited, 1) != 0) return;
            Interlocked.CompareExchange(ref _held, null, this);
            _wait?.Unregister(null); handle?.Dispose(); process.Dispose();
        }
    }
    private static HeldDcs? _held;

    /// <summary>A held DCS that has not exited (tests).</summary>
    internal static bool Holding => Volatile.Read(ref _held) is { Exited: false };

    internal static void Hold(int pid)
    {
        Process? process = null;
        try
        {
            process = Process.GetProcessById(pid);
            if (HasExited(process)) return;
            var held = new HeldDcs(process); process = null;
            held.Watch();
            // Another caller held one meanwhile: that one stays. One that has exited is replaced.
            var current = Volatile.Read(ref _held);
            if (current is { Exited: false } || Interlocked.CompareExchange(ref _held, held, current) != current) held.Release();
        }
        // Not opened (it exited meanwhile, access denied): the next call lists the processes again.
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception or NotSupportedException) { }
        finally { process?.Dispose(); }
    }

    /// <summary>A DCS of this Windows session runs (one whose session is unknown counts): what End DCS can end, so what
    /// says whether it ended. Another signed-in user's DCS is left alone (<see cref="InThisSession(int)"/>).</summary>
    public static bool AnyRunningHere() => Running().Any(r => r.SessionId < 0 || InThisSession(r.SessionId));

    /// <summary>How the running DCS looks from outside. Replaceable for tests, like <see cref="Provider"/>.</summary>
    public static Func<DcsHealth> HealthProvider { get; set; } = ReadHealth;
    public static DcsHealth Health() => HealthProvider();

    /// <summary><see cref="Health"/>, or NotRunning without a running DCS, from one listing of the processes when both
    /// readers are the system's own: <see cref="ReadHealth"/> lists them itself and says NotRunning when no DCS runs, so
    /// <see cref="AnyRunning"/> before it would list them twice (every 8 s, DcsStuckWatch). While a DCS is held
    /// (<see cref="AnyRunning"/>) and its window answers, that window is the answer, without listing the processes: a
    /// healthy DCS of this session is what <see cref="ReadHealth"/> would also answer. Anything else lists them.</summary>
    public static DcsHealth HealthIfRunning()
    {
        if (!(Equals(Provider, (Func<IReadOnlyList<RunningDcs>>)ReadRunning) && Equals(HealthProvider, (Func<DcsHealth>)ReadHealth)))
            return AnyRunning() ? Health() : DcsHealth.NotRunning;
        if (HeldHealthy()) return DcsHealth.Healthy;
        return ReadHealth(hold: Equals(Source, (Func<IReadOnlyList<IDcsProcessEntry>>)ListSystem));
    }

    /// <summary>The DCS <see cref="AnyRunning"/> holds, as a process entry that does not own it (its Dispose does nothing);
    /// null when none is held. Replaceable for tests.</summary>
    internal static Func<IDcsProcessEntry?> HeldEntry { get; set; } = () => Volatile.Read(ref _held) is { Exited: false } held ? new SystemEntry(held.Process, owned: false, session: () => held.SessionId) : null;

    /// <summary>A process's Windows session: Windows' answer for that one process (ProcessIdToSessionId), or, when it is
    /// refused, <see cref="Process.SessionId"/> as before (which reads a snapshot of every process and thread on the
    /// system when the process was not found by a listing); -1 when neither can be read. Replaceable for tests.</summary>
    internal static Func<Process, int> SessionReader { get; set; } = ReadSession;
    internal static int ReadSession(Process process)
    {
        try
        {
            if (ProcessIdToSessionId((uint)process.Id, out var session)) return (int)session;
            return process.SessionId;
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException) { return -1; }
    }
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool ProcessIdToSessionId(uint processId, out uint sessionId);

    /// <summary>True when the held DCS is of this session, still runs, is not a dedicated server and its window answers.</summary>
    internal static bool HeldHealthy()
    {
        try
        {
            using var entry = HeldEntry();
            if (entry is null || entry.Exited || !InThisSession(entry) || IsServer(entry)) return false;
            return entry.MainWindow() is { } window && Classify(window.Class, window.Title, window.Responding) == DcsHealth.Healthy;
        }
        // It exited and was released meanwhile, or its window cannot be read: the processes are listed.
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { return false; }
    }

    /// <summary>Ends every DCS.exe (the user asked for it, for a DCS that is stuck) and waits a moment for them to go.
    /// Replaceable for tests, like <see cref="Provider"/>.</summary>
    public static Func<DcsEndResult> Ender { get; set; } = EndProcesses;
    public static DcsEndResult EndAll() => Ender();

    /// <summary>Whether a process runs in this Windows session. Another signed-in user's DCS (fast user switching) has no
    /// window here, so it would look stuck, and the elevated End DCS could end it: it is neither read nor ended, as Free
    /// VRAM never closes another session's programs.</summary>
    internal static bool InThisSession(int sessionId) => sessionId == CurrentSession.Value;
    private static readonly Lazy<int> CurrentSession = new(() => { using var self = Process.GetCurrentProcess(); return self.SessionId; });
    /// <summary>One whose session cannot be read is not this pilot's to judge or end (it exited meanwhile, as a rule).</summary>
    private static bool InThisSession(IDcsProcessEntry entry) => entry.SessionId >= 0 && InThisSession(entry.SessionId);

    /// <summary>Reads the process list from <see cref="Source"/> and disposes it after <paramref name="read"/>.</summary>
    private static T WithEntries<T>(Func<IReadOnlyList<IDcsProcessEntry>, T> read)
    {
        var entries = Source();
        try { return read(entries); }
        finally { foreach (var entry in entries) entry.Dispose(); }
    }

    /// <summary>The <see cref="Ender"/> over <see cref="Source"/>: a DCS that has already exited is counted, never ended.</summary>
    internal static DcsEndResult EndProcesses() => WithEntries(entries =>
    {
        int ended = 0, denied = 0, lingering = 0, exited = 0;
        foreach (var entry in entries.Where(InThisSession))
            try
            {
                if (entry.Exited) { exited++; continue; }
                // A dedicated server (GitHub #62) is never ended: End DCS is for the game.
                if (IsServer(entry)) continue;
                if (entry.Kill(TimeSpan.FromSeconds(5))) ended++; else lingering++;
            }
            // Access denied (GitHub #21): DCS has administrator rights this app does not have (started elevated, or set
            // to run as administrator), or it is already ending and hangs there.
            catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == ErrorAccessDenied) { denied++; }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { }
        return new DcsEndResult(ended, denied, lingering, exited);
    });

    /// <summary>Ends DCS as <see cref="EndAll"/> does, unless it looks healthy now: it was offered because it looked stuck,
    /// and a DCS that only took long to load a mission may answer again before the pilot confirms. Null: left running.</summary>
    /// <param name="judged">The DCS processes the warning was about (<see cref="DcsStuckWatch.Judged"/>): only those are
    /// ended, and only while they still look stuck; a DCS started since means nothing is ended
    /// (<see cref="DcsEndResult.Restarted"/>, review 07). Null: every DCS of this session, as before.</param>
    public static DcsEndResult? EndStuck(IReadOnlyCollection<DcsInstance>? judged = null) =>
        judged is null ? Health() == DcsHealth.Healthy ? null : EndAll() : EndJudged(judged);

    /// <summary>What End DCS says when the DCS it warned about is no longer the one running.</summary>
    public const string RestartedMessage = "DCS restarted meanwhile; nothing was ended.";

    /// <summary>The DCS processes of this session that are judged and ended (not exited, not a dedicated server).</summary>
    private static IDcsProcessEntry[] Judgeable(IEnumerable<IDcsProcessEntry> entries) => entries.Where(e => !e.Exited && InThisSession(e) && !IsServer(e)).ToArray();
    private static DcsInstance InstanceOf(IDcsProcessEntry entry) => new(entry.Pid, entry.StartTicks());

    /// <summary>The DCS processes this session's health reading judges, by id and start time. Replaceable for tests.</summary>
    public static Func<IReadOnlyList<DcsInstance>> InstancesProvider { get; set; } = ReadInstances;
    public static IReadOnlyList<DcsInstance> Instances() => InstancesProvider();
    internal static IReadOnlyList<DcsInstance> ReadInstances() => WithEntries(entries => (IReadOnlyList<DcsInstance>)Judgeable(entries).Select(InstanceOf).ToArray());

    /// <summary><see cref="EndStuck"/> for the DCS processes the warning was about, over <see cref="Source"/>.</summary>
    internal static DcsEndResult? EndJudged(IReadOnlyCollection<DcsInstance> judged) => WithEntries(entries =>
    {
        var mine = Judgeable(entries);
        // A DCS not among those judged started after the warning (or the old one's id was reused): the pilot confirmed
        // ending another DCS, so nothing is ended.
        if (mine.Any(e => !judged.Any(InstanceOf(e).Same))) return new DcsEndResult(0, 0, 0, Restarted: true);
        // The judged ones that are gone had exited on their own.
        var exited = judged.Count(j => !mine.Any(e => InstanceOf(e).Same(j)));
        // One that answers again (a long mission load) keeps them all running, as one healthy DCS did before.
        if (mine.Any(e => EntryHealth(e) == DcsHealth.Healthy)) return null;
        int ended = 0, denied = 0, lingering = 0;
        foreach (var entry in mine)
            try { if (entry.Kill(TimeSpan.FromSeconds(5))) ended++; else lingering++; }
            catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == ErrorAccessDenied) { denied++; }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { }
        return new DcsEndResult(ended, denied, lingering, exited);
    });

    /// <summary>What End DCS tells the pilot when it went well.</summary>
    public static string EndedMessage(DcsEndResult result) => result.OnlyExited || result is { Ended: 0, Denied: 0, Lingering: 0 }
        ? "DCS had already closed."
        : "DCS ended.";

    /// <summary>The CLI command <see cref="ElevatedEndStart"/> runs, and its exit codes.</summary>
    public const string EndCommand = "end-dcs";
    /// <summary>The option of <see cref="EndCommand"/> naming the DCS processes to end (<see cref="DcsInstance.ParseList"/>).</summary>
    public const string InstancesOption = "--instances";
    public const int EndedCode = 0, NotEndedCode = 1, HealthyCode = 2, RestartedCode = 3;

    /// <summary>The elevated <c>DcsVr.Cli end-dcs</c> (one Windows prompt) for a DCS this app may not end itself
    /// (<see cref="DcsEndResult.Denied"/>); null without the CLI. It ends DCS only if it still looks stuck from there,
    /// and with <paramref name="judged"/> only those processes.</summary>
    public static ProcessStartInfo? ElevatedEndStart(string? cliDirectory = null, IReadOnlyCollection<DcsInstance>? judged = null)
    {
        var directory = cliDirectory ?? AppContext.BaseDirectory;
        var cli = new[] { "DcsVr.Cli.exe", "DcsVr.Cli" }.Select(name => Path.Combine(directory, name)).FirstOrDefault(File.Exists);
        if (cli is null) return null;
        var start = new ProcessStartInfo(cli) { WorkingDirectory = Path.GetDirectoryName(cli)!, UseShellExecute = true, Verb = "runas", WindowStyle = ProcessWindowStyle.Hidden };
        start.ArgumentList.Add(EndCommand);
        if (judged is not null) { start.ArgumentList.Add(InstancesOption); start.ArgumentList.Add(string.Join(",", judged)); }
        return start;
    }

    /// <summary>The <see cref="EndCommand"/> command: ends a DCS that still looks stuck; the exit code says how it went.</summary>
    public static int EndFromCommand(TextWriter output, IReadOnlyCollection<DcsInstance>? judged = null)
    {
        if (EndStuck(judged) is not { } result) { output.WriteLine("DCS is responding, so it was not ended."); return HealthyCode; }
        if (result.Restarted) { output.WriteLine(RestartedMessage); return RestartedCode; }
        output.WriteLine($"DCS.exe ended: {result.Ended}, refused: {result.Denied}, still closing: {result.Lingering}, already exited: {result.Exited}.");
        return AnyRunningHere() ? NotEndedCode : EndedCode;
    }

    /// <summary>What End DCS tells the pilot when DCS is still running after it. <paramref name="result"/>: this app's own
    /// try; <paramref name="elevatedExit"/>: the exit code of the elevated try (<see cref="ElevatedEndStart"/>), null when
    /// none ran; <paramref name="declined"/>: the Windows prompt for it was declined. Null: nothing to tell (it ended).</summary>
    public static string? EndFailure(DcsEndResult result, bool stillRunning, int? elevatedExit = null, bool declined = false)
    {
        const string manual = " End DCS.exe in Task Manager's Details tab.";
        if (elevatedExit == HealthyCode) return "DCS is responding again, so it was not ended.";
        if (result.Restarted || elevatedExit == RestartedCode) return RestartedMessage;
        if (!stillRunning) return null;
        if (declined) return "DCS runs with administrator rights, so ending it needs your permission, and the Windows prompt was declined." + manual;
        if (elevatedExit is not null) return "Windows did not let DCS end, even with administrator rights. It may be hanging while it closes: wait a minute, or restart Windows if it stays." + manual;
        if (result.Denied > 0) return "DCS runs with administrator rights, so Windows does not let DCS Control end it." + manual;
        if (result.Lingering > 0) return "DCS was told to end but is still closing. Wait a minute; if it stays, end DCS.exe in Task Manager's Details tab.";
        return "Windows did not let DCS Control end DCS." + manual;
    }

    private const int ErrorAccessDenied = 5;

    /// <summary>A DCS with no window at all (what ending it from Task Manager's app list can leave behind, GitHub #21),
    /// whose window does not answer Windows, or that crashed and still shows its crash window. One healthy DCS among
    /// several counts as healthy; of the others the most telling state wins (crashed, then not responding, then no window).</summary>
    /// <remarks>A DCS that has exited but is still listed (another program holds a handle to it, GitHub #49) is not
    /// running: it has no window, so it would otherwise read as "no window" for ever.</remarks>
    internal static DcsHealth ReadHealth() => ReadHealth(hold: false);

    /// <param name="hold">Hold the first game DCS found (<see cref="Hold"/>), so the next reading can ask its window alone.</param>
    private static DcsHealth ReadHealth(bool hold) => WithEntries(entries =>
    {
        // A dedicated server has no game window to judge (GitHub #62).
        var live = entries.Where(e => !e.Exited && !IsServer(e)).ToArray();
        if (hold && live.Length > 0 && !Holding) Hold(live[0].Pid);
        // Another session's DCS is running, but not this pilot's to judge (it has no window here): healthy, never offered.
        var mine = live.Where(InThisSession).ToArray();
        if (live.Length == 0) return DcsHealth.NotRunning;
        if (mine.Length == 0) return DcsHealth.Healthy;
        var worst = DcsHealth.NoWindow;
        static int Rank(DcsHealth health) => health switch { DcsHealth.Crashed => 2, DcsHealth.NotResponding => 1, _ => 0 };
        foreach (var entry in mine)
        {
            var one = EntryHealth(entry);
            if (one == DcsHealth.Healthy) return DcsHealth.Healthy;
            if (Rank(one) > Rank(worst)) worst = one;
        }
        return worst;
    });

    /// <summary>One DCS from its main window; one whose window cannot be read counts as healthy (never judged stuck).</summary>
    private static DcsHealth EntryHealth(IDcsProcessEntry entry)
    {
        try { return entry.MainWindow() is { } window ? Classify(window.Class, window.Title, window.Responding) : DcsHealth.NoWindow; }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { return DcsHealth.Healthy; }
    }

    /// <summary>What a DCS with a main window is, from that window. When DCS crashes the game window (class "DCS") goes
    /// and a standard dialog (class "#32770") titled "DCS Crash" takes its place, then "DCS failure" once the report is
    /// declined; it answers Windows and stays until someone closes it (measured on DCS 2.9.31, 2026-11-17). Any other
    /// dialog, such as a message box at start-up, is not called a crash.</summary>
    public static DcsHealth Classify(string? windowClass, string? title, bool responding) =>
        windowClass == CrashDialogClass && title is not null && CrashTitles.Any(t => title.StartsWith(t, StringComparison.OrdinalIgnoreCase)) ? DcsHealth.Crashed
        : responding ? DcsHealth.Healthy : DcsHealth.NotResponding;

    private static readonly string[] CrashTitles = ["DCS Crash", "DCS failure"];
    private const string CrashDialogClass = "#32770";

    /// <summary>Whether <see cref="Classify"/> looks at the title of a window of this class: only a standard dialog's
    /// (the crash window). The game window's title is not asked for: reading it is a message DCS's window thread must
    /// answer, at every 8 s reading of the watch (audit 2026-12-14).</summary>
    internal static bool ReadsTitle(string? windowClass) => windowClass == CrashDialogClass;

    /// <summary>Whether DCS's window answers, asked as <see cref="Process.Responding"/> asks (WM_NULL, 5 s). A DCS with
    /// administrator rights may refuse that message from this app (Windows' privilege isolation: access denied), which
    /// Process.Responding takes for "not responding", so a healthy elevated DCS would be offered for ending. Then
    /// Windows' own hung-window check, which works across that boundary, decides.</summary>
    private static bool Responds(IntPtr window)
    {
        if (SendMessageTimeout(window, 0 /* WM_NULL */, IntPtr.Zero, IntPtr.Zero, 0x0002 /* SMTO_ABORTIFHUNG */, 5000, out _) != IntPtr.Zero) return true;
        return Marshal.GetLastWin32Error() == ErrorAccessDenied && !IsHungAppWindow(window);
    }

    [DllImport("user32.dll", SetLastError = true)] private static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, IntPtr lParam, uint flags, uint timeoutMs, out IntPtr result);
    [DllImport("user32.dll")] private static extern bool IsHungAppWindow(IntPtr window);

    private static string? WindowClass(IntPtr window)
    {
        var name = new char[64]; var length = GetClassName(window, name, name.Length);
        return length > 0 ? new string(name, 0, length) : null;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr window, [Out] char[] name, int count);

    /// <summary>The <see cref="Provider"/> over <see cref="Source"/>: only DCS.exe that have not exited (GitHub #49) and
    /// are not a dedicated server (GitHub #62, listed with the helpers instead).</summary>
    internal static IReadOnlyList<RunningDcs> ReadRunning() => WithEntries(entries =>
    {
        var running = new List<RunningDcs>(entries.Count);
        foreach (var entry in entries.Where(e => !e.Exited && !IsServer(e)))
        {
            string? image = null;
            try { image = entry.ImagePath(); }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException) { }
            running.Add(new(entry.Pid, image, entry.SessionId));
        }
        return (IReadOnlyList<RunningDcs>)running;
    });

    /// <summary>Whether a process Windows lists has already exited: its exit code is no longer STILL_ACTIVE (what
    /// <see cref="Process.HasExited"/> asks, through a handle that may wait). When that handle cannot be had (access
    /// denied), the threads of the listing decide: an exited process keeps none. When neither can be read it counts
    /// as running, as before.</summary>
    public static bool HasExited(Process process)
    {
        try { return process.HasExited; }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException)
        {
            // The listing's own thread list (no Refresh: that would read the process again by its id).
            try { return process.Threads.Count == 0; }
            catch (Exception f) when (f is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { return false; }
        }
    }

    /// <summary>DCS's other programs in its bin folder: the updater (also a repair) and the dedicated server. They hold
    /// files of that bin folder open, or are about to replace them, so writing there waits for them as for DCS.exe. Not
    /// "DCS running" anywhere else: End DCS never ends them, and they have no game window to judge.</summary>
    public static readonly IReadOnlyList<string> BinHelperNames = ["DCS_updater", "DCS_server"];

    /// <summary>The running <see cref="BinHelperNames"/> programs (not exited), with their image path when it can be
    /// read. Replaceable for tests, like <see cref="Provider"/>.</summary>
    public static Func<IReadOnlyList<RunningDcsHelper>> HelperProvider { get; set; } = ReadHelpers;
    public static IReadOnlyList<RunningDcsHelper> RunningHelpers() => HelperProvider();

    /// <summary>What to tell the pilot when <paramref name="helper"/> keeps an action from going ahead: the updater any
    /// change to its install, the dedicated server a write into its bin folder.</summary>
    public static string HelperMessage(RunningDcsHelper helper) =>
        helper.Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase)
            ? "DCS_updater.exe is running: DCS is being updated or repaired. Let it finish, then try again."
            : $"{helper.FileName} (DCS's dedicated server) is running, and files in DCS's bin folder can't change while it runs. Close it, then try again.";

    /// <summary>What to tell the pilot when a dedicated server uses the Saved Games folder an action writes to.</summary>
    public static string SavedGamesMessage(RunningDcsHelper helper) =>
        $"{helper.FileName} (DCS's dedicated server) is running with the Saved Games folder {helper.SavedGames}, which this change writes to. Close it, then try again.";

    /// <summary>The Checks page's line for <paramref name="helper"/> (ControlService.EnsureDcsClosed decides what it blocks).</summary>
    public static string HelperCheck(RunningDcsHelper helper) =>
        helper.Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase)
            ? HelperMessage(helper)
            : $"{helper.FileName} (DCS's dedicated server) is running. Launch DCS works next to it; only a change to files in DCS's bin folder (DLSS 5's files) waits until it is closed.";

    /// <summary>The <see cref="RunningDcsHelper.Name"/> of a DCS.exe started as a dedicated server.</summary>
    public const string ServerName = "DCS";

    /// <summary>How a DCS.exe was started, from its command line: a dedicated server (--server, -server, --norender,
    /// -norender; DCSServerBot and the DCS wiki start servers this way) and the -w Saved Games folder. Null when there is
    /// no command line to read.</summary>
    public static DcsCommandLine? ParseCommandLine(string? commandLine)
    {
        if (string.IsNullOrWhiteSpace(commandLine)) return null;
        var tokens = Tokens(commandLine);
        var server = false; string? savedGames = null;
        // The first token is the program itself, unless the line holds arguments only.
        for (var i = 0; i < tokens.Count; i++)
        {
            var token = tokens[i];
            if (token.Equals("--server", StringComparison.OrdinalIgnoreCase) || token.Equals("-server", StringComparison.OrdinalIgnoreCase)
                || token.Equals("--norender", StringComparison.OrdinalIgnoreCase) || token.Equals("-norender", StringComparison.OrdinalIgnoreCase)) server = true;
            else if ((token.Equals("-w", StringComparison.OrdinalIgnoreCase) || token.Equals("--w", StringComparison.OrdinalIgnoreCase)) && i + 1 < tokens.Count)
                savedGames = tokens[++i];
        }
        return new(server, string.IsNullOrWhiteSpace(savedGames) ? null : savedGames.Trim());
    }

    /// <summary>Command-line tokens split on white space, with double quotes grouping (enough for DCS's own switches).</summary>
    internal static List<string> Tokens(string line)
    {
        var tokens = new List<string>(); var current = new System.Text.StringBuilder(); var quoted = false; var any = false;
        foreach (var c in line)
        {
            if (c == '"') { quoted = !quoted; any = true; continue; }
            if (!quoted && char.IsWhiteSpace(c)) { if (any) tokens.Add(current.ToString()); current.Clear(); any = false; continue; }
            current.Append(c); any = true;
        }
        if (any) tokens.Add(current.ToString());
        return tokens;
    }

    /// <summary>A DCS.exe started as a dedicated server. One whose command line cannot be read (another user's, a
    /// protected process) is a game DCS, as before.</summary>
    internal static bool IsServer(IDcsProcessEntry entry) => ReadCommandLine(entry)?.Server == true;
    /// <summary><see cref="IsServer(IDcsProcessEntry)"/> for a process id (CPU Boost's candidates).</summary>
    internal static bool IsServerProcess(int pid)
    {
        try { return ParseCommandLine(FreeVram.CommandLine(pid))?.Server == true; }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException or UnauthorizedAccessException) { return false; }
    }

    private static DcsCommandLine? ReadCommandLine(IDcsProcessEntry entry)
    {
        try { return ParseCommandLine(entry.CommandLine()); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The running DCS.exe dedicated servers over <see cref="Source"/> (not exited), as helpers.</summary>
    internal static IReadOnlyList<RunningDcsHelper> ReadServers() => WithEntries(entries =>
    {
        var found = new List<RunningDcsHelper>();
        foreach (var entry in entries.Where(e => !e.Exited))
        {
            if (ReadCommandLine(entry) is not { Server: true } line) continue;
            string? image = null;
            try { image = entry.ImagePath(); }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException) { }
            found.Add(new(entry.Pid, ServerName, image, line.SavedGames));
        }
        return (IReadOnlyList<RunningDcsHelper>)found;
    });

    internal static IReadOnlyList<RunningDcsHelper> ReadHelpers()
    {
        var found = new List<RunningDcsHelper>(ReadServers());
        foreach (var name in BinHelperNames)
        {
            foreach (var process in ProcessList.ByName(name))
                using (process)
                {
                    if (HasExited(process)) continue;
                    string? image = null;
                    try { image = SystemPaths.ProcessImagePath(process.Id); }
                    catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException) { }
                    found.Add(new(process.Id, name, image));
                }
        }
        return found;
    }

    private static IReadOnlyList<IDcsProcessEntry> ListSystem() => ListSystem("DCS");

    /// <summary>The running processes of one image name, as the app reads DCS.exe. Any name but "DCS" is a test's own
    /// stand-in program: its real-process tests set <see cref="Source"/> to it and never see a DCS.</summary>
    internal static IReadOnlyList<IDcsProcessEntry> ListSystem(string name) =>
        ProcessList.ByName(name).Select(p => (IDcsProcessEntry)new SystemEntry(p)).ToArray();

    /// <param name="owned">False for the held DCS: Dispose leaves the process open, and its window is read afresh
    /// (a <see cref="Process"/> keeps the main window it read first).</param>
    /// <param name="session">Its session when already known (the held DCS's, read once); null: from the process, which
    /// for a listed one comes with the listing.</param>
    private sealed class SystemEntry(Process process, bool owned = true, Func<int>? session = null) : IDcsProcessEntry
    {
        private bool? _exited;
        public int Pid => process.Id;
        public int SessionId
        {
            get
            {
                if (session is not null) return session();
                try { return process.SessionId; }
                catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException) { return -1; }
            }
        }
        public bool Exited => _exited ??= HasExited(process);
        public string? ImagePath() => SystemPaths.ProcessImagePath(process.Id);
        public long StartTicks()
        {
            try { return process.StartTime.ToUniversalTime().Ticks; }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { return 0; }
        }
        // Read once per listing: every reader of this entry asks.
        private string? _commandLine; private bool _commandLineRead;
        public string? CommandLine()
        {
            if (!_commandLineRead) { _commandLine = KnownCommandLine(process); _commandLineRead = true; }
            return _commandLine;
        }
        /// <summary>A process's command line never changes: read from its memory once per process (its id and start time),
        /// not at every listing (the stuck watch lists DCS every 8 s).</summary>
        private static string? KnownCommandLine(Process process)
        {
            long started;
            try { started = process.StartTime.Ticks; }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { return FreeVram.CommandLine(process.Id); }
            var key = (process.Id, started);
            lock (CommandLines) if (CommandLines.TryGetValue(key, out var known)) return known;
            var line = FreeVram.CommandLine(process.Id);
            // Unread (null) is asked again next time.
            // An empty read (a process still starting) is asked again too, so the server check (#62) can correct itself.
            if (!string.IsNullOrEmpty(line)) lock (CommandLines) { if (CommandLines.Count >= 16) CommandLines.Clear(); CommandLines[key] = line; }
            return line;
        }
        private static readonly Dictionary<(int Pid, long Started), string> CommandLines = [];
        public DcsWindow? MainWindow()
        {
            // Refresh drops only what the Process keeps (its main window, its listing information): the held DCS's session
            // is read once (HeldDcs.SessionId), so nothing here reads a snapshot of the system's processes again.
            if (!owned) process.Refresh();
            var window = process.MainWindowHandle;
            if (window == IntPtr.Zero) return null;
            var windowClass = WindowClass(window);
            return new DcsWindow(windowClass, ReadsTitle(windowClass) ? process.MainWindowTitle : null, Responds(window));
        }
        public bool Kill(TimeSpan wait) { process.Kill(); return process.WaitForExit(wait); }
        public void Dispose() { if (owned) process.Dispose(); }
    }
}
