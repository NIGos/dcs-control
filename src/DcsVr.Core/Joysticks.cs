using System.Runtime.InteropServices;

namespace DcsVr.Core;

/// <summary>The joysticks and HOTAS devices Windows lists through winmm (GitHub #71), as OFXR reads them in flight (fork
/// patch 0227: joyGetDevCapsW for the ids, joyGetPosEx for the buttons). The key capture field reads them while it
/// waits for a button.</summary>
public static class Joysticks
{
    /// <summary>One device: its USB vendor and product ids (JOYCAPS wMid, wPid) and the buttons held now (bit 0 is
    /// button 1; winmm reports 32).</summary>
    public readonly record struct State(int VendorId, int ProductId, uint Buttons, int Id = -1);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct JoyCaps
    {
        public ushort Mid, Pid;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
        public uint Xmin, Xmax, Ymin, Ymax, Zmin, Zmax, NumButtons, PeriodMin, PeriodMax, Rmin, Rmax, Umin, Umax, Vmin, Vmax, Caps, MaxAxes, NumAxes, MaxButtons;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string RegKey;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string OemVxd;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct JoyInfoEx
    {
        public uint Size, Flags, X, Y, Z, R, U, V, Buttons, ButtonNumber, Pov, Reserved1, Reserved2;
    }

    private const uint ReturnButtons = 0x80;
    [DllImport("winmm.dll")] private static extern uint joyGetNumDevs();
    [DllImport("winmm.dll", CharSet = CharSet.Unicode, EntryPoint = "joyGetDevCapsW")] private static extern uint joyGetDevCaps(nint id, ref JoyCaps caps, uint size);
    [DllImport("winmm.dll")] private static extern uint joyGetPosEx(uint id, ref JoyInfoEx info);

    /// <summary>The devices connected now, with their buttons. Empty when winmm has none or cannot be asked.</summary>
    public static IReadOnlyList<State> Read()
    {
        var result = new List<State>();
        try
        {
            var count = Math.Min(joyGetNumDevs(), 16u);
            for (uint id = 0; id < count; id++)
            {
                var info = new JoyInfoEx { Size = (uint)Marshal.SizeOf<JoyInfoEx>(), Flags = ReturnButtons };
                if (joyGetPosEx(id, ref info) != 0) continue;
                var caps = new JoyCaps();
                if (joyGetDevCaps((nint)id, ref caps, (uint)Marshal.SizeOf<JoyCaps>()) != 0) continue;
                result.Add(new(caps.Mid, caps.Pid, info.Buttons, (int)id));
            }
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or MarshalDirectiveException) { }
        return result;
    }
}
