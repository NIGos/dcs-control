using DcsVr.Core;

namespace DcsVr.App;

// The scan of this PC, DCS's own settings, the video memory census and the per-eye resolution.
internal sealed partial class WebBridge
{
    /// <param name="hashFiles">With the hashes of DCS.exe and its bin DLLs (the diagnostic package, the text report). Without,
    /// they are read only once the PC page's file list was opened (inventoryHashes): hundreds of MB at every start otherwise.</param>
    private async Task Capture(bool hashFiles = false)
    {
        var hash = hashFiles || _fileHashes;
        _inventory = await Task.Run(() =>
        {
            var scanned = capture is null ? new WindowsInventory().Capture(_dcs, _options, hashFiles: false) : capture(_dcs, _options);
            return hash ? WindowsInventory.WithFileHashes(scanned) : scanned;
        });
        if (_options is null && _inventory.OptionsPath is { } found) { _options = found; _autoOptions = found; }
        _dcs ??= _inventory.DcsExecutable;
        await RefreshEyeResolution();
        RefreshVram();
    }
    /// <summary>DCS's own settings again when options.lua changed since they were read (the pilot turned DLSS on in DCS),
    /// so a check about them does not wait for the next scan. An options.lua being written keeps the last values.</summary>
    private async Task RereadDcsSettings()
    {
        if (capture is null) await _dcsSettings.RefreshAsync(() => _options ?? _inventory.OptionsPath, () => _inventory, fresh => _inventory = fresh);
    }
    /// <summary>The census shown now: the offline host's stand-in as of its last scan, or the last one that landed.</summary>
    private VramCensus? _vram => offline ? _offlineVramShown : _vramCache.Census;
    private string? _vramLine => VramCensusReader.Line(_vram);
    private VramCensus? _offlineVramShown;
    /// <summary>The offline verification's stand-in census (its smoke test picks it); the host never reads this PC's processes.</summary>
    private VramCensus? _offlineVram;
    /// <summary>Who holds video memory, read at every scan while DCS is closed (start, Rescan, before each launch): the
    /// Home's one line when programs that can be closed hold 1.5 GB or more (<see cref="VramCensusReader.Line"/>). Read only, off
    /// the UI thread; a census that fails leaves no line. The scan does not wait for it (<see cref="VramCensusCache"/>): the
    /// line reaches the page with the next DCS status poll once it lands.</summary>
    private void RefreshVram()
    {
        if (DcsRunning()) { _vramCache.Clear(); _offlineVramShown = null; return; }
        if (offline) _offlineVramShown = _offlineVram;
        else _ = _vramCache.Refresh();
    }
    /// <summary>The offline smoke test's census: the audit's idle PC (a browser, dwm, Discord, the headset software; 0.8 GB uncharged).
    /// 3.0 GB is held outside DCS, 1.6 GB of it by programs that can be closed (msedge, Discord, Spotify): over the line's
    /// 1.5 GB threshold, which counts only those (dwm's 0.8 and pi_server's 0.6 GB never do).</summary>
    private static VramCensus OfflineVramDemo()
    {
        const long MiB = 1024L * 1024;
        BoostProcessFact P(int pid, string name, int session = 1) => new(pid, name, 1, true, session);
        var snapshot = new BoostSnapshot([P(10, "msedge.exe"), P(11, "msedge.exe"), P(20, "dwm.exe"), P(30, "Discord.exe"), P(40, "pi_server.exe", 0), P(60, "Spotify.exe")], null, 1);
        return VramCensusReader.Build(snapshot, 3883 * MiB, new Dictionary<int, long> { [10] = 700 * MiB, [11] = 222 * MiB, [30] = 512 * MiB, [60] = 205 * MiB },
            new HashSet<int> { 20, 40 }, new Dictionary<int, long> { [20] = 820 * MiB, [40] = 600 * MiB }, -1);
    }
    private (int Width, int Height)? _eyeResolution;
    /// <summary>The per-eye resolution from dcs.log, read off the UI thread (head of the file only, cached by length
    /// and time) whenever the inventory or Pimax Play's values are read again; replies reuse the last value.</summary>
    private async Task RefreshEyeResolution()
    {
        var log = DcsLogPath(_options ?? _inventory.OptionsPath);
        _eyeResolution = await Task.Run(() => PimaxFovea.ReadEyeResolution(log));
    }
}
