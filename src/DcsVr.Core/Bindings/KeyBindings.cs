using System.Text.Json;
using System.Text.Json.Serialization;

namespace DcsVr.Core.Bindings;

/// <summary>The four directions of a hat. A diagonal holds two of them.</summary>
public enum HatDirection { Up, Right, Down, Left }

/// <summary>One key, button or hat direction. A key has only <see cref="Key"/> (Ctrl, Alt and Shift are 0x11, 0x12 and
/// 0x10, either side). A button or hat direction has its device: the DirectInput instance GUID, which tells two equal
/// sticks apart, and the product name, to find the device again when Windows gives it another GUID.</summary>
public sealed record BindingInput
{
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public int? Key { get; init; }
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? DeviceGuid { get; init; }
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? DeviceName { get; init; }
    /// <summary>From 0, as DirectInput counts; shown from 1.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public int? Button { get; init; }
    /// <summary>From 0; shown from 1.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public int? Hat { get; init; }
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public HatDirection? Direction { get; init; }

    [JsonIgnore] public bool IsKey => Key is not null;

    public static BindingInput OfKey(int virtualKey) => new() { Key = virtualKey };
    public static BindingInput OfButton(string guid, string name, int button) => new() { DeviceGuid = guid, DeviceName = name, Button = button };
    public static BindingInput OfHat(string guid, string name, int hat, HatDirection direction) => new() { DeviceGuid = guid, DeviceName = name, Hat = hat, Direction = direction };

    /// <summary>The same key, or the same button or hat direction of the same device (its name does not count).</summary>
    public bool Same(BindingInput other) => IsKey || other.IsKey
        ? Key == other.Key
        : string.Equals(DeviceGuid, other.DeviceGuid, StringComparison.OrdinalIgnoreCase) && SameControl(other);

    internal bool SameControl(BindingInput other) => Button == other.Button && Hat == other.Hat && Direction == other.Direction;

    public override string ToString() => Key switch
    {
        BindingKeys.Control => "Ctrl",
        BindingKeys.Alt => "Alt",
        BindingKeys.Shift => "Shift",
        { } key => NeuralHotkeys.KeyName(key),
        null => $"{DeviceName}: " + (Button is { } button ? $"button {button + 1}" : $"hat {Hat + 1} {Direction?.ToString().ToLowerInvariant()}")
    };

    internal bool Valid => IsKey
        ? Key is >= 1 and <= 254 && DeviceGuid is null && DeviceName is null && Button is null && Hat is null && Direction is null
        : !string.IsNullOrEmpty(DeviceGuid) && (Button is >= 0 and < DeviceTracker.MaxButtons && Hat is null && Direction is null
            || Button is null && Hat is >= 0 and < DeviceTracker.MaxHats && Direction is not null);
}

public static class BindingKeys
{
    public const int Shift = 0x10, Control = 0x11, Alt = 0x12;
    /// <summary>The modifiers with the bits <see cref="Hotkey"/> gives them.</summary>
    public static IReadOnlyList<(int Key, int Bit)> Modifiers { get; } = [(Control, 1), (Alt, 2), (Shift, 4)];
    public static bool IsModifier(int key) => key is Shift or Control or Alt;
}

/// <summary>An in-flight key of the page "Keys and panel" and the bridge key that stands for it. <paramref name="Id"/> is
/// the key's name in a profile, <paramref name="Key"/> its value there, <paramref name="Sounds"/> the states it
/// switches between, each with a sound of its own if the pilot wants.</summary>
public sealed record BridgeAction(string Id, string Name, int BridgeKey, Func<VrProfile, string?> Key, IReadOnlyList<SoundSlot> Sounds)
{
    /// <summary>In the order of the page. F16 to F24 exist in Windows and in no ordinary keyboard, and the modules inside
    /// DCS take them as any other key.</summary>
    public static IReadOnlyList<BridgeAction> All { get; } =
    [
        new("diagnosticOverlayKey", "Headset panel", 0x7F, p => p.DiagnosticOverlayKey, SoundSlot.OnOff),
        new("frameGenModeKey", "Frame generation", 0x80, p => p.FrameGenModeKey, SoundSlot.FrameGeneration),
        new("engineToggleKey", "Engine Optimizations", 0x81, p => p.EngineToggleKey, SoundSlot.OnOff),
        new("colorModeKey", "Color mode", 0x82, p => p.ColorModeKey, SoundSlot.Colors),
        new("neuralToggleKey", "DLSS 5", 0x83, p => p.NeuralToggleKey, SoundSlot.OnOff),
        new("farDepthToggleKey", "Far depth", 0x84, p => p.FarDepthToggleKey, SoundSlot.OnOff),
        new("depthBoostToggleKey", "Depth boost", 0x85, p => p.DepthBoostToggleKey, SoundSlot.OnOff),
        new("pupilShiftToggleKey", "Pupil shift", 0x86, p => p.PupilShiftToggleKey, SoundSlot.OnOff),
        new("audioToggleKey", "3D audio", 0x87, p => p.AudioToggleKey, SoundSlot.OnOff),
    ];
    public static BridgeAction? Find(string id) => All.FirstOrDefault(a => a.Id == id);
    public static bool IsBridgeKey(int key) => key is >= 0x7F and <= 0x87;
}

