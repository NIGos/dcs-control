using System.Buffers.Binary;
using System.Runtime.InteropServices;
using System.Text;

namespace DcsVr.Core.Bindings;

/// <summary>A state an in-flight key can switch to, which can have a sound. <paramref name="State"/> is its number in the
/// block the module inside DCS writes it to (dcsvr_flight_keys.h).</summary>
public sealed record SoundSlot(string Id, string Name, int State)
{
    internal static IReadOnlyList<SoundSlot> OnOff { get; } = [new("on", "On", 1), new("off", "Off", 0)];
    internal static IReadOnlyList<SoundSlot> Colors { get; } = [new("off", "Off", 0), new("fix", "Fix", 1), new("enhanced", "Enhanced", 2)];
    internal static IReadOnlyList<SoundSlot> FrameGeneration { get; } = [new("native", "Native", 0), new("auto", "Auto", 1), new("2x", "2×", 2), new("3x", "3×", 3)];
}

/// <summary>A sound that comes with DCS Control, made here: notes of a frequency (0 = silence) and a length.</summary>
public sealed record BindingTone(string Id, string Name, IReadOnlyList<(double Hertz, int Milliseconds)> Notes)
{
    private const int Rate = 44100, FadeMilliseconds = 6;
    private const double Gain = 0.35;
    public static IReadOnlyList<BindingTone> All { get; } =
    [
        new("rising", "Rising", [(660, 70), (0, 20), (880, 90)]),
        new("falling", "Falling", [(880, 70), (0, 20), (587, 90)]),
        new("high", "One high", [(1175, 120)]),
        new("low", "One low", [(392, 140)]),
        new("double-high", "Two high", [(1175, 70), (0, 60), (1175, 70)]),
        new("double-low", "Two low", [(392, 90), (0, 60), (392, 90)]),
        new("chime", "Chime", [(523, 80), (659, 80), (784, 160)]),
        new("alert", "Alert", [(988, 90), (740, 90), (988, 90), (740, 90)]),
    ];
    public static BindingTone? Find(string id) => All.FirstOrDefault(t => t.Id == id);

    /// <summary>The whole WAV file: 16-bit mono, each note faded in and out so that it does not click.</summary>
    public byte[] Wave()
    {
        var samples = new List<short>();
        foreach (var (hertz, milliseconds) in Notes)
        {
            int count = Rate * milliseconds / 1000, fade = Rate * FadeMilliseconds / 1000;
            for (var i = 0; i < count; i++)
            {
                var envelope = Math.Min(1, Math.Min(i, count - 1 - i) / (double)fade);
                samples.Add((short)(short.MaxValue * Gain * envelope * Math.Sin(2 * Math.PI * hertz * i / Rate)));
            }
        }
        var wave = new byte[44 + samples.Count * 2]; var span = wave.AsSpan();
        void Text(int at, string text) => Encoding.ASCII.GetBytes(text).CopyTo(wave, at);
        Text(0, "RIFF"); BinaryPrimitives.WriteInt32LittleEndian(span[4..], wave.Length - 8); Text(8, "WAVEfmt ");
        BinaryPrimitives.WriteInt32LittleEndian(span[16..], 16); BinaryPrimitives.WriteInt16LittleEndian(span[20..], 1); BinaryPrimitives.WriteInt16LittleEndian(span[22..], 1);
        BinaryPrimitives.WriteInt32LittleEndian(span[24..], Rate); BinaryPrimitives.WriteInt32LittleEndian(span[28..], Rate * 2);
        BinaryPrimitives.WriteInt16LittleEndian(span[32..], 2); BinaryPrimitives.WriteInt16LittleEndian(span[34..], 16);
        Text(36, "data"); BinaryPrimitives.WriteInt32LittleEndian(span[40..], samples.Count * 2);
        for (var i = 0; i < samples.Count; i++) BinaryPrimitives.WriteInt16LittleEndian(span[(44 + i * 2)..], samples[i]);
        return wave;
    }
}

/// <summary>The pilot's own sounds: WAV files copied beside the combinations, so that they still play when the original
/// is moved. In a combination a sound is a tone's id or "file:" and the copy's name.</summary>
public static class BindingSounds
{
    public const string FilePrefix = "file:";
    public const long MaxBytes = 10 * 1024 * 1024;
    public static string FolderIn(string stateRoot) => Path.Combine(BindingsFile.FolderIn(stateRoot), "sounds");

    /// <summary>The names of the copies, in order.</summary>
    public static IReadOnlyList<string> Files(string stateRoot)
    {
        try { return [.. new DirectoryInfo(FolderIn(stateRoot)).EnumerateFiles("*.wav").Select(f => f.Name).Order(StringComparer.OrdinalIgnoreCase)]; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return []; }
    }

