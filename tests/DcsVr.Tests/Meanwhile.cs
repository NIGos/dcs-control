using System.Runtime.ExceptionServices;

namespace DcsVr.Tests;

/// <summary>What another program does while the app tries: told by the app's own first refusal, not by a clock, so that
/// it does not matter how busy the PC is.</summary>
internal static class Meanwhile
{
    /// <summary>Runs <paramref name="act"/>; the first time it meets a <paramref name="refusal"/> on this thread,
    /// <paramref name="then"/> happens (the file is let go, the rest is written) before it goes on. False: it met none.</summary>
    public static bool AtFirst(Func<Exception, bool> refusal, Action then, Action act)
    {
        var met = false; var thread = Environment.CurrentManagedThreadId;
        void Seen(object? sender, FirstChanceExceptionEventArgs e)
        {
            if (met || Environment.CurrentManagedThreadId != thread || !refusal(e.Exception)) return;
            met = true; then();
        }
        AppDomain.CurrentDomain.FirstChanceException += Seen;
        try { act(); } finally { AppDomain.CurrentDomain.FirstChanceException -= Seen; }
        return met;
    }
    public static bool Held(Exception e) => e is IOException or UnauthorizedAccessException;
}