/// <summary>One to four inputs held together, from the keyboard and any devices, for one action.</summary>
/// <param name="Sounds">The sound (<see cref="BindingSounds"/>) of each <see cref="SoundSlot"/> that has one; null without any.</param>
public sealed record KeyBinding(string Action, IReadOnlyList<BindingInput> Inputs,
    [property: JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] IReadOnlyDictionary<string, string>? Sounds = null)
{
    public const int MaxInputs = 4;

    /// <summary>What the profile must hold for this action. The modules want exactly the modifiers they were given, and
    /// those of the combination are held while the bridge key is pressed, so the bridge key carries them.</summary>
    [JsonIgnore] public Hotkey Bridge => new(BridgeAction.Find(Action)?.BridgeKey ?? 0, Modifiers);
    [JsonIgnore] public int Modifiers => BindingKeys.Modifiers.Where(m => Inputs.Any(i => i.Key == m.Key)).Sum(m => m.Bit);

    public override string ToString() => string.Join(" + ", Inputs);

    /// <summary>Every input of <paramref name="other"/> and at least one more.</summary>
    internal bool Extends(KeyBinding other) => Inputs.Count > other.Inputs.Count && other.Inputs.All(i => Inputs.Any(i.Same));

    /// <summary>Why these sounds cannot be those of <paramref name="action"/>, or null when they can.</summary>
    public static string? SoundProblem(string action, IReadOnlyDictionary<string, string>? sounds)
    {
        if (sounds is null) return null;
        var slots = BridgeAction.Find(action)?.Sounds ?? [];
        return sounds.Any(s => slots.All(x => x.Id != s.Key) || !BindingSounds.Valid(s.Value)) ? "The combination holds an unknown sound." : null;
    }

    /// <summary>Why the combination cannot be used, or null when it can.</summary>
    public static string? Problem(IReadOnlyList<BindingInput> inputs)
    {
        if (inputs.Count is 0 or > MaxInputs) return $"A combination has one to {MaxInputs} keys or buttons.";
        if (inputs.Any(i => !i.Valid)) return "The combination holds something that is not a key, a button or a hat direction.";
        if (inputs.Where((input, index) => inputs.Take(index).Any(input.Same)).Any()) return "The combination holds the same key or button twice.";
        if (inputs.Any(i => i.Key is { } key && BridgeAction.IsBridgeKey(key))) return "F16 to F24 are the keys the reader presses itself.";
        if (inputs.Any(i => !i.IsKey)) return null; // a button is never pressed by typing
        var keys = inputs.Where(i => !BindingKeys.IsModifier(i.Key!.Value)).ToArray();
        if (keys.Length == 0) return "Ctrl, Alt and Shift need another key or a button.";
        var modifiers = new KeyBinding("", inputs).Modifiers;
        return keys.Length == 1 ? NeuralHotkeys.Problem(new(keys[0].Key!.Value, modifiers)) : null;
    }
}

/// <summary>The combinations, in a file of their own: an earlier DCS Control refuses a profile with a setting it does not
/// know, and the devices belong to the PC, not to a preset.</summary>
public sealed record BindingsFile(int SchemaVersion, IReadOnlyList<KeyBinding> Bindings)
{
    public const int CurrentSchema = 1;
    /// <summary>The sounds of the actions without a combination now, by action: another key keeps them. Null without any.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public IReadOnlyDictionary<string, IReadOnlyDictionary<string, string>>? KeptSounds { get; init; }
    /// <summary>The folder of the combinations and the reader's log, in DCS Control's state folder.</summary>
    public static string FolderIn(string stateRoot) => System.IO.Path.Combine(stateRoot, "bindings");
    public static string PathIn(string stateRoot) => System.IO.Path.Combine(FolderIn(stateRoot), "bindings.json");
    /// <summary>The combinations as they were at the last apply: the ones DCS is flown with. What was changed since waits
    /// for the next launch, as every other setting does.</summary>
    public static string AppliedPathIn(string stateRoot) => System.IO.Path.Combine(FolderIn(stateRoot), "bindings.applied.json");
    public static BindingsFile Empty { get; } = new(CurrentSchema, []);