    /// <summary>A tone there is, or the name of a file of the folder: never a path.</summary>
    internal static bool Valid(string? sound) => sound is not null && (BindingTone.Find(sound) is not null
        || sound.StartsWith(FilePrefix, StringComparison.Ordinal) && sound[FilePrefix.Length..] is { Length: > 4 and <= 120 } name
            && name.EndsWith(".wav", StringComparison.OrdinalIgnoreCase) && name.IndexOfAny(['/', '\\', ':', '*', '?', '"', '<', '>', '|']) < 0 && !name.Any(char.IsControl));

    /// <summary>Copies a WAV file of the pilot's and returns the sound that stands for it. The same file twice is one copy;
    /// another file of the same name gets a number.</summary>
    /// <exception cref="InvalidDataException">It is not a sound Windows plays here; the message says why.</exception>
    public static string Import(string stateRoot, string path)
    {
        var info = new FileInfo(path);
        if (!info.Exists) throw new InvalidDataException("The file is not there any more.");
        if (info.Length > MaxBytes) throw new InvalidDataException($"The file is too large. The limit is {MaxBytes / 1024 / 1024} MB.");
        var bytes = File.ReadAllBytes(path);
        if (Problem(bytes) is { } problem) throw new InvalidDataException(problem);
        var folder = Directory.CreateDirectory(FolderIn(stateRoot)).FullName;
        var stem = string.Concat(Path.GetFileNameWithoutExtension(path).Where(c => !char.IsControl(c))).Trim(' ', '.');
        if (stem.Length == 0) stem = "Sound"; else if (stem.Length > 80) stem = stem[..80].TrimEnd();
        for (var n = 1; ; n++)
        {
            var name = (n == 1 ? stem : $"{stem} ({n})") + ".wav"; var copy = Path.Combine(folder, name);
            if (File.Exists(copy)) { if (File.ReadAllBytes(copy).AsSpan().SequenceEqual(bytes)) return FilePrefix + name; continue; }
            File.WriteAllBytes(copy, bytes);
            return FilePrefix + name;
        }
    }

    /// <summary>Why the bytes are no sound that Windows plays by itself, or null.</summary>
    internal static string? Problem(ReadOnlySpan<byte> bytes)
    {
        const string NotWave = "This is not a WAV file. Convert the sound to WAV first: another name for the file is not enough.";
        if (bytes.Length < 12 || !bytes[..4].SequenceEqual("RIFF"u8) || !bytes[8..12].SequenceEqual("WAVE"u8)) return NotWave;
        var format = 0; var data = false;
        for (long at = 12; at + 8 <= bytes.Length;)
        {
            var chunk = bytes[(int)at..]; var size = BinaryPrimitives.ReadUInt32LittleEndian(chunk[4..]);
            if (chunk[..4].SequenceEqual("fmt "u8) && chunk.Length >= 24) format = BinaryPrimitives.ReadUInt16LittleEndian(chunk[8..]);
            else if (chunk[..4].SequenceEqual("data"u8)) { data = size > 0 && chunk.Length > 8; break; }
            at += 8 + (long)size + (size & 1);
        }
        if (format == 0 || !data) return "The WAV file is damaged or empty.";
        return format is 1 or 3 or 0xFFFE ? null : "The WAV file is compressed. Save it as a normal PCM WAV first.";
    }
}

/// <summary>Plays the sounds of combinations on Windows' default device. A new one cuts the one before.</summary>
public static class BindingSoundPlayer
{
    private const uint Async = 1, NoDefault = 2, Memory = 4, FileName = 0x20000;
    // Windows reads a sound from memory while it plays: the tones stay where they are for good.
    private static readonly Dictionary<string, IntPtr> Tones = [];

    /// <summary>Starts it and returns at once. False when it cannot be played (the file is gone, no sound device).</summary>
    public static bool Play(string stateRoot, string sound)
    {
        if (!BindingSounds.Valid(sound)) return false;
        if (BindingTone.Find(sound) is not { } tone)
        {
            var path = Path.Combine(BindingSounds.FolderIn(stateRoot), sound[BindingSounds.FilePrefix.Length..]);
            return File.Exists(path) && PlaySoundFile(path, IntPtr.Zero, FileName | Async | NoDefault);
        }
        IntPtr memory;
        lock (Tones)
            if (!Tones.TryGetValue(tone.Id, out memory))
            {
                var wave = tone.Wave(); memory = Marshal.AllocHGlobal(wave.Length); Marshal.Copy(wave, 0, memory, wave.Length); Tones[tone.Id] = memory;
            }
        return PlaySoundMemory(memory, IntPtr.Zero, Memory | Async | NoDefault);
    }

    [DllImport("winmm.dll", EntryPoint = "PlaySoundW", CharSet = CharSet.Unicode)] [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool PlaySoundFile(string name, IntPtr module, uint flags);
    [DllImport("winmm.dll", EntryPoint = "PlaySoundW")] [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool PlaySoundMemory(IntPtr wave, IntPtr module, uint flags);
}
