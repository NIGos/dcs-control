namespace DcsVr.Core.Bindings;

/// <summary>An input that went down or up. Auto-repeats are not reported.</summary>
public readonly record struct InputChange(BindingInput Input, bool Down);

/// <summary>A connected game controller.</summary>
public sealed record InputDevice(string Guid, string Name, int Buttons, int Hats);

/// <summary>What is held on the keyboard, from the Raw Input stream alone: it does not depend on the window in front.
/// Written by the reader's thread; <see cref="Held"/> may be asked from another.</summary>
public sealed class KeyboardTracker
{
    private const int BreakFlag = 1, E0Flag = 2;
    private readonly bool[] _down = new bool[256];

    /// <summary>One RAWKEYBOARD; null when nothing changed. The modifiers come as one key: down with the first side, up
    /// with the last.</summary>
    public InputChange? Apply(int virtualKey, int makeCode, int flags)
    {
        // 255 is the fake key of an escaped sequence; the Windows key belongs to Windows.
        if (virtualKey is <= 0 or >= 255 or 0x5B or 0x5C) return null;
        var down = (flags & BreakFlag) == 0; var e0 = (flags & E0Flag) != 0;
        var (modifier, side) = virtualKey switch
        {
            0x11 or 0xA2 or 0xA3 => (BindingKeys.Control, e0 || virtualKey == 0xA3 ? 0xA3 : 0xA2),
            0x12 or 0xA4 or 0xA5 => (BindingKeys.Alt, e0 || virtualKey == 0xA5 ? 0xA5 : 0xA4),
            0x10 or 0xA0 or 0xA1 => (BindingKeys.Shift, makeCode == 0x36 || virtualKey == 0xA1 ? 0xA1 : 0xA0),
            _ => (0, virtualKey)
        };
        var key = modifier != 0 ? modifier : virtualKey;
        var before = Held(key);
        Volatile.Write(ref _down[side], down);
        return Held(key) == before ? null : new(BindingInput.OfKey(key), !before);
    }

    public bool Held(int key) => key switch
    {
        BindingKeys.Control => Side(0xA2) || Side(0xA3),
        BindingKeys.Alt => Side(0xA4) || Side(0xA5),
        BindingKeys.Shift => Side(0xA0) || Side(0xA1),
        _ => key is > 0 and < 256 && Side(key)
    };
    private bool Side(int key) => Volatile.Read(ref _down[key]);

    /// <summary>Everything let go: the lock screen swallows the release of the keys held when the session is locked, and
    /// Ctrl or Alt would stay held for ever.</summary>
    public void Clear() { for (var i = 0; i < _down.Length; i++) Volatile.Write(ref _down[i], false); }
}

/// <summary>What is held on one controller, from the states DirectInput gives (<see cref="StateBytes"/>).</summary>
public sealed class DeviceTracker(InputDevice device)
{
    public const int MaxButtons = 128, MaxHats = 4;
    /// <summary>Four hats of four bytes, then one byte per button.</summary>
    public const int StateBytes = MaxHats * 4 + MaxButtons;

    private bool[] _held = new bool[MaxButtons + MaxHats * 4];
    private bool[] _next = new bool[MaxButtons + MaxHats * 4];
    /// <summary>False until the first state after connecting, which is only remembered: a switch left on presses nothing.</summary>
    private bool _primed;

    public InputDevice Device { get; } = device;

    public IReadOnlyList<InputChange> Update(ReadOnlySpan<byte> state)
    {
        for (var button = 0; button < MaxButtons; button++) _next[button] = button < Device.Buttons && (state[MaxHats * 4 + button] & 0x80) != 0;
        for (var hat = 0; hat < MaxHats; hat++)
        {
            var angle = hat < Device.Hats ? BitConverter.ToUInt32(state[(hat * 4)..]) : uint.MaxValue;
            for (var direction = 0; direction < 4; direction++) _next[MaxButtons + hat * 4 + direction] = Points(angle, (HatDirection)direction);
        }
        List<InputChange>? changes = null;
        if (_primed)
            for (var i = 0; i < _next.Length; i++)
                if (_next[i] != _held[i]) (changes ??= []).Add(new(Input(i), _next[i]));
        (_held, _next) = (_next, _held); _primed = true;
        return changes is null ? [] : changes;
    }

    /// <summary>The device stopped answering: nothing is held until it does again.</summary>
    public void Lost() { _primed = false; Array.Clear(_held); }

    public IEnumerable<BindingInput> Held() => Enumerable.Range(0, _held.Length).Where(i => _held[i]).Select(Input);

    private BindingInput Input(int index) => index < MaxButtons
        ? BindingInput.OfButton(Device.Guid, Device.Name, index)
        : BindingInput.OfHat(Device.Guid, Device.Name, (index - MaxButtons) / 4, (HatDirection)((index - MaxButtons) % 4));

    /// <summary>The angle is in hundredths of a degree, clockwise from up; a low word of 0xFFFF is the centre.</summary>
    internal static bool Points(uint angle, HatDirection direction) => (angle & 0xFFFF) != 0xFFFF && direction switch
    {
        HatDirection.Up => angle is >= 31500 or <= 4500,
        HatDirection.Right => angle is >= 4500 and <= 13500,
        HatDirection.Down => angle is >= 13500 and <= 22500,
        _ => angle is >= 22500 and <= 31500
    };
}
