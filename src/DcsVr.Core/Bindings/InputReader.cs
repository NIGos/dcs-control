using System.ComponentModel;
using System.Runtime.InteropServices;

namespace DcsVr.Core.Bindings;

/// <summary>Reads the keyboard and the game controllers whatever window is in front, without a hook and without taking
/// them from DCS: Raw Input on a hidden window and DirectInput every 15 ms, both on a thread of its own. The events are
/// raised on that thread.</summary>
public sealed class InputReader : IDisposable
{
    private const uint InputMessage = 0x00FF, DeviceChange = 0x0219, SessionChange = 0x02B1, AllInput = 0x04FF, InputAvailable = 4;
    private const int PollMilliseconds = 15, DeviceSettleMilliseconds = 1500;

    private readonly KeyboardTracker _keyboard = new();
    private readonly ManualResetEvent _stop = new(false);
    private readonly TaskCompletionSource _started = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly bool _keyboardAsDevice;
    private readonly WindowProcedure _procedure;
    private Thread? _thread;
    private DirectInputDevices? _controllers;
    private long _refreshAt = -1;

    public InputReader() : this(false) { }
    internal InputReader(bool keyboardAsDevice) { _keyboardAsDevice = keyboardAsDevice; _procedure = OnMessage; }

    /// <summary>A key, button or hat direction went down or up.</summary>
    public event Action<InputChange>? Changed;
    /// <summary>The controllers were listed again: at the start and after one is connected or removed.</summary>
    public event Action<IReadOnlyList<InputDevice>>? DevicesListed;

    /// <summary>Why the controllers cannot be read, or null.</summary>
    public string? ControllerProblem { get; private set; }
    public bool KeyHeld(int key) => _keyboard.Held(key);

    /// <summary>The combinations a change completes. Only for a handler of <see cref="Changed"/>.</summary>
    public IReadOnlyList<KeyBinding> Completed(IEnumerable<KeyBinding> bindings, InputChange change) =>
        BindingMatcher.Completed(bindings, change, _keyboard.Held, _controllers?.Held() ?? [], _controllers?.Devices ?? []);

    /// <exception cref="Win32Exception">The keyboard cannot be read.</exception>
    public void Start()
    {
        _thread = new Thread(Run) { IsBackground = true, Name = "Bindings input" };
        _thread.Start();
        _started.Task.GetAwaiter().GetResult();
    }

    public void Dispose()
    {
        _stop.Set();
        if (_thread is { } thread && thread != Thread.CurrentThread) thread.Join();
    }

    private void Run()
    {
        nint window = 0; var className = "DcsControl.Bindings." + Guid.NewGuid().ToString("N"); var module = GetModuleHandle(null);
        try
        {
            var windowClass = new WindowClass { Size = (uint)Marshal.SizeOf<WindowClass>(), Procedure = Marshal.GetFunctionPointerForDelegate(_procedure), Module = module, ClassName = className };
            if (RegisterClassEx(ref windowClass) == 0) throw new Win32Exception();
            // An ordinary window that is never shown: a message-only one is not told about connected devices, and
            // DirectInput wants a top-level window.
            window = CreateWindowEx(0, className, "", 0, 0, 0, 0, 0, 0, 0, module, 0);
            if (window == 0) throw new Win32Exception();
            var keyboard = new RawInputDevice { UsagePage = 1, Usage = 6, Flags = 0x100 /* RIDEV_INPUTSINK */, Window = window };
            if (!RegisterRawInputDevices([keyboard], 1, (uint)Marshal.SizeOf<RawInputDevice>())) throw new Win32Exception();
            WTSRegisterSessionNotification(window, 0);
            try
            {
                _controllers = new DirectInputDevices(window);
                if (_keyboardAsDevice) _controllers.OpenKeyboardForTest(); else _controllers.Refresh();
            }
            catch (Exception e) when (e is COMException or DllNotFoundException or EntryPointNotFoundException or InvalidCastException) { ControllerProblem = e.Message; }
            _started.SetResult();
            DevicesListed?.Invoke(_controllers?.Devices ?? []);
            Loop();
        }
        catch (Exception e) when (!_started.Task.IsCompleted) { _started.SetException(e); }
        finally
        {
            _controllers?.Dispose();
            if (window != 0) { WTSUnRegisterSessionNotification(window); DestroyWindow(window); }
            UnregisterClass(className, module);
        }
    }

