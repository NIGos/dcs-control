namespace DcsVr.Core;

/// <summary>What of the app's browser ended, the worse one last.</summary>
public enum BrowserEnd { Page, Browser }

/// <summary>Brings the app's page back when the browser that shows it ends: a page alone is loaded again, a browser is
/// made again. When that fails, or it ends again, up to <see cref="Tries"/> times within <see cref="Within"/>; then
/// <paramref name="giveUp"/> says so once, instead of a window that starts browsers for ever. One thread uses it.</summary>
/// <param name="shown">The window shows its page. While it does not (minimised, often in flight), what ended waits for
/// the next <see cref="Recover"/>; once the window has closed, for ever.</param>
/// <param name="reload">Loads the page again; may throw, when its browser has ended too.</param>
/// <param name="rebuild">Makes a new browser with the page; may throw.</param>
public sealed class BrowserRecovery(Func<bool> shown, Action reload, Func<Task> rebuild, Action giveUp, Action<string> log, Func<DateTimeOffset>? clock = null)
{
    public const int Tries = 3;
    public static readonly TimeSpan Within = TimeSpan.FromMinutes(1);
    /// <summary>After a failed try: the ended browser may hold its files a moment longer.</summary>
    internal TimeSpan Pause { get; init; } = TimeSpan.FromMilliseconds(500);

    private readonly Func<DateTimeOffset> _clock = clock ?? (() => DateTimeOffset.UtcNow);
    private readonly Queue<DateTimeOffset> _tried = [];
    private BrowserEnd? _ended;
    private bool _busy, _gaveUp;

    public Task Ended(BrowserEnd end)
    {
        if (_ended is null || end > _ended) _ended = end;
        return Recover();
    }

    /// <summary>Brings back what ended; nothing when nothing did. Called again when the window is shown.</summary>
    public async Task Recover()
    {
        // What ends while another try runs is seen by its loop.
        if (_busy) return;
        _busy = true;
        try
        {
            while (_ended is { } end && !_gaveUp && shown())
            {
                _ended = null;
                while (_tried.TryPeek(out var first) && _clock() - first > Within) _tried.Dequeue();
                if (_tried.Count == Tries) { _gaveUp = true; log($"The page ended {Tries} times within a minute and is not opened again."); giveUp(); return; }
                _tried.Enqueue(_clock());
                try
                {
                    if (end == BrowserEnd.Page) reload(); else await rebuild();
                    log(end == BrowserEnd.Page ? "The page is loaded again." : "A new browser shows the page.");
                }
                catch (Exception e)
                {
                    log("The page could not be opened again: " + e.Message);
                    _ended = BrowserEnd.Browser;
                    await Task.Delay(Pause);
                }
            }
        }
        finally { _busy = false; }
    }
}
