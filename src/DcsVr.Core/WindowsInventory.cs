using System.Diagnostics;
using Microsoft.Win32;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>DCS's own settings in the inventory the app holds, read again when options.lua changed since they were read
/// (<see cref="WindowsInventory.ReadDcsSettings"/>). Remembers the file, its write time and the settings it left in the
/// inventory: a scan that began before the change and ended after the reading, or an inventory put back, holds other
/// settings, so the file is read again. Called on one thread (the app's window).</summary>
public sealed class DcsSettingsRefresh
{
    private (string Path, DateTime Written, IReadOnlyDictionary<string, string> Settings)? _read;
    public async Task RefreshAsync(Func<string?> options, Func<InventorySnapshot> current, Action<InventorySnapshot> store, Func<string, Dictionary<string, string>>? read = null)
    {
        if (options() is not { } path) return;
        try
        {
            // The time first: a write during the reading is seen at the next call.
            var written = await Task.Run(() => File.GetLastWriteTimeUtc(path));
            if (_read is { } last && last.Path == path && last.Written == written && ReferenceEquals(last.Settings, current().DcsSettings)) return;
            var settings = await Task.Run(() => (read ?? WindowsInventory.ReadDcsSettings)(path));
            if (options() != path) return; // another options.lua was chosen meanwhile
            var now = current();
            // The same values keep the inventory as it is (HashLatestAsync hashes a replaced one again).
            if (now.DcsSettings.Count != settings.Count || settings.Any(s => now.DcsSettings.GetValueOrDefault(s.Key) != s.Value)) store(now with { DcsSettings = settings });
            _read = (path, written, current().DcsSettings);
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { } // being written: the last values stay
    }
}

public sealed class WindowsInventory
{
    /// <summary>"DCS" or "DCS.&lt;variant&gt;" from &lt;install&gt;\dcs_variant.txt, the Saved Games folder that install uses;
    /// null when there is no install or the file is missing (then DCS uses Saved Games\DCS, but older installs may differ).</summary>
    public static string? DcsVariantFolder(string? dcsDirectory)
    {
        if (dcsDirectory is null) return null;
        try
        {
            var file = Path.Combine(dcsDirectory, "dcs_variant.txt");
            if (!File.Exists(file)) return null;
            var variant = File.ReadAllText(file).Trim();
            return variant.Length == 0 ? "DCS" : variant.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ? null : "DCS." + variant;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The Pimax OpenXR runtime manifest: under Program Files, else wherever the registered runtimes say
    /// (Pimax Play installed on another drive).</summary>
    public static string PimaxRuntimeManifest(string? activeRuntime)
    {
        var standard = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), @"Pimax\Runtime\PiOpenXR_64.json");
        if (File.Exists(standard)) return standard;
        static bool Pimax(string? path) => path is not null && Path.GetFileName(path).StartsWith("PiOpenXR", StringComparison.OrdinalIgnoreCase) && File.Exists(path);
        if (Pimax(activeRuntime)) return Path.GetFullPath(activeRuntime!);
        try
        {
            using var runtimes = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1\AvailableRuntimes");
            if (runtimes?.GetValueNames().FirstOrDefault(Pimax) is { } found) return Path.GetFullPath(found);
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { }
        return standard;
    }

    /// <summary>Virtual Desktop's OpenXR runtime manifest (VDXR): under Program Files, else wherever the registered
    /// runtimes say; null when Virtual Desktop Streamer is not installed.</summary>
    public static string? VirtualDesktopRuntimeManifest(string? activeRuntime) =>
        RuntimeManifest(@"Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json", IsVirtualDesktopRuntime, activeRuntime);

    /// <summary>Meta's own OpenXR runtime manifest (Meta Horizon Link, formerly the Oculus software): in its standard folder,
    /// else wherever the registered runtimes say; null when it is not installed.</summary>
    public static string? MetaRuntimeManifest(string? activeRuntime) =>
        RuntimeManifest(@"Oculus\Support\oculus-runtime\" + MetaManifest, IsMetaRuntime, activeRuntime);

    /// <summary>PICO Connect's OpenXR runtime manifest, looked for the same way; null when it is not installed.</summary>
    public static string? PicoRuntimeManifest(string? activeRuntime) =>
        RuntimeManifest(@"PICO Connect\openvr_driver\resources\ps_xrt\" + PicoManifest, IsPicoRuntime, activeRuntime);

    /// <summary>A runtime's manifest: at its usual place under Program Files, else the active runtime, else a registered one.</summary>
    private static string? RuntimeManifest(string underProgramFiles, Func<string?, bool> isIt, string? activeRuntime)
    {
        var standard = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), underProgramFiles);
        if (File.Exists(standard)) return standard;
        if (isIt(activeRuntime) && File.Exists(activeRuntime)) return Path.GetFullPath(activeRuntime!);
        try
        {
            using var runtimes = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1\AvailableRuntimes");
            if (runtimes?.GetValueNames().FirstOrDefault(p => isIt(p) && File.Exists(p)) is { } found) return Path.GetFullPath(found);
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { }
        return null;
    }
    private const string MetaManifest = "oculus_openxr_64.json", PicoManifest = "picostreaming-openxr.json";
    /// <summary>True for the 64-bit manifest of Meta's PC runtime (the -32 one is for 32-bit games).</summary>
    public static bool IsMetaRuntime(string? manifest) =>
        manifest is not null && Path.GetFileName(manifest).Equals(MetaManifest, StringComparison.OrdinalIgnoreCase);

    /// <summary>True for PICO Connect's manifest.</summary>
    public static bool IsPicoRuntime(string? manifest) =>
        manifest is not null && Path.GetFileName(manifest).Equals(PicoManifest, StringComparison.OrdinalIgnoreCase);

    /// <summary>True for VDXR's 64-bit manifest (virtualdesktop-openxr.json; the -32 one is for 32-bit games).</summary>
    public static bool IsVirtualDesktopRuntime(string? manifest) =>
        manifest is not null && Path.GetFileName(manifest).Equals("virtualdesktop-openxr.json", StringComparison.OrdinalIgnoreCase);

    private const string SteamVrManifestName = "steamxr_win64.json";
    /// <summary>SteamVR's OpenXR runtime manifest: in the first of <paramref name="folders"/> that holds it; null when none does.</summary>
    public static string? SteamVrManifest(IEnumerable<string?> folders) =>
        folders.Where(f => !string.IsNullOrWhiteSpace(f) && Path.IsPathFullyQualified(f)).Select(f => Path.Combine(f!, SteamVrManifestName)).FirstOrDefault(File.Exists) is { } found ? Path.GetFullPath(found) : null;

    /// <summary>The active OpenXR runtime manifest (HKLM ...\Khronos\OpenXR\1 ActiveRuntime); null when unset or unreadable.</summary>
    public static string? ActiveOpenXrRuntime()
    {
        try
        {
            using var key = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1");
            return key?.GetValue("ActiveRuntime") as string;
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { return null; }
    }

    /// <summary>DCS's own settings the checks look at, from its options.lua. Read again on its own after DCS was open
    /// (WebBridge "changed"): the pilot may have changed them there.</summary>
    public static Dictionary<string, string> ReadDcsSettings(string options)
    {
        var settings = new Dictionary<string, string>(); var lua = new LuaOptions(File.ReadAllText(options));
        foreach (var path in new[] { "VR.openxr_quadView", "VR.openxr_eyeGaze", "VR.pixel_density", "graphics.Upscaling", "graphics.DLSS_PerfQuality", "graphics.AA", "graphics.MSAA", ControlService.ColorGradingSetting, "views.cockpit.mirrors", "views.cockpit.mirrorsEveryFrame", "graphics.maxFPS", "graphics.sync", "VR.custom_IPD_enable", "VR.custom_IPD", "sound.main_layout", "sound.driver_name", "difficulty.geffect" })
            if (lua.Get(path.Split('.')) is { } raw) settings[path] = raw;
        return settings;
    }
    /// <param name="hashFiles">Hash DCS.exe and the DLLs in its bin folder now (the CLI). The app passes false and fills the
    /// hashes with <see cref="WithFileHashes"/> only when the PC page or the diagnostic package shows them: they are
    /// hundreds of MB, read at every app start otherwise.</param>
    public InventorySnapshot Capture(string? executableOverride = null, string? optionsOverride = null, bool hashFiles = true)
    {
        var observations = new List<string>();
        var installed = InstalledPrograms(observations);
        // Exact product names only; other uninstall entries (mods, tools) can contain "DCS World". Empty locations are ignored.
        var dcsDirectory = installed.Where(p => p.Name.Equals("DCS World", StringComparison.OrdinalIgnoreCase) || p.Name.StartsWith("DCS World ", StringComparison.OrdinalIgnoreCase) || p.Name.StartsWith("DCS World_", StringComparison.OrdinalIgnoreCase))
            .Select(p => p.Directory).FirstOrDefault(d => !string.IsNullOrWhiteSpace(d) && HasDcsExecutable(d));
        // Eagle Dynamics' own key: what most DCS tools read, also present when the install was moved or its uninstall
        // entry has no location.
        dcsDirectory ??= new[] { @"SOFTWARE\Eagle Dynamics\DCS World", @"SOFTWARE\Eagle Dynamics\DCS World OpenBeta" }
            .Select(key => ReadString(RegistryHive.CurrentUser, key, "Path", observations)).FirstOrDefault(d => !string.IsNullOrWhiteSpace(d) && HasDcsExecutable(d!));
        var steamRoot = ReadString(RegistryHive.CurrentUser, @"SOFTWARE\Valve\Steam", "SteamPath", observations)
            ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86), "Steam");
        var libraries = SteamLibraries(steamRoot);
        dcsDirectory ??= libraries.Select(p => Path.Combine(p, "steamapps/common/DCSWorld")).FirstOrDefault(HasDcsExecutable);
        string? executable = executableOverride is not null ? Path.GetFullPath(executableOverride) : null;
        if (dcsDirectory is not null) dcsDirectory = Path.GetFullPath(dcsDirectory);
        if (executable is null && dcsDirectory is not null)
            // Current releases keep identical copies in bin and bin-mt; bin is what Steam and the launcher start.
            executable = new[] { @"bin\DCS.exe", @"bin-mt\DCS.exe" }.Select(p => Path.Combine(dcsDirectory, p)).FirstOrDefault(File.Exists);
        if (executable is not null && !File.Exists(executable)) { observations.Add("The selected DCS executable does not exist."); executable = null; }
        // A DCS.exe the pilot chose decides the install (and with it dcs_variant.txt, so the Saved Games folder): with a
        // release and an open beta installed, the one found automatically may be the other.
        if (executable is not null && (executableOverride is not null || dcsDirectory is null)) dcsDirectory = Path.GetDirectoryName(Path.GetDirectoryName(executable));
        var savedGames = new[] { SystemPaths.SavedGames(), Path.Combine(Environment.GetEnvironmentVariable("USERPROFILE") ?? Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Saved Games") }
            .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        // DCS picks its Saved Games folder from dcs_variant.txt in its install ("openbeta" → Saved Games\DCS.openbeta);
        // without it, Saved Games\DCS. With both folders present, the fixed order alone could pick the one DCS ignores.
        var variant = DcsVariantFolder(dcsDirectory);
        var folders = variant is null ? new[] { "DCS", "DCS.openbeta" } : new[] { variant };
        string? options = optionsOverride is not null ? Path.GetFullPath(optionsOverride) : savedGames.SelectMany(folder => folders
            .Select(p => Path.Combine(folder, p, @"Config\options.lua"))).FirstOrDefault(File.Exists);
        if (options is null)
            observations.Add(savedGames.Any(folder => Directory.Exists(Path.Combine(folder, variant ?? "DCS")))
                ? "DCS has not saved its settings yet (no options.lua in " + Path.Combine(savedGames[0], variant ?? "DCS", "Config") + "). Start DCS once, to the main menu, and close it; then detect again."
                : "Saved Games settings not detected. Searched: " + string.Join("; ", savedGames) + ". If DCS was never started, start it once to the main menu and close it; otherwise select the matching options.lua.");
        else if (optionsOverride is null && variant is null && savedGames.Any(folder => File.Exists(Path.Combine(folder, "DCS", @"Config\options.lua")) && File.Exists(Path.Combine(folder, "DCS.openbeta", @"Config\options.lua"))))
            observations.Add("Both Saved Games\\DCS and Saved Games\\DCS.openbeta exist and the DCS install does not say which it uses; " + options + " was chosen. Select the other options.lua if DCS uses it.");
        if (options is not null && !File.Exists(options)) { observations.Add("The selected options.lua file does not exist."); options = null; }
        var activeRuntime = ReadString(RegistryHive.LocalMachine, @"SOFTWARE\Khronos\OpenXR\1", "ActiveRuntime", observations);
        var pimaxManifest = PimaxRuntimeManifest(activeRuntime);
        // An uninstall entry or a Steam library can still name a folder SteamVR was moved away from.
        var steamManifest = SteamVrManifest([
            .. installed.Where(p => p.Name.Equals("SteamVR", StringComparison.OrdinalIgnoreCase)).Select(p => p.Directory),
            .. libraries.Select(p => Path.Combine(p, "steamapps/common/SteamVR")),
            DetectionSources.OpenVrPath("runtime"),
            Path.GetFileName(activeRuntime) is { } name && name.Equals(SteamVrManifestName, StringComparison.OrdinalIgnoreCase) ? Path.GetDirectoryName(activeRuntime) : null]);
        var steamDirectory = Path.GetDirectoryName(steamManifest);
        var files = new List<FileFact>();
        if (executable is not null)
        {
            files.Add(Fact(executable, hashFiles));
            var bin = Path.GetDirectoryName(executable)!;
            foreach (var file in new[] { "nvngx_dlss.dll", "nvngx_dlssnr.dll", "dxgi.dll", "version.dll", "openxr_loader.dll" }) files.Add(Fact(Path.Combine(bin, file), hashFiles));
        }
        var settings = new Dictionary<string, string>();
        if (options is not null)
        {
            try { settings = ReadDcsSettings(options); }
            catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { observations.Add(e.Message); }
        }
        string? autoexecPath = options is null ? null : Path.Combine(Path.GetDirectoryName(options)!, "autoexec.cfg");
        string? autoexecFps = null; var autoexecUnknown = false; var hudAfterDlss = false;
        if (File.Exists(autoexecPath))
        {
            try
            {
                var autoexecText = File.ReadAllText(autoexecPath);
                (autoexecFps, autoexecUnknown) = FramePacing.ReadAutoexec(autoexecText); files.Add(Fact(autoexecPath!, hash: true));
                hudAfterDlss = FramePacing.HudAfterDlss(autoexecText);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { autoexecUnknown = true; observations.Add("Cannot inspect autoexec.cfg: " + e.Message); }
        }
        else autoexecPath = null;
        static bool Runs(string name)
        {
            var processes = Process.GetProcessesByName(name);
            foreach (var process in processes) process.Dispose();
            return processes.Length > 0;
        }
        var limiterProcesses = new[] { "RTSS", "RTSSHooksLoader", "RTSSHooksLoader64" }.Where(Runs).ToList();
        // Pimax Play (or EVO) by name first; "PimaxXR" (mbucchia's runtime) or another Pimax entry is not its version (audit 2026-12-13).
        var pimax = installed.Where(p => p.Name.Contains("Pimax", StringComparison.OrdinalIgnoreCase) && !p.Name.Contains("PimaxXR", StringComparison.OrdinalIgnoreCase))
            .OrderBy(p => p.Name.StartsWith("Pimax Play", StringComparison.OrdinalIgnoreCase) || p.Name.StartsWith("Pimax EVO", StringComparison.OrdinalIgnoreCase) ? 0 : 1).FirstOrDefault();
        var layers = ReadLayers(observations);
        var drivers = ReadDrivers(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "openvr/openvrpaths.vrpath"), steamDirectory, observations);
        var dcsRunning = DcsProcess.AnyRunning();
        return new()
        {
            DcsExecutable = executable, OptionsPath = options,
            ActiveRuntime = activeRuntime, PimaxRuntime = File.Exists(pimaxManifest) ? pimaxManifest : null,
            SteamVrRuntime = steamManifest,
            VirtualDesktopRuntime = VirtualDesktopRuntimeManifest(activeRuntime), MetaRuntime = MetaRuntimeManifest(activeRuntime), PicoRuntime = PicoRuntimeManifest(activeRuntime),
            PimaxVersion = pimax.Version,
            DcsRunning = dcsRunning,
            Files = files, Layers = layers, Drivers = drivers, DcsSettings = settings, Observations = observations,
            AutoexecPath = autoexecPath, AutoexecMaxFps = autoexecFps, AutoexecPacingUnknown = autoexecUnknown, AutoexecHudAfterDlss = autoexecPath is null ? null : hudAfterDlss,
            LimiterProcesses = limiterProcesses, ProcessLassoRunning = ProcessLasso.ProcessNames.Any(Runs)
        };
    }

    // The hash is shown on the PC page and goes into the diagnostic package only: hashed again when the file changed.
    // Without hash, it stays null until WithFileHashes fills it.
    private static FileFact Fact(string path, bool hash)
    {
        if (!File.Exists(path)) return new(path, false, null, null);
        try { return new(path, true, FileVersionInfo.GetVersionInfo(path).FileVersion, hash ? Hashing.FileSha256Cached(path) : null); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return new(path, true, null, null); }
    }

    /// <summary><paramref name="inventory"/> with the hash of each file it lists that has none yet: what
    /// <see cref="Capture"/> with hashFiles gives (a file that cannot be read keeps none).</summary>
    public static InventorySnapshot WithFileHashes(InventorySnapshot inventory)
    {
        if (inventory.Files.All(f => !f.Exists || f.Sha256 is not null)) return inventory;
        return inventory with
        {
            Files = [.. inventory.Files.Select(f =>
            {
                if (!f.Exists || f.Sha256 is not null) return f;
                try { return File.Exists(f.Path) ? f with { Sha256 = Hashing.FileSha256Cached(f.Path) } : f; }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return f; }
            })]
        };
    }

    /// <summary>Hashes the files of the inventory <paramref name="current"/> holds now (<see cref="WithFileHashes"/>, off the
    /// caller's thread) and stores the result with <paramref name="store"/> only while that inventory is still the current
    /// one: a scan that came in meanwhile is never put back to the older inventory; its own files are hashed instead (at
    /// most <paramref name="attempts"/> rounds). True when a hashed inventory was stored.</summary>
    public static async Task<bool> HashLatestAsync(Func<InventorySnapshot> current, Action<InventorySnapshot> store, int attempts = 2, Func<InventorySnapshot, InventorySnapshot>? hash = null)
    {
        hash ??= WithFileHashes;
        for (var round = 0; round < attempts; round++)
        {
            var scanned = current();
            var hashed = await Task.Run(() => hash(scanned));
            if (!ReferenceEquals(current(), scanned)) continue;
            store(hashed);
            return true;
        }
        return false;
    }

    private static bool HasDcsExecutable(string directory) =>
        File.Exists(Path.Combine(directory, "bin/DCS.exe")) || File.Exists(Path.Combine(directory, "bin-mt/DCS.exe"));

    private static List<(string Name, string? Directory, string? Version)> InstalledPrograms(List<string> observations)
    {
        var result = new List<(string, string?, string?)>();
        foreach (var hive in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
        foreach (var view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
        {
            try
            {
                using var root = RegistryKey.OpenBaseKey(hive, view);
                using var uninstall = root.OpenSubKey(@"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall");
                if (uninstall is null) continue;
                foreach (var key in uninstall.GetSubKeyNames())
                {
                    using var app = uninstall.OpenSubKey(key);
                    if (app?.GetValue("DisplayName") is string name)
                        result.Add((name, app.GetValue("InstallLocation") as string, app.GetValue("DisplayVersion") as string));
                }
            }
            catch (Exception e) when (e is UnauthorizedAccessException or System.Security.SecurityException or IOException) { observations.Add($"Registry inventory: {e.Message}"); }
        }
        return result;
    }

    private static string? ReadString(RegistryHive hive, string key, string name, List<string> observations)
    {
        try
        {
            using var root = RegistryKey.OpenBaseKey(hive, RegistryView.Registry64);
            using var value = root.OpenSubKey(key);
            return value?.GetValue(name) as string;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException) { observations.Add(e.Message); return null; }
    }

    private static List<LayerFact> ReadLayers(List<string> observations)
    {
        var result = new List<LayerFact>();
        foreach (var hive in new[] { RegistryHive.LocalMachine, RegistryHive.CurrentUser })
        {
            try
            {
                using var root = RegistryKey.OpenBaseKey(hive, RegistryView.Registry64);
                using var layers = root.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit");
                if (layers is null) continue;
                foreach (var path in layers.GetValueNames())
                {
                    string? name = null, dll = null;
                    try
                    {
                        using var manifest = System.Text.Json.JsonDocument.Parse(File.ReadAllText(path));
                        var api = manifest.RootElement.GetProperty("api_layer");
                        name = api.GetProperty("name").GetString();
                        if (api.TryGetProperty("library_path", out var library) && library.GetString() is { } relative)
                            dll = Path.GetFullPath(relative, Path.GetDirectoryName(path)!);
                    }
                    catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or KeyNotFoundException or ArgumentException or InvalidOperationException)
                    { observations.Add($"Cannot read layer manifest: {Path.GetFileName(path)}."); }
                    result.Add(new(hive.ToString(), path, layers.GetValue(path) is int v && v == 0, name, dll, dll is not null && File.Exists(dll)));
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException) { observations.Add(e.Message); }
        }
        return result;
    }

    public static IReadOnlyList<string> SteamLibraries(string root)
    {
        var paths = new List<string> { Path.GetFullPath(root) };
        try
        {
            var vdf = File.ReadAllText(Path.Combine(root, "steamapps/libraryfolders.vdf"));
            foreach (Match match in Regex.Matches(vdf, "\"(?:path|[0-9]+)\"\\s+\"([^\"]+)\""))
            {
                var value = match.Groups[1].Value.Replace("\\\\", "\\");
                if (Path.IsPathFullyQualified(value)) paths.Add(Path.GetFullPath(value));
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { }
        return paths.Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
    }

    public static IReadOnlyList<DriverFact> ReadDrivers(string registration, string? steamDirectory, List<string> observations)
    {
        var paths = new List<string>(); var configPaths = new List<string>();
        try
        {
            using var json = JsonDocument.Parse(File.ReadAllText(registration));
            if (json.RootElement.TryGetProperty("external_drivers", out var drivers))
                paths.AddRange(drivers.EnumerateArray().Select(d => d.GetString()).OfType<string>());
            if (json.RootElement.TryGetProperty("config", out var configs))
                configPaths.AddRange(configs.EnumerateArray().Select(d => d.GetString()).OfType<string>());
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException) { observations.Add("SteamVR driver registration could not be read: " + e.Message); }
        if (steamDirectory is not null && Directory.Exists(Path.Combine(steamDirectory, "drivers")))
            paths.AddRange(Directory.EnumerateDirectories(Path.Combine(steamDirectory, "drivers")));
        var blocked = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var config in configPaths)
        {
            try
            {
                using var settings = JsonDocument.Parse(File.ReadAllText(Path.Combine(config, "steamvr.vrsettings")));
                foreach (var item in settings.RootElement.EnumerateObject())
                    if (item.Name.StartsWith("driver_", StringComparison.Ordinal) &&
                        ((item.Value.TryGetProperty("blocked_by_safe_mode", out var block) && block.ValueKind == JsonValueKind.True) ||
                         (item.Value.TryGetProperty("enable", out var enabled) && enabled.ValueKind == JsonValueKind.False))) blocked.Add(item.Name[7..]);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException) { }
        }
        var result = new List<DriverFact>();
        foreach (var path in paths.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            try
            {
                using var manifest = JsonDocument.Parse(File.ReadAllText(Path.Combine(path, "driver.vrdrivermanifest")));
                var name = manifest.RootElement.GetProperty("name").GetString()!;
                result.Add(new(name, Path.GetFullPath(path), NativeBinary.IsX64(Path.Combine(path, "bin/win64/driver_" + name + ".dll")), blocked.Contains(name),
                    manifest.RootElement.TryGetProperty("version", out var version) ? version.GetString() : null));
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or ArgumentException or KeyNotFoundException or InvalidOperationException) { observations.Add("SteamVR driver manifest could not be read: " + path); }
        }
        return result;
    }
}
