using System.Globalization;
using System.IO.MemoryMappedFiles;

namespace DcsVr.Core.Bindings;

/// <summary>Presses in-flight keys inside DCS without the keyboard: a small block of shared memory per DCS process, where
/// each module that knows it says which actions it listens to takes their presses at its next look and says how they stand. The layout is
/// native/dcsqvcull/src/dcsvr_flight_keys.h's. For an action nobody listens to, <see cref="Press"/> says so, and the caller
/// presses the bridge key: a module from before this block works as it did.</summary>
internal sealed class FlightKeys : IDisposable
{
    internal const uint Magic = 0x4B464344, Version = 2;
    internal const int Actions = 16, Size = 16 + 5 * 4 * Actions;
    internal const int Presses = 16, PressedAt = Presses + 4 * Actions, Listening = PressedAt + 4 * Actions, Taken = Listening + 4 * Actions, State = Taken + 4 * Actions;
    /// <summary>The module drops an older press, so one not taken by then never will be.</summary>
    internal const int StaleMilliseconds = 1000;
    private const int StepMilliseconds = 5;

    private readonly MemoryMappedFile _file;
    private readonly MemoryMappedViewAccessor _view;
    private readonly Action<int> _wait;

    internal static string NameOf(int pid) => @"Local\DcsControl.FlightKeys." + pid.ToString(CultureInfo.InvariantCulture);

    /// <summary>The place of an action in the block: its place in <see cref="BridgeAction.All"/>.</summary>
    internal static int IndexOf(string action)
    {
        for (var i = 0; i < BridgeAction.All.Count; i++) if (BridgeAction.All[i].Id == action) return i;
        return -1;
    }

    /// <summary>The block of this DCS, or null when it cannot be used (a DCS started as administrator made it): the bridge
    /// keys are then pressed for everything.</summary>
    public static FlightKeys? Open(int pid)
    {
        try { return Of(MemoryMappedFile.CreateOrOpen(NameOf(pid), Size)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Null when the block is of another version.</summary>
    internal static FlightKeys? Of(MemoryMappedFile file, Action<int>? wait = null)
    {
        MemoryMappedViewAccessor? view = null;
        try
        {
            view = file.CreateViewAccessor(0, Size);
            if (view.ReadUInt32(0) == 0) { view.Write(8, (uint)Size); view.Write(4, Version); Thread.MemoryBarrier(); view.Write(0, Magic); }
            if (view.ReadUInt32(0) == Magic && view.ReadUInt32(4) == Version) return new(file, view, wait ?? Thread.Sleep);
        }
        catch { view?.Dispose(); file.Dispose(); throw; }
        view.Dispose(); file.Dispose();
        return null;
    }

    private FlightKeys(MemoryMappedFile file, MemoryMappedViewAccessor view, Action<int> wait) { _file = file; _view = view; _wait = wait; }

    /// <summary>Presses once. Null when no module listens to this action; else whether its module took the press. Only one
    /// thread presses.</summary>
    public BridgePress? Press(string action)
    {
        if (IndexOf(action) is not (>= 0 and var index) || _view.ReadInt32(Listening + 4 * index) < 1) return null;
        var press = unchecked(_view.ReadInt32(Presses + 4 * index) + 1);
        _view.Write(PressedAt + 4 * index, Environment.TickCount); // GetTickCount, as the module reads it
        Thread.MemoryBarrier(); // the module looks at the count first
        _view.Write(Presses + 4 * index, press);
        for (var waited = 0; waited <= StaleMilliseconds; waited += StepMilliseconds)
        {
            Thread.MemoryBarrier();
            if (_view.ReadInt32(Taken + 4 * index) == press) return BridgePress.Pressed;
            _wait(StepMilliseconds);
        }
        return BridgePress.NotTaken;
    }

    /// <summary>What the switches by key made this action: how many there were, and the state of the last one (the module's
    /// names in the header), or -1 before the first. A press the module refuses changes neither.</summary>
    public KeySwitch SwitchOf(string action)
    {
        var word = IndexOf(action) is >= 0 and var index ? _view.ReadUInt32(State + 4 * index) : 0;
        return new((int)(word >> 16), (int)(word >> 8 & 0xFF) - 1);
    }

    public void Dispose() { _view.Dispose(); _file.Dispose(); }
}

/// <summary>See <see cref="FlightKeys.SwitchOf"/>.</summary>
internal readonly record struct KeySwitch(int Count, int State);