    private void Loop()
    {
        nint[] stop = [_stop.SafeWaitHandle.DangerousGetHandle()];
        var nextPoll = Environment.TickCount64;
        while (true)
        {
            var wait = (uint)Math.Clamp(nextPoll - Environment.TickCount64, 0, PollMilliseconds);
            if (MsgWaitForMultipleObjectsEx(1, stop, wait, AllInput, InputAvailable) == 0) return;
            while (PeekMessage(out var message, 0, 0, 0, 1)) DispatchMessage(ref message);
            var now = Environment.TickCount64;
            if (now < nextPoll) continue;
            nextPoll = now + PollMilliseconds;
            if (_controllers is null) continue;
            if (_refreshAt >= 0 && now >= _refreshAt)
            {
                _refreshAt = -1;
                if (!_keyboardAsDevice) { _controllers.Refresh(); DevicesListed?.Invoke(_controllers.Devices); }
            }
            foreach (var change in _controllers.Poll()) Changed?.Invoke(change);
        }
    }

    private nint OnMessage(nint window, uint message, nint wParam, nint lParam)
    {
        switch (message)
        {
            case InputMessage:
                OnRawInput(lParam);
                break; // DefWindowProc frees it
            case DeviceChange:
                _refreshAt = Environment.TickCount64 + DeviceSettleMilliseconds; // connecting one device sends many of these
                break;
            case SessionChange when wParam is 7 or 8: // locked, unlocked
                _keyboard.Clear();
                break;
        }
        return DefWindowProc(window, message, wParam, lParam);
    }

    private void OnRawInput(nint handle)
    {
        var size = (uint)Marshal.SizeOf<RawKeyboardInput>();
        if (GetRawInputData(handle, 0x10000003 /* RID_INPUT */, out var input, ref size, RawHeaderSize) == uint.MaxValue || input.Type != 1) return;
        // The reader's own presses come back here: without the mark they would look like the pilot's.
        if (input.ExtraInformation == BridgeKeySender.Mark) return;
        if (_keyboard.Apply(input.VirtualKey, input.MakeCode, input.Flags) is { } change) Changed?.Invoke(change);
    }

    private static readonly uint RawHeaderSize = 8u + 2 * (uint)nint.Size;

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] private delegate nint WindowProcedure(nint window, uint message, nint wParam, nint lParam);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct WindowClass { public uint Size, Style; public nint Procedure; public int ClassExtra, WindowExtra; public nint Module, Icon, Cursor, Background; public string? MenuName; public string ClassName; public nint SmallIcon; }
    [StructLayout(LayoutKind.Sequential)] private struct RawInputDevice { public ushort UsagePage, Usage; public uint Flags; public nint Window; }
    /// <summary>RAWINPUTHEADER and RAWKEYBOARD, with the room of the larger RAWMOUSE.</summary>
    [StructLayout(LayoutKind.Sequential)]
    private struct RawKeyboardInput
    {
        public uint Type, Size; public nint Device, WParam;
        public ushort MakeCode, Flags, Reserved, VirtualKey; public uint Message, ExtraInformation;
        public ulong Spare;
    }
    [StructLayout(LayoutKind.Sequential)] private struct Message { public nint Window; public uint Id; public nint WParam, LParam; public uint Time; public int X, Y; }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetModuleHandleW")] private static extern nint GetModuleHandle(string? name);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "RegisterClassExW", SetLastError = true)] private static extern ushort RegisterClassEx(ref WindowClass windowClass);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "UnregisterClassW")] private static extern bool UnregisterClass(string name, nint module);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "CreateWindowExW", SetLastError = true)] private static extern nint CreateWindowEx(uint exStyle, string className, string name, uint style, int x, int y, int width, int height, nint parent, nint menu, nint module, nint parameter);
    [DllImport("user32.dll")] private static extern bool DestroyWindow(nint window);
    [DllImport("user32.dll", EntryPoint = "DefWindowProcW")] private static extern nint DefWindowProc(nint window, uint message, nint wParam, nint lParam);
    [DllImport("user32.dll", EntryPoint = "PeekMessageW")] private static extern bool PeekMessage(out Message message, nint window, uint first, uint last, uint remove);
    [DllImport("user32.dll", EntryPoint = "DispatchMessageW")] private static extern nint DispatchMessage(ref Message message);
    [DllImport("user32.dll")] private static extern uint MsgWaitForMultipleObjectsEx(uint count, nint[] handles, uint milliseconds, uint wake, uint flags);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool RegisterRawInputDevices(RawInputDevice[] devices, uint count, uint size);
    [DllImport("user32.dll")] private static extern uint GetRawInputData(nint handle, uint command, out RawKeyboardInput data, ref uint size, uint headerSize);
    [DllImport("wtsapi32.dll")] private static extern bool WTSRegisterSessionNotification(nint window, uint flags);
    [DllImport("wtsapi32.dll")] private static extern bool WTSUnRegisterSessionNotification(nint window);
}
