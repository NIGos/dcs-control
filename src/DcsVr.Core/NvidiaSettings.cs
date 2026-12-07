using System.Runtime.InteropServices;

namespace DcsVr.Core;

/// <summary>NVIDIA Control Panel's "Threaded optimization" as DCS gets it.</summary>
public enum ThreadedOptimization { Unknown, Auto, On, Off }

/// <param name="Value">The value DCS gets: its own program profile's when set there, otherwise the global one.</param>
/// <param name="FromDcsProfile">The value comes from the DCS program profile (otherwise from Global settings).</param>
public sealed record ThreadedOptimizationSetting(ThreadedOptimization Value, bool FromDcsProfile)
{
    public string Where => FromDcsProfile ? "the DCS program profile" : "Global settings";
    /// <summary>The steps that turn it back to Auto.</summary>
    public string Fix => FromDcsProfile
        ? "NVIDIA Control Panel → Manage 3D settings → Program settings → DCS World: set Threaded optimization to Use global setting (Auto)"
        : "NVIDIA Control Panel → Manage 3D settings → Global settings: set Threaded optimization to Auto";
}

/// <summary>NVIDIA Control Panel's "Antialiasing - MFAA" (sample interleaving) as DCS gets it. On, the driver reports no
/// D3D11 command lists to DCS (found by a pilot, GitHub issue #1).</summary>
public sealed record MfaaSetting(bool On, bool FromDcsProfile)
{
    public string Where => FromDcsProfile ? "the DCS program profile" : "Global settings";
    public string Fix => FromDcsProfile
        ? "NVIDIA Control Panel → Manage 3D settings → Program settings → DCS World: set Antialiasing - MFAA to Off (or Use global setting)"
        : "NVIDIA Control Panel → Manage 3D settings → Global settings: set Antialiasing - MFAA to Off";
}

/// <summary>The DLSS Super Resolution preset the NVIDIA driver profile forces on DCS (NVIDIA App → DLSS Override - Model
/// presets, setting NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION 0x10E41DF3), read only.</summary>
/// <param name="Value">The setting's value: 1 to 26 = preset A to Z (13 = M), 0x00FFFFFF = the latest preset; 0 (off) and
/// 0x00FFFFFE (default) force nothing.</param>
/// <param name="FromDcsProfile">From the DCS program profile (otherwise from the base profile).</param>
/// <param name="LatestDll">NGX_DLSS_SR_OVERRIDE (0x10E41E01, "use the latest DLSS"): on, off, or not set (null).</param>
public sealed record DlssPresetSetting(uint Value, bool FromDcsProfile, bool? LatestDll = null)
{
    public const uint Off = 0, Default = 0x00FFFFFE, Latest = 0x00FFFFFF;
    /// <summary>It forces a preset: the application's own hint is ignored.</summary>
    public bool Forced => Value != Off && Value != Default;
    /// <summary>"M", "K", "latest", or the raw value.</summary>
    public string Name => Value is >= 1 and <= 26 ? ((char)('A' + Value - 1)).ToString() : Value == Latest ? "latest" : "0x" + Value.ToString("X");
}

/// <summary>
/// Reads (never writes) NVIDIA driver settings through NVAPI's driver settings (DRS) interface in nvapi64.dll, which
/// every NVIDIA driver installs. MFAA On makes the driver report no D3D11 command lists to DCS, so the engine
/// optimizations' multi-threaded shadows and G-buffer cannot run; the app says so before the flight. "Threaded
/// optimization" is read for the diagnostic package only: Off did not remove the command lists in a live test (RTX 5090,
/// driver 32.0.16.2114, the module logged DriverCommandLists=1). The DLSS-SR preset the NVIDIA App forces on DCS is read for a Checks note (the Periphery DLSS preset).
/// Without an NVIDIA driver, or when NVAPI answers anything unexpected, the result is null.
/// </summary>
public static class NvidiaSettings
{
    /// <summary>OGL_THREAD_CONTROL_ID: the Control Panel's "Threaded optimization" (it applies to Direct3D too).</summary>
    private const uint ThreadControlId = 0x20C1221E;
    /// <summary>MFAA_ENABLE_ID: the Control Panel's "Antialiasing - MFAA" (Profile Inspector: Enable sample interleaving).</summary>
    private const uint MfaaId = 0x0098C1AC;
    /// <summary>NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION_ID: the DLSS-SR preset the NVIDIA App forces (DLSS Override -
    /// Model presets).</summary>
    private const uint DlssSrPresetId = 0x10E41DF3;
    /// <summary>NGX_DLSS_SR_OVERRIDE_ID: the NVIDIA App's "use the latest DLSS" switch.</summary>
    private const uint DlssSrOverrideId = 0x10E41E01;
    private const int SettingNotFound = -160;

