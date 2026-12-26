using System.Runtime.InteropServices;

namespace DcsVr.Core.Bindings;

/// <summary>What <see cref="BridgeKeySender.Press"/> did.</summary>
public enum BridgePress
{
    /// <summary>Windows took the press and showed the key as held.</summary>
    Pressed,
    /// <summary>Windows dropped it.</summary>
    NotTaken,
    /// <summary>Ctrl, Alt or Shift that the combination does not have stayed held: the modules would not have accepted it.</summary>
    OtherModifierHeld
}

/// <summary>The keyboard as the sender sees it, so that its order and timing are tested without one.</summary>
internal interface IKeyOutput
{
    bool Send(int key, bool down);
    /// <summary>As the modules inside DCS ask (GetAsyncKeyState).</summary>
    bool IsDown(int key);
    void Wait(int milliseconds);
}

/// <summary>Presses bridge keys. The modules look at the keyboard from time to time (the slowest every 50 ms) and want
/// exactly the recorded modifiers, so the key stays down long enough and the modifiers with it, even when the pilot lets
/// the combination go at once. A module that looks just when one of them is up sees the key let go, and then a second
/// press that undoes the first. So the press waits a moment for the pilot to let go of them, and presses its own.
/// Only one thread presses.</summary>
public sealed class BridgeKeySender : IDisposable
{
    /// <summary>In the extra information of every key sent, for <see cref="InputReader"/> to know them.</summary>
    internal const uint Mark = 0x44435342;
    private const int HoldMilliseconds = 150, StepMilliseconds = 10, ModifierLeadMilliseconds = 30, GapMilliseconds = 100, OtherModifierMilliseconds = 1000,
        OwnModifierMilliseconds = 400, SeenMilliseconds = 70;

    private readonly IKeyOutput _output;
    private readonly Func<int, bool> _physicallyHeld;
    private readonly Lock _lock = new();
    private readonly List<int> _sent = [];
    private bool _closed;

    /// <param name="physicallyHeld">Whether the pilot holds a key (<see cref="InputReader.KeyHeld"/>): such a modifier is
    /// left down after the press.</param>
    public BridgeKeySender(Func<int, bool> physicallyHeld) : this(physicallyHeld, new Windows()) { }
    internal BridgeKeySender(Func<int, bool> physicallyHeld, IKeyOutput output) { _physicallyHeld = physicallyHeld; _output = output; }

    /// <summary>Presses and lets go; returns when the next press may follow.</summary>
    public BridgePress Press(Hotkey key)
    {
        var wanted = BindingKeys.Modifiers.Where(m => (key.Modifiers & m.Bit) != 0).Select(m => m.Key).ToArray();
        var others = BindingKeys.Modifiers.Where(m => (key.Modifiers & m.Bit) == 0).Select(m => m.Key).ToArray();
        for (var waited = 0; others.Any(_output.IsDown); waited += StepMilliseconds)
        {
            if (waited >= OtherModifierMilliseconds) return BridgePress.OtherModifierHeld;
            _output.Wait(StepMilliseconds);
        }
        // One the pilot keeps holding is used as it is.
        for (var waited = 0; waited < OwnModifierMilliseconds && wanted.Any(_output.IsDown); waited += StepMilliseconds) _output.Wait(StepMilliseconds);
        bool taken = true, seen = false;
        try
        {
            if (Keep(wanted, ref taken)) _output.Wait(ModifierLeadMilliseconds);
            taken &= Down(key.VirtualKey);
            for (var held = 0; held < HoldMilliseconds; held += StepMilliseconds)
            {
                _output.Wait(StepMilliseconds);
                // Let go after all, and every module has seen the key by now: this is the end of the press.
                if (held >= SeenMilliseconds && seen && !wanted.All(_output.IsDown)) break;
                Keep(wanted, ref taken);
                seen |= _output.IsDown(key.VirtualKey);
            }
        }
        finally { Release(); }
        _output.Wait(GapMilliseconds);
        return taken && seen ? BridgePress.Pressed : BridgePress.NotTaken;
    }

    private bool Keep(int[] modifiers, ref bool taken)
    {
        var any = false;
        foreach (var modifier in modifiers) if (!_output.IsDown(modifier)) { taken &= Down(modifier); any = true; }
        return any;
    }

    private bool Down(int key)
    {
        lock (_lock)
        {
            if (_closed || !_output.Send(key, true)) return false;
            if (!_sent.Contains(key)) _sent.Add(key);
            return true;
        }
    }

    private void Release()
    {
        lock (_lock)
        {
            foreach (var key in Enumerable.Reverse(_sent))
                if (!BindingKeys.IsModifier(key) || !_physicallyHeld(key)) _output.Send(key, false);
            _sent.Clear();
        }
    }

    /// <summary>Lets go of whatever is held and presses nothing more: closing in the middle of a press never leaves a key
    /// down. May come from another thread.</summary>
    public void Dispose() { lock (_lock) _closed = true; Release(); }

    private sealed class Windows : IKeyOutput
    {
        public bool Send(int key, bool down) => SendKey(key, down, Mark);
        public bool IsDown(int key) => (GetAsyncKeyState(key) & 0x8000) != 0;
        public void Wait(int milliseconds) => Thread.Sleep(milliseconds);
    }

    /// <summary>With its scan code too, as a real keyboard sends it.</summary>
    internal static bool SendKey(int key, bool down, uint mark)
    {
        var input = new KeyboardInput { Type = 1, VirtualKey = (ushort)key, ScanCode = (ushort)MapVirtualKey((uint)key, 0), Flags = down ? 0u : 2u, ExtraInformation = (nint)mark };
        return SendInput(1, ref input, Marshal.SizeOf<KeyboardInput>()) == 1;
    }

    /// <summary>INPUT with a KEYBDINPUT; the padding is the room of the larger MOUSEINPUT (40 bytes in all).</summary>
    [StructLayout(LayoutKind.Sequential)]
    private struct KeyboardInput { public nint Type; public ushort VirtualKey, ScanCode; public uint Flags, Time; public nint ExtraInformation; public ulong Spare; }
    [DllImport("user32.dll", SetLastError = true)] private static extern uint SendInput(uint count, ref KeyboardInput input, int size);
    [DllImport("user32.dll", EntryPoint = "MapVirtualKeyW")] private static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
}
