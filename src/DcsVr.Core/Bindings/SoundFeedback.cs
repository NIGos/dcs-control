using System.Text;
using System.Text.RegularExpressions;

namespace DcsVr.Core.Bindings;

/// <summary>Where the modules inside DCS write what an in-flight key did, for the applied profile.</summary>
/// <param name="EngineFolder">Saved Games' Scripts\DcsQvCull.</param>
/// <param name="PupilFolder">The applied profile's Pupil shift layer.</param>
/// <param name="QuadViewsFolder">The Quad Views layer's log folder.</param>
/// <param name="CheekyFolder">DCS's bin\CheekyFoveatedDLSS.</param>
internal sealed record FlightLogs(string? EngineFolder, string? PupilFolder, string? QuadViewsFolder, string? CheekyFolder)
{
    public static FlightLogs Of(AppliedProfile applied) => new(
        applied.OptionsPath is { } options ? EngineOptimizations.ModuleDirectory(options) : null,
        Path.GetDirectoryName(applied.ProfilePath) is { } profile ? Path.Combine(profile, PupilShiftStatus.FolderName) : null,
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Quad-Views-Foveated"),
        Path.GetDirectoryName(applied.Executable) is { } bin ? Path.Combine(bin, "CheekyFoveatedDLSS") : null);

    // With "<pid>" in the name: a DCS that started while an earlier one still held the log (EngineOptimizations.ModuleLog).
    private const string EngineLog = @"^DcsQvCull(\.[0-9]+)?\.log$", PupilLog = @"^PupilShift(\.[0-9]+)?\.log$";

    /// <summary>For each key with a state: its log, and the line its module writes once the change is made, with the word
    /// that says which state. A press the module refuses ("stay OFF", "hotkey ignored") has another line.</summary>
    private static readonly Dictionary<string, (Func<FlightLogs, string?> Folder, string Log, Regex Line)> Known = new()
    {
        ["engineToggleKey"] = (l => l.EngineFolder, EngineLog, new(@" hotkey: engine optimizations (ON|OFF)$")),
        ["colorModeKey"] = (l => l.EngineFolder, EngineLog, new(@" hotkey: colour mode ([0-2]) \(")),
        ["audioToggleKey"] = (l => l.EngineFolder, EngineLog, new(@" audio: kill switch \([^)]*\): binaural (ON|OFF)\b")),
        ["pupilShiftToggleKey"] = (l => l.PupilFolder, PupilLog, new(@"hotkey: correction (ON|OFF)$")),
        ["depthBoostToggleKey"] = (l => l.PupilFolder, PupilLog, new(@"hotkey: depth boost (ON|OFF)$")),
        ["farDepthToggleKey"] = (l => l.QuadViewsFolder, @"^Quad-Views-Foveated\.log$", new(@"DCSVR Far depth: switched (on|off) by the key")),
        ["neuralToggleKey"] = (l => l.CheekyFolder, @"^CheekyFoveatedDLSS-Host\.log$", new(@"DLSS-NR hotkey toggled enabled=(yes|no)")),
    };

    /// <summary>The logs of a key as they are now, by name.</summary>
    public IReadOnlyList<string> Files(string action)
    {
        if (!Known.TryGetValue(action, out var known) || known.Folder(this) is not { } folder) return [];
        try { return [.. Directory.EnumerateFiles(folder, "*.log").Where(f => Regex.IsMatch(Path.GetFileName(f), known.Log, RegexOptions.IgnoreCase))]; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return []; }
    }

    /// <summary>The <see cref="SoundSlot"/> a log line confirms for a key, or null.</summary>
    public static string? State(string action, string line) =>
        Known.TryGetValue(action, out var known) && known.Line.Match(line.TrimEnd('\r')) is { Success: true } match ? match.Groups[1].Value switch
        {
            "ON" or "on" or "yes" => "on", "OFF" or "off" or "no" or "0" => "off", "1" => "fix", "2" => "enhanced", _ => null
        } : null;
}

