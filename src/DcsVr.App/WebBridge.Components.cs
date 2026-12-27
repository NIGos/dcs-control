using System.Diagnostics;
using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

// What stands beside the profile: setup guides, file pickers, the engine's files, the desktop Tobii services, the Sboys
// tool and the pilot's HRTF sets.
internal sealed partial class WebBridge
{
    /// <summary>Opens a setup guide in the browser: the page sends its name, never an address.</summary>
    private void OpenGuide(JsonElement data)
    {
        EnsureInteractive(); var guide = data.GetProperty("guide").GetString();
        var url = guide switch {
            "sboys" => "https://github.com/sboys3/CustomHeadsetOpenVR/releases/tag/" + PackageCatalog.Get("sboys").Version,
            "gaze" => "https://github.com/mbucchia/Quad-Views-Foveated/wiki/Pimax-Crystal",
            "pimax" => "https://pimax.com/pages/downloads",
            "steamvr" => "https://store.steampowered.com/app/250820/SteamVR/",
            "virtualdesktop" => "https://www.vrdesktop.net/",
            "pico" => "https://www.picoxr.com/global/software/pico-link",
            "metalink" => "https://www.meta.com/help/quest/140991407990979/",
            "eyetracking" => "https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking",
            "vcredist" => "https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist",
            "nvidia" => "https://www.nvidia.com/en-us/drivers/", _ => throw new InvalidDataException("Unknown setup guide.") };
        using (var process = FlightPriority.App.Start(new ProcessStartInfo(url) { UseShellExecute = true })) { }
    }
    /// <summary>The file or folder the pilot picks for a setting; null when the dialog is cancelled.</summary>
    private string Browse(string? id, JsonElement data)
    {
        EnsureInteractive();
        var target = data.GetProperty("target").GetString();
        if (target is "quadViewsLayerDirectory")
        {
            var folder = new OpenFolderDialog { Title = "Select provider folder" };
            return Reply(id, new { path = folder.ShowDialog(owner) == true ? folder.FolderName : null });
        }
        // DLSS 5: NVIDIA's DLSS files are listed, not only nvngx_dlssnr.dll, so a folder holding only nvngx_dlss.dll
        // does not look empty; picking another file says what is missing (NeuralRuntimeStore.Locate, GitHub #70).
        var file = new OpenFileDialog { Title = target is "neuralRuntimePath" ? "Select nvngx_dlssnr.dll, NVIDIA's DLSS 5 file" : "Select component", Filter = target switch { "dcs" => "DCS executable|DCS.exe", "options" => "DCS settings|options.lua", "neuralRuntimePath" => "NVIDIA DLSS files|nvngx_dlss*.dll|All DLL files|*.dll","engineDevPayloadPath" => "DcsQvCull payload|*.dll", "engineDevIniPath" => "DcsQvCull settings|*.ini", _ => "OpenXR manifest|*.json" } };
        return Reply(id, new { path = file.ShowDialog(owner) == true ? file.FileName : null });
    }
    /// <summary>Opens the engine optimizations' newest test report or their log.</summary>
    private void OpenEngineFile(JsonElement data)
    {
        EnsureInteractive();
        var openOptions = EngineOptionsPath() ?? throw new InvalidOperationException("Select DCS's options.lua first.");
        var engineStatus = EngineOptimizations.Read(openOptions, DcsLogPath(openOptions), DcsRunning(), EngineOptimizations.AppliedAt(service.Originals.ReadCurrent(), openOptions));
        var engineTarget = data.GetProperty("target").GetString() switch
        {
            "report" => engineStatus.LastReport ?? throw new InvalidOperationException("No test report yet."),
            "log" => engineStatus.LogPath ?? throw new InvalidOperationException("No log yet: DCS writes it when it loads the module."),
            _ => throw new InvalidDataException("Unknown file.")
        };
        using (var process = FlightPriority.App.Start(new ProcessStartInfo(engineTarget) { UseShellExecute = true })) { }
    }
    /// <summary>The same as DcsVr.Cli clear-shader-cache; never while DCS runs (the module reads and writes it).</summary>
    private async Task<string> ClearShaderCache(string? id)
    {
        EnsureInteractive();
        if (DcsRunning()) throw new InvalidOperationException("Close DCS first: it uses the shader cache while it runs.");
        // This DCS's cache: the one the Engine page shows (see engineStatus).
        var (clearedFiles, clearedBytes) = await Task.Run(() => EngineShaderCache.Clear(EngineShaderCache.InUse(service.StateRoot, EngineOptionsPath()).Directory));
        return Reply(id, new { message = clearedFiles == 0 ? "The shader cache was already empty."
            : string.Format(System.Globalization.CultureInfo.InvariantCulture, "Cleared {0} shader variants ({1:0.0} MB). DCS prepares them again in the first minutes of the next flight.", clearedFiles, clearedBytes / 1048576.0) });
    }
    /// <summary>Desktop Tobii services an ended helper left stopped: started again by the CLI, with one Windows prompt.</summary>
    private async Task ResumeTobii()
    {
        EnsureInteractive();
        var tobii = BoostRuntime.TobiiResumeStart(service.StateRoot) ?? throw new InvalidOperationException("A file of DCS Control is missing, so the eye tracker cannot be restarted from here. Restart the \"Tobii Service\" service in Services, or restart Windows.");
        _status = await Task.Run(() =>
        {
            try { using var process = FlightPriority.App.Start(tobii); process?.WaitForExit(); }
            catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 1223) { return "The Windows prompt was declined: the desktop Tobii eye tracker is still stopped."; }
            return BoostRuntime.TobiiLeftPaused(service.StateRoot)
                ? "The desktop Tobii eye tracker could not be started. Restart the \"Tobii Service\" service in Services, or restart Windows."
                : "Desktop Tobii eye tracker started again.";
        });
    }
    /// <summary>The official Sboys ZIP the pilot already has, then as Download and verify.</summary>
    private async Task ImportSboys()
    {
        EnsureInteractive(); var sboysImport = new OpenFileDialog { Title = "Import official Sboys " + PackageCatalog.Get("sboys").Version + " ZIP", Filter = "Official Sboys archive|*.zip" };
        if (sboysImport.ShowDialog(owner) != true) return;
        await PackageAcquisition.Acquire(PackageCatalog.Get("sboys"), Path.Combine(service.StateRoot, "cache"), sboysImport.FileName);
        await PrepareSboys();
    }
    /// <summary>Download and verify: the Sboys archive (bundled, kept or downloaded), unpacked and ready to open.</summary>
    private async Task PrepareSboys()
    {
        var sboysPackage = PackageCatalog.Get("sboys");
        var bundled = Path.Combine(service.PackageRoot, sboysPackage.ArchiveName);
        var cached = Path.Combine(service.StateRoot, "cache", sboysPackage.ArchiveName);
        if (offline && !File.Exists(bundled) && !File.Exists(cached)) throw new InvalidOperationException("Network downloads are disabled during offline verification.");
        var archive = await PackageAcquisition.Acquire(sboysPackage, Path.Combine(service.StateRoot, "cache"), File.Exists(bundled) ? bundled : null);
        _sboys = await Task.Run(() => {
            var sboysCache = new ComponentCache(Path.Combine(service.StateRoot, "cache"));
            sboysCache.RemoveStaleStaging(TimeSpan.FromHours(1));
            // Always the same folder: SteamVR runs the driver from it.
            var folder = sboysCache.Unpack(sboysPackage, archive, PackageCatalog.SboysFolder(service.StateRoot));
            _sboysHashes = Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).ToDictionary(p => p, Hashing.FileSha256, StringComparer.OrdinalIgnoreCase);
            return Directory.EnumerateFiles(folder, "custom-headset-gui.exe", SearchOption.AllDirectories).Single();
        });
        _report = "Verified Sboys configuration tool:\n" + _sboys; _status = "Sboys " + sboysPackage.Version + " is ready. Open the Sboys tool, choose About → Install driver, set up tracking, then press Check this PC.";
    }
    /// <summary>A personal SOFA file, converted once into the app's HRTF library (never kept itself). The file is
    /// picked here; a name already taken comes back as needName, and the page sends the new name (the file
    /// stays on this side). The offline verification gives a fixture path instead of the dialog.</summary>
    private async Task<string> ImportHrtf(string? id, JsonElement data)
    {
        var library = service.Hrtf;
        string? sofa;
        if (data.TryGetProperty("name", out var chosen) && chosen.ValueKind == JsonValueKind.String)
        {
            // The second step: the file picked before. A name the library would refuse asks again (the file is kept).
            sofa = _pendingSofa;
            var again = chosen.GetString()!.Trim();
            if (sofa is not null && (!Binaural.IsValidHrtfName(again) || again.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase)))
                return Reply(id, new { needName = true, invalid = HrtfLibrary.NameRule, suggested = library.FreeName(Binaural.NameFrom(again.Length > 0 ? again : Path.GetFileNameWithoutExtension(sofa))) });
        }
        else if (offline && data.TryGetProperty("fixture", out var fixturePath) && fixturePath.ValueKind == JsonValueKind.String) sofa = fixturePath.GetString();
        else
        {
            EnsureInteractive();
            var sofaDialog = new OpenFileDialog { Title = "Import your HRTF (SOFA file)", Filter = "SOFA HRTF|*.sofa" };
            sofa = sofaDialog.ShowDialog(owner) == true ? sofaDialog.FileName : null;
        }
        if (sofa is null) return Reply(id, new { cancelled = true });
        var wanted = chosen.ValueKind == JsonValueKind.String ? chosen.GetString()!.Trim() : Binaural.NameFrom(Path.GetFileNameWithoutExtension(sofa));
        try
        {
            var set = await Task.Run(() => library.Import(sofa, wanted, _hrtfConverter));
            _pendingSofa = null; Invalidate();
            // Never the set's name: the pilot names it, often after a person, and app.log goes into diagnostic packages.
            AppLog.Info("HRTF imported: a personal set (" + set.Directions + " directions, " + set.SampleRate + " Hz)");
            return Reply(id, new { imported = set, hrtfSets = library.List(), message = $"Imported \"{set.Name}\": {set.Directions} directions, {set.SampleRate} Hz. It is now selected." });
        }
        catch (HrtfNameTakenException taken) { _pendingSofa = sofa; return Reply(id, new { needName = true, taken = taken.Name, suggested = taken.Suggested }); }
        catch (Exception e) when (e is HrtfConversionException or InvalidDataException or InvalidOperationException or IOException or UnauthorizedAccessException)
        { _pendingSofa = null; AppLog.Info("HRTF import refused: " + e.Message.Replace(sofa, "the SOFA file", StringComparison.OrdinalIgnoreCase).Replace(Path.GetFileName(sofa), "the SOFA file", StringComparison.OrdinalIgnoreCase)); return Reply(id, new { refused = e.Message, hrtfSets = library.List() }); }
    }
}