    /// <summary>Everything one read of the driver profiles gives.</summary>
    public sealed record DriverSettings(ThreadedOptimizationSetting? Threaded, MfaaSetting? Mfaa, DlssPresetSetting? DlssPreset);

    // Read at most every 20 s while DCS is closed: the checks run often, and the pilot may change it in the Control Panel
    // meanwhile. While DCS runs the driver is not asked again: a read loads nvapi64.dll and the whole profile database,
    // which the checks did ~4 s after DCS started, while DCS creates its device. The value read before the launch (Launch
    // DCS reads it, Prefetch) stays until DCS exits; what the warnings say ("then start DCS again") is for the next launch
    // anyway. Without one (the app opened during a flight) the driver is read once DCS has run for MinDcsAge.
    /// <summary>A DCS younger than this is still starting: the driver's profiles are not read then.</summary>
    public static readonly TimeSpan MinDcsAge = TimeSpan.FromSeconds(60);
    private static readonly DriverSettings None = new(null, null, null);
    private static readonly ReadCache Cache = new();
    private static DriverSettings CachedRead() => Cache.Get(DateTime.UtcNow, DcsAge, Read);

    /// <summary>When the driver is read (see above). Instance state so the rule is tested without a driver.</summary>
    internal sealed class ReadCache
    {
        private (DateTime At, DriverSettings Value)? _last;
        private readonly Lock _lock = new();
        /// <summary>How many times <c>read</c> ran.</summary>
        public int Reads { get; private set; }
        public DriverSettings Get(DateTime utcNow, Func<TimeSpan?> dcsAge, Func<DriverSettings> read)
        {
            lock (_lock)
            {
                if (_last is { } last && utcNow - last.At < TimeSpan.FromSeconds(20)) return last.Value;
                switch (dcsAge())
                {
                    case not null when _last is { } kept: return kept.Value;
                    case { } age when age < MinDcsAge: return None;
                }
                Reads++;
                var value = read(); _last = (utcNow, value); return value;
            }
        }
    }
    /// <summary>How long the youngest running DCS has run; null when none runs. Replaceable for tests.</summary>
    public static Func<TimeSpan?> DcsAge { get; set; } = YoungestDcsAge;
    private static TimeSpan? YoungestDcsAge()
    {
        TimeSpan? youngest = null;
        foreach (var dcs in DcsProcess.Running())
        {
            // A DCS whose start time cannot be read counts as just started (the read waits).
            var age = TimeSpan.Zero;
            try { using var process = System.Diagnostics.Process.GetProcessById(dcs.Pid); age = DateTime.Now - process.StartTime; }
            catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception or NotSupportedException) { }
            if (youngest is null || age < youngest) youngest = age;
        }
        return youngest;
    }
    /// <summary>Before DCS starts (Launch DCS): reads the driver's profiles now unless a read is under 20 s old, so the
    /// checks while DCS runs answer from it and never ask the driver during DCS's start.</summary>
    public static void Prefetch() => _ = MfaaForDcs();
    /// <summary>Replaceable so tests and the offline verification never depend on the build machine's driver.</summary>
    public static Func<ThreadedOptimizationSetting?> ThreadedOptimizationForDcs { get; set; } = () => CachedRead().Threaded;
    /// <summary>Replaceable like <see cref="ThreadedOptimizationForDcs"/>.</summary>
    public static Func<MfaaSetting?> MfaaForDcs { get; set; } = () => CachedRead().Mfaa;
    /// <summary>The DLSS-SR preset forced on DCS, or null when the driver says nothing (no NVIDIA driver, nothing set).
    /// Replaceable like <see cref="ThreadedOptimizationForDcs"/>.</summary>
    public static Func<DlssPresetSetting?> DlssPresetForDcs { get; set; } = () => CachedRead().DlssPreset;

    /// <summary>Read again (after the pilot changed it in the Control Panel); the next call reads the driver.</summary>
    public static DriverSettings Fresh() => Read();

    private static DriverSettings Read()
    {
        var none = None;
        if (!OperatingSystem.IsWindows() || !Environment.Is64BitProcess) return none;
        IntPtr library = IntPtr.Zero, session = IntPtr.Zero;
        try
        {
            if (!NativeLibrary.TryLoad("nvapi64.dll", out library) || !NativeLibrary.TryGetExport(library, "nvapi_QueryInterface", out var query)) return none;
            var queryInterface = Marshal.GetDelegateForFunctionPointer<QueryInterface>(query);
            T? Function<T>(uint id) where T : Delegate => queryInterface(id) is var p && p != IntPtr.Zero ? Marshal.GetDelegateForFunctionPointer<T>(p) : null;
            var initialize = Function<Initialize>(0x0150E828);
            var createSession = Function<CreateSession>(0x0694D52E);
            var loadSettings = Function<LoadSettings>(0x375DBD6B);
            var baseProfile = Function<GetBaseProfile>(0xDA8466A0);
            var findApplication = Function<FindApplicationByName>(0xEEE566B2);
            var getSetting = Function<GetSetting>(0x73BF8338);
            var destroySession = Function<DestroySession>(0xDAD9CFF8);
            if (initialize is null || createSession is null || loadSettings is null || baseProfile is null || findApplication is null || getSetting is null || destroySession is null) return none;
            if (initialize() != 0 || createSession(out session) != 0 || loadSettings(session) != 0) return none;
            try
            {
                // DCS's own profile first (NVIDIA ships one for DCS World), then Global settings, then the default (Auto).
                var application = new byte[ApplicationV3Size];
                BitConverter.GetBytes(ApplicationV3Size | (3u << 16)).CopyTo(application, 0);
                var name = new char[2048]; "dcs.exe".CopyTo(0, name, 0, 7);  // NvAPI_UnicodeString: a full 2048-character buffer
                var hasDcs = findApplication(session, name, out var dcsProfile, application) == 0;
                var hasGlobal = baseProfile(session, out var global) == 0;
                (uint Value, bool FromDcs)? Effective(uint id) =>
                    hasDcs && Value(getSetting, session, dcsProfile, id) is { } own ? (own, true)
                    : hasGlobal && Value(getSetting, session, global, id) is { } shared ? (shared, false) : null;
                ThreadedOptimizationSetting? threaded = !hasDcs && !hasGlobal ? null
                    : Effective(ThreadControlId) is { } t ? new(t.Value switch { 0 => ThreadedOptimization.Auto, 1 => ThreadedOptimization.On, 2 => ThreadedOptimization.Off, _ => ThreadedOptimization.Unknown }, t.FromDcs)
                    : new(ThreadedOptimization.Auto, false);
                MfaaSetting? mfaa = !hasDcs && !hasGlobal ? null : Effective(MfaaId) is { } m ? new(m.Value != 0, m.FromDcs) : new(false, false);
                // The DLSS-SR preset as DLSS reads it: DCS's profile, else the base profile (null when neither sets it).
                DlssPresetSetting? preset = Effective(DlssSrPresetId) is { } d
                    ? new(d.Value, d.FromDcs, Effective(DlssSrOverrideId) is { } o ? o.Value != 0 : null) : null;
                return new(threaded, mfaa, preset);
            }
            finally { destroySession(session); }
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException or SEHException or MarshalDirectiveException) { return none; }
        finally { if (library != IntPtr.Zero) NativeLibrary.Free(library); }
    }

    /// <summary>The setting in one profile; null when that profile does not set it.</summary>
    private static uint? Value(GetSetting getSetting, IntPtr session, IntPtr profile, uint id)
    {
        var setting = new byte[SettingV1Size];
        BitConverter.GetBytes(SettingV1Size | (1u << 16)).CopyTo(setting, 0);
        var status = getSetting(session, profile, id, setting);
        if (status == SettingNotFound) return null;
        if (status != 0) return null;
        // NVDRS_SETTING_V1: version, settingName[2048] (wide), settingId, settingType, settingLocation,
        // isCurrentPredefined, isPredefinedValid, predefinedValue (4100 bytes), currentValue (4100 bytes).
        return BitConverter.ToUInt32(setting, CurrentValueOffset);
    }

    private const uint SettingV1Size = 12320;
    private const int CurrentValueOffset = 4 + 4096 + 5 * 4 + 4100;
    private const uint ApplicationV3Size = 4 + 4 + 4 * 4096 + 4;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate IntPtr QueryInterface(uint id);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int Initialize();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int CreateSession(out IntPtr session);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int DestroySession(IntPtr session);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int LoadSettings(IntPtr session);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int GetBaseProfile(IntPtr session, out IntPtr profile);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
    private delegate int FindApplicationByName(IntPtr session, [In] char[] appName, out IntPtr profile, [In, Out] byte[] application);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] private delegate int GetSetting(IntPtr session, IntPtr profile, uint settingId, [In, Out] byte[] setting);
}
