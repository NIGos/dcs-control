namespace DcsVr.Core;

/// <summary>Settings files of other programs that one plan reads more than once (VectorXR's, Quad-Views-Foveated's): inside
/// <see cref="Once"/> each is read the first time only, so every part of the plan follows the same values. Outside it
/// <see cref="Read"/> always reads.</summary>
internal static class PilotSettings
{
    [ThreadStatic] private static Dictionary<string, object?>? _read;

    public static IDisposable Once()
    {
        var before = _read;
        _read = before ?? new(StringComparer.OrdinalIgnoreCase);
        return new Scope(before);
    }

    public static T Read<T>(string key, Func<T> read)
    {
        if (_read is not { } memo) return read();
        if (!memo.TryGetValue(key, out var value)) memo[key] = value = read();
        return (T)value!;
    }

    private sealed class Scope(Dictionary<string, object?>? before) : IDisposable
    {
        public void Dispose() => _read = before;
    }
}