/// <summary>The sounds of the combinations in flight. A key whose state its module tells sounds only when that module says
/// in its log that it changed, so an "on" is always an on; the others when Windows took the press. Never on the thread that
/// presses, which only says what to expect.</summary>
internal sealed class SoundFeedback : IDisposable
{
    /// <summary>DLSS 5's log is written up to a second late, and its first start can hold the frame.</summary>
    internal const int Patience = 3000;
    private const int Look = 25, MaxRead = 1 << 20;

    private sealed class Expected(IReadOnlyDictionary<string, string> sounds) { public IReadOnlyDictionary<string, string> Sounds = sounds; public long Until = long.MaxValue; public Dictionary<string, long> Read = []; }
    private readonly Func<FlightLogs?> _logs;
    private readonly Action<string> _play;
    private readonly Func<long> _now;
    private readonly Lock _lock = new();
    private readonly Dictionary<string, Expected> _expected = [];
    private readonly AutoResetEvent _wake = new(false);
    private readonly Thread? _thread;
    private volatile bool _closed;

    public SoundFeedback(Func<FlightLogs?> logs, Action<string> play, Func<long>? now = null, bool start = true)
    {
        _logs = logs; _play = play; _now = now ?? (() => Environment.TickCount64);
        if (!start) return;
        _thread = new(() => { while (!_closed) if (!Poll()) _wake.WaitOne(); else Thread.Sleep(Look); }) { IsBackground = true, Name = "Combination sounds" };
        _thread.Start();
    }

    /// <summary>Before the bridge key goes down: only what the module writes from now on counts.</summary>
    public void Before(KeyBinding binding)
    {
        if (binding.Sounds is not { Count: > 0 } sounds || sounds.ContainsKey(SoundSlot.Pressed)) return;
        lock (_lock)
        {
            // Still waiting for the press before: its line is not skipped, and each line sounds once.
            if (_expected.TryGetValue(binding.Action, out var waiting)) { waiting.Until = long.MaxValue; waiting.Sounds = sounds; }
            else if (_logs() is { } logs)
            {
                var expected = new Expected(sounds);
                foreach (var file in logs.Files(binding.Action)) expected.Read[file] = Length(file);
                if (expected.Read.Count > 0) _expected[binding.Action] = expected;
            }
        }
        _wake.Set();
    }

    public void After(KeyBinding binding, BridgePress result)
    {
        if (result == BridgePress.Pressed && binding.Sounds?.GetValueOrDefault(SoundSlot.Pressed) is { } sound) _play(sound);
        lock (_lock) if (_expected.TryGetValue(binding.Action, out var expected)) expected.Until = _now() + Patience;
    }

    /// <summary>Looks once at the logs of the keys that wait. False when none does.</summary>
    internal bool Poll()
    {
        var play = new List<string>(); bool waiting;
        lock (_lock)
        {
            foreach (var (action, expected) in _expected.ToArray())
            {
                string? state = null;
                foreach (var file in expected.Read.Keys.ToArray())
                    foreach (var line in NewLines(file, expected)) state = FlightLogs.State(action, line) ?? state;
                if (state is not null && expected.Sounds.GetValueOrDefault(state) is { } sound) play.Add(sound);
                if (_now() >= expected.Until) _expected.Remove(action);
            }
            waiting = _expected.Count > 0;
        }
        play.ForEach(_play);
        return waiting;
    }

    private static FileStream Open(string file) => new(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
    // Asked of the file itself: the folder's listing shows the size of an open log late.
    private static long Length(string file)
    {
        try { using var stream = Open(file); return stream.Length; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return 0; }
    }

    private static string[] NewLines(string file, Expected expected)
    {
        try
        {
            using var stream = Open(file); var at = expected.Read[file];
            if (stream.Length < at) at = 0; // a new log
            if (stream.Length == at) { expected.Read[file] = at; return []; }
            stream.Position = at = Math.Max(at, stream.Length - MaxRead);
            var bytes = new byte[stream.Length - at]; stream.ReadExactly(bytes);
            var end = Array.LastIndexOf(bytes, (byte)'\n') + 1; // a line still being written waits for its end
            expected.Read[file] = at + end;
            return Encoding.UTF8.GetString(bytes, 0, end).Split('\n', StringSplitOptions.RemoveEmptyEntries);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return []; }
    }

    public void Dispose() { _closed = true; _wake.Set(); _thread?.Join(1000); }
}