    /// <summary>The combinations of the last apply; until one was changed since, those saved.</summary>
    /// <exception cref="InvalidDataException">The file cannot be used; the message says why.</exception>
    public static BindingsFile LoadApplied(string stateRoot) => Load(AppliedFileIn(stateRoot));
    internal static string AppliedFileIn(string stateRoot) => File.Exists(AppliedPathIn(stateRoot)) ? AppliedPathIn(stateRoot) : PathIn(stateRoot);

    /// <summary>Saves the pilot's change. The first one keeps what was there as the applied combinations.</summary>
    public static void Change(string stateRoot, BindingsFile next)
    {
        if (!File.Exists(AppliedPathIn(stateRoot))) (File.Exists(PathIn(stateRoot)) ? Load(PathIn(stateRoot)) : Empty).Save(AppliedPathIn(stateRoot));
        next.Save(PathIn(stateRoot));
    }

    /// <summary>The saved combinations are the applied ones from now on (Launch DCS, Apply).</summary>
    public static void Apply(string stateRoot)
    {
        if (File.Exists(PathIn(stateRoot)) || File.Exists(AppliedPathIn(stateRoot))) Load(PathIn(stateRoot)).Save(AppliedPathIn(stateRoot));
    }

    /// <summary>The file, or <see cref="Empty"/> when there is none.</summary>
    /// <exception cref="InvalidDataException">The file cannot be used; the message says why.</exception>
    public static BindingsFile Load(string path)
    {
        if (!File.Exists(path)) return Empty;
        BindingsFile? file;
        try { file = JsonSerializer.Deserialize<BindingsFile>(File.ReadAllText(path), JsonData.Options); }
        catch (JsonException e) { throw new InvalidDataException($"{Path.GetFileName(path)} cannot be read: {e.Message}", e); }
        if (file?.Bindings is null || file.SchemaVersion != CurrentSchema) throw new InvalidDataException($"{Path.GetFileName(path)} is not of this version.");
        foreach (var binding in file.Bindings)
        {
            if (binding?.Inputs is null || binding.Inputs.Any(i => i is null) || BridgeAction.Find(binding.Action ?? "") is null) throw new InvalidDataException($"{Path.GetFileName(path)} holds an unknown action.");
            if ((KeyBinding.Problem(binding.Inputs) ?? KeyBinding.SoundProblem(binding.Action!, binding.Sounds)) is { } problem) throw new InvalidDataException($"{Path.GetFileName(path)}, {binding.Action}: {problem}");
        }
        foreach (var (action, sounds) in file.KeptSounds ?? new Dictionary<string, IReadOnlyDictionary<string, string>>())
            if (sounds is null || KeyBinding.SoundProblem(action, sounds) is not null) throw new InvalidDataException($"{Path.GetFileName(path)} holds an unknown sound.");
        return file;
    }

    public void Save(string path) => AtomicFile.WriteText(path, JsonSerializer.Serialize(this, JsonData.Options));

    /// <summary>The combinations <paramref name="profile"/> uses: those whose bridge key is the profile's key for their
    /// action. A preset with an ordinary key there leaves the combination of this PC alone.</summary>
    public IReadOnlyList<KeyBinding> ActiveIn(VrProfile profile) => [.. Bindings.Where(b =>
        BridgeAction.Find(b.Action) is { } action && NeuralHotkeys.TryParse(action.Key(profile), out var key) && key == b.Bridge)];

    /// <summary>These combinations with the one of <paramref name="action"/> replaced, or removed when null. Removed without a
    /// word about its sounds (null), they are kept for the next one; with none (empty) they are forgotten.</summary>
    public BindingsFile With(string action, IReadOnlyList<BindingInput>? inputs, IReadOnlyDictionary<string, string>? sounds = null)
    {
        var others = Bindings.Where(b => b.Action != action);
        var kept = (KeptSounds ?? new Dictionary<string, IReadOnlyDictionary<string, string>>()).Where(k => k.Key != action).ToDictionary();
        if (inputs is null && sounds is null && (Bindings.FirstOrDefault(b => b.Action == action)?.Sounds ?? KeptSounds?.GetValueOrDefault(action)) is { Count: > 0 } had) kept[action] = had;
        return this with { Bindings = [.. inputs is null ? others : others.Append(new KeyBinding(action, inputs, sounds is { Count: > 0 } ? sounds : null))], KeptSounds = kept.Count > 0 ? kept : null };
    }
}
