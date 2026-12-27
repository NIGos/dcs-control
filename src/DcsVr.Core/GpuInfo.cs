using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace DcsVr.Core;

/// <summary>A display adapter Windows has a driver for.</summary>
/// <param name="Vendor">NVIDIA, AMD, Intel or Other (from the PCI vendor id).</param>
/// <param name="MemoryBytes">Its own video memory (the driver's HardwareInformation.qwMemorySize, else MemorySize); null
/// when the driver does not say.</param>
public sealed record GpuAdapter(string Name, string Vendor, string? Driver, long? MemoryBytes = null);

/// <summary>
/// The PC's graphics adapters present now, read once from the display class in the registry (no GPU API is loaded). DLSS 5,
/// Foveated Super Resolution and NVIDIA optical-flow frame generation need an NVIDIA RTX card; FidelityFX frame
/// generation runs on any of them. Virtual adapters (remote desktop, TeamViewer, Parsec) are left out.
/// </summary>
public static partial class GpuInfo
{
    private static readonly Lazy<IReadOnlyList<GpuAdapter>> Detected = new(ReadRegistry);
    /// <summary>Replaceable so tests and the offline verification never depend on the build machine's GPU.</summary>
    public static Func<IReadOnlyList<GpuAdapter>> Adapters { get; set; } = () => Detected.Value;

    /// <summary>An NVIDIA GeForce/Quadro/data-center RTX (or TITAN RTX) adapter is present.</summary>
    public static bool HasNvidiaRtx => Adapters().Any(IsNvidiaRtx);
    /// <summary>The adapters could not be read: nothing is blocked on the GPU's account.</summary>
    public static bool Unknown => Adapters().Count == 0;
    public static bool IsNvidiaRtx(GpuAdapter a) => a.Vendor == "NVIDIA" && RtxRegex().IsMatch(a.Name);
    /// <summary>Every NVIDIA RTX adapter is an RTX 50 card (NVIDIA's DLSS 5 runtime runs as released, no patch needed).</summary>
    public static bool OnlyRtx50 => Adapters().Where(IsNvidiaRtx).ToList() is { Count: > 0 } rtx && rtx.All(a => Rtx50Regex().IsMatch(a.Name));
    /// <summary>The DLSS 5 runtime's info line for a compatibility-patched (or unsigned) copy on a PC whose RTX cards are
    /// all RTX 50 (GitHub #33): the patch is only for RTX 20-40. Null otherwise.</summary>
    public static string? PatchedRuntimeNote(bool modified) =>
        modified && OnlyRtx50 ? "Patched copy for RTX 20-40 cards. Your RTX 50 runs NVIDIA's original file." : null;
    /// <summary>Every NVIDIA RTX adapter is a GeForce RTX 20, 30 or 40 card (by name; workstation cards and unknown names
    /// never count), where NVIDIA's original DLSS 5 runtime does not run.</summary>
    public static bool OnlyRtx20To40 => Adapters().Where(IsNvidiaRtx).ToList() is { Count: > 0 } rtx && rtx.All(a => Rtx20To40Regex().IsMatch(a.Name));
    /// <summary>The saved DLSS 5 runtime's info line: the patched-copy note above, or for NVIDIA's original file on a PC
    /// whose RTX cards are all RTX 20-40, that DLSS 5 will not apply there (in flight: "ON but not applied").</summary>
    public static string? RuntimeNote(bool modified) => PatchedRuntimeNote(modified)
        ?? (!modified && OnlyRtx20To40 ? "NVIDIA's original file runs only on RTX 50 cards, so DLSS 5 will not apply on this PC's " + string.Join(", ", Adapters().Where(IsNvidiaRtx).Select(a => a.Name)) + ". See \"RTX 20, 30 and 40 cards\" in the user guide." : null);
    /// <summary>What the DLSS 5 page says while the file is missing, for the card in this PC: the pilot searches the web
    /// for the file's name. Only NVIDIA's original can be told by its signature. Null without an RTX card.</summary>
    public static string? RuntimeSearchHint => !HasNvidiaRtx ? null
        : OnlyRtx50 ? "Search the web for this exact file name, then choose the file here. DCS Control checks whether it is NVIDIA's original."
        : OnlyRtx20To40 ? "Search the web for this exact file name. Your card needs a version changed by the community. It is unofficial and DCS Control can't check that it is safe, so only use a source you trust. You need a .dll file, never an installer."
        : "Search the web for this exact file name, then choose the file here. You need a .dll file, never an installer.";
    /// <summary>"AMD Radeon RX 7900 XTX" (the names of the real adapters, for messages).</summary>
    public static string Names => string.Join(", ", Adapters().Select(a => a.Name));
    /// <summary>The adapter DCS renders on, for its video memory: DCS uses the main graphics card, and next to a
    /// processor's built-in graphics (a few hundred MB of its own) or a second, smaller card that is the one with the
    /// most memory of its own. Null when no adapter reports its memory.</summary>
    public static GpuAdapter? DcsAdapter => Pick(Adapters());
    internal static GpuAdapter? Pick(IReadOnlyList<GpuAdapter> adapters) =>
        adapters.Where(a => a.MemoryBytes is > 0).OrderByDescending(a => a.MemoryBytes).FirstOrDefault();

