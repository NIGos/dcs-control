namespace DcsVr.Core.Bindings;

/// <summary>Which combinations a press completes.</summary>
public static class BindingMatcher
{
    /// <summary>The combinations <paramref name="change"/> completes: it is one of their inputs and all the others are held.
    /// One that has keys also wants exactly its Ctrl, Alt and Shift. When one completed combination holds all of another
    /// (button 5 + button 3, and button 3 alone), only the longer one counts.</summary>
    public static IReadOnlyList<KeyBinding> Completed(IEnumerable<KeyBinding> bindings, InputChange change, Func<int, bool> keyHeld,
        IReadOnlyCollection<BindingInput> heldOnDevices, IReadOnlyCollection<InputDevice> devices)
    {
        if (!change.Down) return [];
        var completed = bindings.Where(b => Completes(b, change.Input, keyHeld, heldOnDevices, devices)).ToArray();
        return completed.Length < 2 ? completed : [.. completed.Where(b => !completed.Any(longer => longer.Extends(b)))];
    }

    private static bool Completes(KeyBinding binding, BindingInput pressed, Func<int, bool> keyHeld,
        IReadOnlyCollection<BindingInput> heldOnDevices, IReadOnlyCollection<InputDevice> devices)
    {
        var last = binding.Inputs.FirstOrDefault(i => Is(i, pressed, devices));
        if (last is null) return false;
        foreach (var input in binding.Inputs)
            if (!ReferenceEquals(input, last) && !(input.Key is { } key ? keyHeld(key) : heldOnDevices.Any(h => Is(input, h, devices)))) return false;
        return !binding.Inputs.Any(i => i.IsKey)
            || BindingKeys.Modifiers.All(m => keyHeld(m.Key) == ((binding.Modifiers & m.Bit) != 0));
    }

    /// <summary>A device is known by its GUID. By its name only when no connected device has that GUID any more: Windows
    /// may give a new one when the USB port changes.</summary>
    internal static bool Is(BindingInput wanted, BindingInput input, IReadOnlyCollection<InputDevice> devices)
    {
        if (wanted.IsKey || input.IsKey) return wanted.Key == input.Key;
        if (!wanted.SameControl(input)) return false;
        if (string.Equals(wanted.DeviceGuid, input.DeviceGuid, StringComparison.OrdinalIgnoreCase)) return true;
        return !devices.Any(d => string.Equals(d.Guid, wanted.DeviceGuid, StringComparison.OrdinalIgnoreCase))
            && !string.IsNullOrEmpty(wanted.DeviceName) && wanted.DeviceName == input.DeviceName;
    }
}

/// <summary>Records a combination by pressing it: what goes down is added, and the first of those let go ends it. Esc
/// alone cancels. What was already held at the start does not count.</summary>
/// <param name="most">How many it takes; more that go down are left out.</param>
public sealed class BindingCapture(int most = KeyBinding.MaxInputs)
{
    private readonly List<BindingInput> _inputs = [];
    public IReadOnlyList<BindingInput> Inputs => _inputs;
    public bool Done { get; private set; }
    public bool Cancelled { get; private set; }

    /// <summary>True when the combination changed or ended.</summary>
    public bool Apply(InputChange change)
    {
        if (Done || Cancelled) return false;
        var known = _inputs.Any(change.Input.Same);
        if (!change.Down) return known && (Done = true);
        if (_inputs.Count == 0 && change.Input.Key == 0x1B) return Cancelled = true;
        if (known || _inputs.Count >= most) return false;
        _inputs.Add(change.Input);
        return true;
    }
}
