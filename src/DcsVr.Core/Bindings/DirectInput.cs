using System.Runtime.InteropServices;

namespace DcsVr.Core.Bindings;

/// <summary>The game controllers through DirectInput 8, in background and not exclusive: DCS keeps them. winmm
/// (<see cref="Joysticks"/>) stops at 32 buttons, has no more than one hat and cannot tell two equal sticks apart. Only
/// one thread uses an instance.</summary>
internal sealed class DirectInputDevices : IDisposable
{
    private const uint GameControllers = 4, AttachedOnly = 1, Background = 8, NonExclusive = 2;
    private static readonly Guid SystemKeyboard = new("6F1D2B61-D5A0-11CF-BFC7-444553540000");

    private readonly nint _window;
    private readonly IDirectInput8 _input;
    private readonly List<Open> _open = [];
    private readonly byte[] _state = new byte[DeviceTracker.StateBytes];

    private sealed class Open(IDirectInputDevice8 device, InputDevice description)
    {
        public IDirectInputDevice8 Device { get; } = device;
        public DeviceTracker Tracker { get; } = new(description);
        public int Failures { get; set; }
    }

    /// <exception cref="COMException">DirectInput could not start.</exception>
    public DirectInputDevices(nint window)
    {
        _window = window;
        Marshal.ThrowExceptionForHR(DirectInput8Create(GetModuleHandle(null), 0x0800, typeof(IDirectInput8).GUID, out _input, 0));
    }

    public IReadOnlyList<InputDevice> Devices => [.. _open.Select(o => o.Tracker.Device)];
    public IReadOnlyList<BindingInput> Held() => [.. _open.SelectMany(o => o.Tracker.Held())];

    /// <summary>Closes every device and opens those connected now.</summary>
    public void Refresh()
    {
        Close();
        var found = new List<(Guid Instance, string Name)>();
        EnumDevicesCallback collect = (ref DeviceInstance instance, nint _) => { found.Add((instance.Instance, instance.ProductName)); return 1; };
        var result = _input.EnumDevices(GameControllers, Marshal.GetFunctionPointerForDelegate(collect), 0, AttachedOnly);
        GC.KeepAlive(collect);
        if (result < 0) return;
        foreach (var (instance, name) in found) Add(instance, name);
    }

    /// <summary>The keyboard read as if it were a controller, whose buttons are its keys: the self-test runs the code of a
    /// controller on a PC without one.</summary>
    public bool OpenKeyboardForTest() => Add(SystemKeyboard, "Keyboard");

    private bool Add(Guid instance, string name)
    {
        if (_input.CreateDevice(instance, out var device, 0) < 0) return false;
        var capabilities = new Capabilities { Size = (uint)Marshal.SizeOf<Capabilities>() };
        if (SetFormat(device) < 0 || device.SetCooperativeLevel(_window, Background | NonExclusive) < 0 || device.GetCapabilities(ref capabilities) < 0)
        { Marshal.FinalReleaseComObject(device); return false; }
        _open.Add(new(device, new(instance.ToString("B").ToUpperInvariant(), name.TrimEnd('\0', ' '),
            (int)Math.Min(capabilities.Buttons, DeviceTracker.MaxButtons), (int)Math.Min(capabilities.Hats, DeviceTracker.MaxHats))));
        return true;
    }

    /// <summary>What went down or up since the last call.</summary>
    public IReadOnlyList<InputChange> Poll()
    {
        List<InputChange>? changes = null;
        foreach (var open in _open)
        {
            open.Device.Poll();
            if (open.Device.GetDeviceState((uint)_state.Length, _state) < 0)
            {
                // Unplugged, or not acquired yet: asked again, but only every half a second while it keeps failing.
                open.Tracker.Lost();
                if (open.Failures++ % 32 == 0) open.Device.Acquire();
                continue;
            }
            open.Failures = 0;
            var some = open.Tracker.Update(_state);
            if (some.Count > 0) (changes ??= []).AddRange(some);
        }
        return changes is null ? [] : changes;
    }

    private void Close()
    {
        foreach (var open in _open) { open.Device.Unacquire(); Marshal.FinalReleaseComObject(open.Device); }
        _open.Clear();
    }

    public void Dispose() { Close(); Marshal.FinalReleaseComObject(_input); }

