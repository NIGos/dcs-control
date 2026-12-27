namespace DcsVr.Core.Bindings;

/// <summary>What a combination did in flight, and its sound. The module inside DCS says in the shared block that the key made
/// a change and what it is now (<see cref="FlightKeys.SwitchOf"/>), so an "on" is always an on, and a press it refused is
/// silent. Never on the thread that presses, which only says what to expect.</summary>
internal sealed class SoundFeedback : IDisposable
{
    /// <summary>The first start of DLSS 5 can hold the frame that switches it.</summary>
    internal const int Patience = 3000;
    private const int Look = 25;

    private sealed class Expected(KeyBinding binding, int seen) { public KeyBinding Binding = binding; public int Seen = seen; public long Until = long.MaxValue; }
    private readonly Func<string, KeySwitch?> _switch;
    private readonly Action<KeyBinding, SoundSlot> _changed;
    private readonly Action<string> _play;
    private readonly Func<long> _now;
    private readonly Lock _lock = new();
    private readonly Dictionary<string, Expected> _expected = [];
    private readonly AutoResetEvent _wake = new(false);
    private readonly Thread? _thread;
    private volatile bool _closed;

    /// <param name="lastSwitch">An action's last switch by key, or null while no DCS can be asked.</param>
    /// <param name="changed">Told of each change, with a sound or without.</param>
    public SoundFeedback(Func<string, KeySwitch?> lastSwitch, Action<KeyBinding, SoundSlot> changed, Action<string> play, Func<long>? now = null, bool start = true)
    {
        _switch = lastSwitch; _changed = changed; _play = play; _now = now ?? (() => Environment.TickCount64);
        if (!start) return;
        _thread = new(() => { while (!_closed) if (!Poll()) _wake.WaitOne(); else Thread.Sleep(Look); }) { IsBackground = true, Name = "Combination sounds" };
        _thread.Start();
    }

    /// <summary>Before the press: only what the module changes from now on counts.</summary>
    public void Before(KeyBinding binding)
    {
        lock (_lock)
        {
            // Still waiting for the press before: its change is not skipped.
            if (_expected.TryGetValue(binding.Action, out var waiting)) { waiting.Until = long.MaxValue; waiting.Binding = binding; }
            else if (_switch(binding.Action) is { } last) _expected[binding.Action] = new(binding, last.Count);
        }
        _wake.Set();
    }

    public void After(KeyBinding binding)
    {
        lock (_lock) if (_expected.TryGetValue(binding.Action, out var expected)) expected.Until = _now() + Patience;
    }

    /// <summary>Looks once at the keys that wait. False when none does.</summary>
    internal bool Poll()
    {
        var changes = new List<(KeyBinding Binding, SoundSlot Slot)>(); bool waiting;
        lock (_lock)
        {
            foreach (var (action, expected) in _expected.ToArray())
            {
                if (_switch(action) is { } last && last.Count != expected.Seen)
                {
                    expected.Seen = last.Count;
                    if (BridgeAction.Find(action)?.Sounds.FirstOrDefault(s => s.State == last.State) is { } slot) changes.Add((expected.Binding, slot));
                }
                if (_now() >= expected.Until) _expected.Remove(action);
            }
            waiting = _expected.Count > 0;
        }
        foreach (var (binding, slot) in changes)
        {
            if (binding.Sounds?.GetValueOrDefault(slot.Id) is { } sound) _play(sound);
            _changed(binding, slot);
        }
        return waiting;
    }

    public void Dispose() { _closed = true; _wake.Set(); _thread?.Join(1000); }
}
