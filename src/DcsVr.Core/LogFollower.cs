using System.Text;

namespace DcsVr.Core;

/// <summary>
/// Follows a log that a component appends to (PupilShift.log, DcsQvCull.log) so a page that refreshes every few seconds
/// reads only what was added since its last refresh, not the whole file again. Lines are split at '\n' only and keep a
/// '\r' before it, exactly as <c>text.Split('\n')</c> has them. A file that is not the one read before (shorter, or its
/// first bytes or the bytes before the last read position differ: a new session, a rotated log) starts over, and the
/// caller is told so (<see cref="Update.Reset"/>).
/// </summary>
internal sealed class LogFollower(string path, long maxBytes = long.MaxValue)
{
    /// <summary>How many bytes at the start of the file and before the read position must be unchanged.</summary>
    private const int Check = 4096;
    private bool started;
    private long origin, offset, length;
    private DateTime written, created;
    private byte[] head = [], before = [];
    private Line? partial;

    public string Path { get; } = path;

    /// <param name="Start">Byte offset of the line's first byte in the file.</param>
    /// <param name="Text">The line without its '\n' (a '\r' before it is kept).</param>
    public readonly record struct Line(long Start, string Text);
    /// <param name="Reset">The file was read from its start (or from <c>maxBytes</c> before its end) again: everything the
    /// caller kept from earlier lines is void.</param>
    /// <param name="Lines">Complete lines added since the last update.</param>
    /// <param name="Partial">The text after the last '\n' (the line being written; empty when the file ends with '\n').</param>
    /// <param name="Length">The file's length now.</param>
    /// <param name="Origin">Where reading began after the last reset: 0, or <c>maxBytes</c> before the end then (the
    /// line that starts there may be cut, as with a seek and a skipped line).</param>
    public sealed record Update(bool Reset, IReadOnlyList<Line> Lines, Line Partial, long Length, long Origin);

    /// <summary>Reads what was appended since the last call. Throws what opening or reading the file throws.</summary>
    public Update Read()
    {
        var info = new FileInfo(Path);
        info.Refresh();
        // Unchanged size and times: nothing to read. Not for a file written in the last two seconds, whose times may not
        // have moved yet for a write of the same size (as in Hashing).
        if (started && info.Exists && info.Length == length && info.LastWriteTimeUtc == written && info.CreationTimeUtc == created
            && DateTime.UtcNow - written > TimeSpan.FromSeconds(2) && partial is { } same)
            return new(false, [], same, length, origin);
        using var stream = new FileStream(Path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1 << 16);
        var total = stream.Length;
        var reset = !started || total < offset || !Matches(stream, 0, head) || !Matches(stream, offset - before.Length, before);
        if (reset)
        {
            origin = offset = total > maxBytes ? total - maxBytes : 0;
            head = []; before = [];
        }
        var lines = new List<Line>();
        stream.Seek(offset, SeekOrigin.Begin);
        var chunk = new byte[total - offset];
        stream.ReadExactly(chunk);
        var position = 0;
        while (true)
        {
            var end = Array.IndexOf(chunk, (byte)'\n', position);
            if (end < 0) break;
            lines.Add(Decode(chunk, position, end - position, offset + position));
            position = end + 1;
        }
        var tail = Decode(chunk, position, chunk.Length - position, offset + position);
        var consumed = offset + position;
        // The bytes before the read position and at the start, as they are now, for the next call's check.
        var keep = (int)Math.Min(Check, consumed);
        before = keep <= position ? chunk[(position - keep)..position] : ReadAt(stream, consumed - keep, keep);
        head = ReadAt(stream, 0, (int)Math.Min(Check, total));
        offset = consumed; length = total; partial = tail; started = true;
        info.Refresh();
        // A write since the read (another length) leaves no usable stamp: the next call reads again.
        written = info.Exists ? info.LastWriteTimeUtc : default; created = info.Exists ? info.CreationTimeUtc : default;
        if (info.Exists && info.Length != total) written = default;
        return new(reset, lines, tail, total, origin);
    }

    private Line Decode(byte[] bytes, int index, int count, long start)
    {
        // A UTF-8 byte order mark at the start of the file is not text (StreamReader drops it too).
        if (start == 0 && count >= 3 && bytes[index] == 0xEF && bytes[index + 1] == 0xBB && bytes[index + 2] == 0xBF) { index += 3; count -= 3; }
        return new(start, Encoding.UTF8.GetString(bytes, index, count));
    }

    private static bool Matches(FileStream stream, long at, byte[] expected)
    {
        if (expected.Length == 0) return true;
        if (at < 0 || at + expected.Length > stream.Length) return false;
        return ReadAt(stream, at, expected.Length).AsSpan().SequenceEqual(expected);
    }

    private static byte[] ReadAt(FileStream stream, long at, int count)
    {
        var bytes = new byte[count];
        stream.Seek(at, SeekOrigin.Begin);
        stream.ReadExactly(bytes);
        return bytes;
    }

    /// <summary>The lines <see cref="StreamReader.ReadLine"/> makes of <paramref name="line"/> ('\r' also ends a line), each
    /// with its start: a '\r' before the '\n' ends the line and makes none of its own. <paramref name="complete"/>: the line
    /// ended with '\n' (the partial line's last '\r' then also ends it, and an empty partial line is none).</summary>
    public static IEnumerable<Line> ReaderLines(Line line, bool complete)
    {
        var text = line.Text;
        if (!complete && text.Length == 0) yield break;
        if (text.EndsWith('\r')) text = text[..^1];
        var start = line.Start;
        foreach (var part in text.Split('\r'))
        {
            yield return new(start, part);
            start += Encoding.UTF8.GetByteCount(part) + 1;
        }
    }
}