    [GeneratedRegex(@"\bRTX\b|\bTITAN RTX\b|\b(?:A|L)\d{2,4}\b|\bH100\b", RegexOptions.IgnoreCase)] private static partial Regex RtxRegex();
    [GeneratedRegex(@"VEN_([0-9A-F]{4})", RegexOptions.IgnoreCase)] private static partial Regex VendorRegex();
    // GeForce numbers only: RTX 2050 to 5090 have a third digit above 0. The workstation cards "RTX 2000/4000/5000 Ada"
    // (Ada generation, like the GeForce RTX 40) and "RTX 4500/6000" are not GeForce RTX 50 or RTX 20-40 cards.
    [GeneratedRegex(@"\bRTX\s*50[1-9]0\b", RegexOptions.IgnoreCase)] private static partial Regex Rtx50Regex();
    [GeneratedRegex(@"\bRTX\s*[234]0[1-9]0\b", RegexOptions.IgnoreCase)] private static partial Regex Rtx20To40Regex();

    private static IReadOnlyList<GpuAdapter> ReadRegistry()
    {
        try
        {
            using var display = Registry.LocalMachine.OpenSubKey(DisplayClass);
            return ReadAdapters(display, PresentDisplayDrivers());
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { return []; }
    }

    private const string DisplayClass = @"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";

    /// <summary>The adapters of the display class key <paramref name="display"/> (its 0000, 0001, ... subkeys). Windows
    /// keeps the subkey of a card that was removed (a PC moved from NVIDIA to AMD still lists the NVIDIA card), so only
    /// the subkeys named in <paramref name="present"/> count: the "{class}\NNNN" driver keys of the display devices
    /// present now (<see cref="PresentDisplayDrivers"/>). Null: presence unknown, every subkey counts.</summary>
    internal static IReadOnlyList<GpuAdapter> ReadAdapters(RegistryKey? display, IReadOnlySet<string>? present)
    {
        var adapters = new List<GpuAdapter>();
        foreach (var name in display?.GetSubKeyNames().Where(k => k.Length == 4 && k.All(char.IsDigit)) ?? [])
        {
            if (present is not null && !present.Contains(name)) continue;
            using var key = display!.OpenSubKey(name);
            if (key?.GetValue("DriverDesc") is not string description) continue;
            var device = key.GetValue("MatchingDeviceId") as string ?? "";
            var vendor = VendorRegex().Match(device) is { Success: true } m ? m.Groups[1].Value.ToUpperInvariant() switch
            {
                "10DE" => "NVIDIA", "1002" or "1022" => "AMD", "8086" => "Intel", _ => "Other"
            } : "Other";
            // Only real PCI adapters: virtual displays (remote desktop, TeamViewer, Parsec, IddCx) have no PCI vendor.
            if (vendor == "Other" && !device.StartsWith("pci", StringComparison.OrdinalIgnoreCase)) continue;
            adapters.Add(new(description.Trim(), vendor, key.GetValue("DriverVersion") as string, MemorySize(key)));
        }
        return adapters;
    }

    /// <summary>The adapter's own video memory from its driver key: HardwareInformation.qwMemorySize (a QWORD, exact on
    /// cards over 4 GB), else HardwareInformation.MemorySize (a DWORD or binary, which drivers cap at 4 GB). Null when
    /// neither is there or it reads 0.</summary>
    internal static long? MemorySize(RegistryKey key)
    {
        static long? Read(object? value) => value switch
        {
            long q => q,
            int d => (uint)d,
            byte[] { Length: >= 8 } b => BitConverter.ToInt64(b, 0),
            byte[] { Length: >= 4 } b => BitConverter.ToUInt32(b, 0),
            _ => null
        };
        var size = Read(key.GetValue("HardwareInformation.qwMemorySize")) ?? Read(key.GetValue("HardwareInformation.MemorySize"));
        return size is > 0 ? size : null;
    }

    /// <summary>The display-class driver subkeys ("0000", ...) of the display devices present now (SetupAPI, present
    /// devices only; no GPU API is loaded), or null when they cannot be listed or none is found.</summary>
    private static HashSet<string>? PresentDisplayDrivers()
    {
        var display = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
        var set = SetupDiGetClassDevsW(ref display, IntPtr.Zero, IntPtr.Zero, DigcfPresent);
        if (set == IntPtr.Zero || set == new IntPtr(-1)) return null;
        try
        {
            var found = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var buffer = new byte[1024];
            for (uint i = 0; ; i++)
            {
                var data = new SpDevinfoData { CbSize = (uint)System.Runtime.InteropServices.Marshal.SizeOf<SpDevinfoData>() };
                if (!SetupDiEnumDeviceInfo(set, i, ref data)) break;
                // SPDRP_DRIVER: "{4d36e968-...}\0001", the device's subkey of the display class.
                if (!SetupDiGetDeviceRegistryPropertyW(set, ref data, SpdrpDriver, out _, buffer, (uint)buffer.Length, out var size) || size < 4) continue;
                var driver = System.Text.Encoding.Unicode.GetString(buffer, 0, (int)size).TrimEnd('\0');
                if (driver.LastIndexOf('\\') is var slash and >= 0) found.Add(driver[(slash + 1)..]);
            }
            return PresenceFilter(found);
        }
        finally { SetupDiDestroyDeviceInfoList(set); }
    }

    /// <summary>The presence filter for <see cref="ReadAdapters"/> from the driver subkeys SetupAPI listed: none listed
    /// means presence is unknown (null, every subkey counts), never "no adapter present", which would hide every card.</summary>
    internal static HashSet<string>? PresenceFilter(HashSet<string> found) => found.Count == 0 ? null : found;

    private const uint DigcfPresent = 0x2, SpdrpDriver = 0x9;
    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    private struct SpDevinfoData { public uint CbSize; public Guid ClassGuid; public uint DevInst; public IntPtr Reserved; }
    [System.Runtime.InteropServices.DllImport("setupapi.dll", SetLastError = true)]
    private static extern IntPtr SetupDiGetClassDevsW(ref Guid classGuid, IntPtr enumerator, IntPtr parent, uint flags);
    [System.Runtime.InteropServices.DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiEnumDeviceInfo(IntPtr set, uint index, ref SpDevinfoData data);
    [System.Runtime.InteropServices.DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiGetDeviceRegistryPropertyW(IntPtr set, ref SpDevinfoData data, uint property, out uint type, byte[] buffer, uint size, out uint required);
    [System.Runtime.InteropServices.DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
}

/// <summary>The PC's CPU maker, for the options that work on one only (the AMD low-power pacer: MONITORX/MWAITX).</summary>
public static class CpuInfo
{
    private static readonly Lazy<string?> Vendor = new(() =>
    {
        try { using var cpu = Registry.LocalMachine.OpenSubKey(@"HARDWARE\DESCRIPTION\System\CentralProcessor\0"); return cpu?.GetValue("VendorIdentifier") as string; }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { return null; }
    });
    /// <summary>True on an AMD CPU, false on another, null when unknown (nothing is greyed out then). Replaceable for tests.</summary>
    public static Func<bool?> IsAmd { get; set; } = () => Vendor.Value is { } v ? v.Trim() == "AuthenticAMD" : null;
}