    /// <summary>The state as <see cref="DeviceTracker"/> reads it: the hats, then the buttons. The axes are left out, so
    /// a noisy one costs nothing. Every object is optional, as in DirectInput's own c_dfDIJoystick2.</summary>
    private static int SetFormat(IDirectInputDevice8 device)
    {
        const uint optional = 0x80000000, anyInstance = 0x00FFFF00, hat = 0x10, button = 0x0C, absoluteAxes = 1;
        var size = Marshal.SizeOf<ObjectFormat>();
        const int count = DeviceTracker.MaxHats + DeviceTracker.MaxButtons;
        var objects = Marshal.AllocHGlobal(size * count); var hatGuid = Marshal.AllocHGlobal(16);
        try
        {
            Marshal.StructureToPtr(new Guid("A36D02F2-C9F3-11CF-BFC7-444553540000"), hatGuid, false);
            for (var i = 0; i < count; i++)
            {
                var isHat = i < DeviceTracker.MaxHats;
                Marshal.StructureToPtr(new ObjectFormat
                {
                    Guid = isHat ? hatGuid : 0,
                    Offset = (uint)(isHat ? i * 4 : DeviceTracker.MaxHats * 4 + i - DeviceTracker.MaxHats),
                    Type = optional | anyInstance | (isHat ? hat : button)
                }, objects + i * size, false);
            }
            var format = new DataFormat
            {
                Size = (uint)Marshal.SizeOf<DataFormat>(), ObjectSize = (uint)size, Flags = absoluteAxes,
                DataSize = DeviceTracker.StateBytes, Count = count, Objects = objects
            };
            return device.SetDataFormat(ref format);
        }
        finally { Marshal.FreeHGlobal(objects); Marshal.FreeHGlobal(hatGuid); }
    }

    [DllImport("dinput8.dll", ExactSpelling = true)] private static extern int DirectInput8Create(nint module, uint version, in Guid iid, [MarshalAs(UnmanagedType.Interface)] out IDirectInput8 input, nint outer);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetModuleHandleW")] private static extern nint GetModuleHandle(string? name);

    [StructLayout(LayoutKind.Sequential)] private struct ObjectFormat { public nint Guid; public uint Offset, Type, Flags; }
    [StructLayout(LayoutKind.Sequential)] private struct DataFormat { public uint Size, ObjectSize, Flags, DataSize, Count; public nint Objects; }
    [StructLayout(LayoutKind.Sequential)] private struct Capabilities { public uint Size, Flags, DeviceType, Axes, Buttons, Hats, SamplePeriod, MinTimeResolution, Firmware, Hardware, Driver; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct DeviceInstance
    {
        public uint Size; public Guid Instance, Product; public uint DeviceType;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string InstanceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string ProductName;
        public Guid ForceFeedbackDriver; public ushort UsagePage, Usage;
    }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] private delegate int EnumDevicesCallback([In] ref DeviceInstance instance, nint context);

    // IDirectInput8W and IDirectInputDevice8W, up to the last method used here: the order is the vtable's.
    [ComImport, Guid("BF798031-483A-4DA2-AA99-5D64ED369700"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IDirectInput8
    {
        [PreserveSig] int CreateDevice(in Guid instance, [MarshalAs(UnmanagedType.Interface)] out IDirectInputDevice8 device, nint outer);
        [PreserveSig] int EnumDevices(uint deviceClass, nint callback, nint context, uint flags);
    }

    [ComImport, Guid("54D41081-DC15-4833-A41B-748F73A38179"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IDirectInputDevice8
    {
        [PreserveSig] int GetCapabilities(ref Capabilities capabilities);
        [PreserveSig] int EnumObjects(nint callback, nint context, uint flags);
        [PreserveSig] int GetProperty(nint property, nint header);
        [PreserveSig] int SetProperty(nint property, nint header);
        [PreserveSig] int Acquire();
        [PreserveSig] int Unacquire();
        [PreserveSig] int GetDeviceState(uint size, [Out, MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 0)] byte[] state);
        [PreserveSig] int GetDeviceData(uint size, nint data, ref uint count, uint flags);
        [PreserveSig] int SetDataFormat(ref DataFormat format);
        [PreserveSig] int SetEventNotification(nint handle);
        [PreserveSig] int SetCooperativeLevel(nint window, uint flags);
        [PreserveSig] int GetObjectInfo(nint instance, uint id, uint how);
        [PreserveSig] int GetDeviceInfo(nint instance);
        [PreserveSig] int RunControlPanel(nint owner, uint flags);
        [PreserveSig] int Initialize(nint module, uint version, in Guid instance);
        [PreserveSig] int CreateEffect(in Guid effect, nint parameters, nint result, nint outer);
        [PreserveSig] int EnumEffects(nint callback, nint context, uint type);
        [PreserveSig] int GetEffectInfo(nint info, in Guid effect);
        [PreserveSig] int GetForceFeedbackState(nint state);
        [PreserveSig] int SendForceFeedbackCommand(uint flags);
        [PreserveSig] int EnumCreatedEffectObjects(nint callback, nint context, uint flags);
        [PreserveSig] int Escape(nint escape);
        [PreserveSig] int Poll();
    }
}
