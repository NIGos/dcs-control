using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

/// <summary>Runs a program in a job object that limits its memory (committed bytes) from its first instruction, hidden.
/// The limit also holds for what it starts, and everything in the job ends with it.</summary>
internal static class LimitedProcess
{
    public static int Run(string program, string[] arguments, Dictionary<string, string> environment, long memoryBytes, TimeSpan timeout)
    {
        var job = CreateJobObjectW(IntPtr.Zero, null);
        if (job == IntPtr.Zero) throw new Win32Exception();
        try
        {
            // JOBOBJECT_EXTENDED_LIMIT_INFORMATION (x64, 144 bytes): LimitFlags at 16, ProcessMemoryLimit at 112.
            var limits = new byte[144];
            BitConverter.TryWriteBytes(limits.AsSpan(16), 0x100 | 0x400 | 0x2000); // process memory, no crash dialog, the job's processes end with it
            BitConverter.TryWriteBytes(limits.AsSpan(112), memoryBytes);
            if (!SetInformationJobObject(job, 9, limits, limits.Length)) throw new Win32Exception();
            var all = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (System.Collections.DictionaryEntry pair in Environment.GetEnvironmentVariables()) all[(string)pair.Key] = (string)(pair.Value ?? "");
            foreach (var (name, value) in environment) all[name] = value;
            var block = string.Concat(all.Select(p => p.Key + "=" + p.Value + "\0")) + "\0";
            var command = new StringBuilder("\"" + program + "\"");
            foreach (var argument in arguments) command.Append(" \"").Append(argument).Append('"');
            var startup = new byte[104]; BitConverter.TryWriteBytes(startup, 104); // STARTUPINFOW
            // Suspended (4) until it is in the job; CREATE_UNICODE_ENVIRONMENT (0x400), no window (0x08000000).
            if (!CreateProcessW(program, command, IntPtr.Zero, IntPtr.Zero, false, 0x4 | 0x400 | 0x08000000, Encoding.Unicode.GetBytes(block), null, startup, out var started)) throw new Win32Exception();
            try
            {
                if (!AssignProcessToJobObject(job, started.Process)) { var error = new Win32Exception(); TerminateProcess(started.Process, 1); throw error; }
                ResumeThread(started.Thread);
                if (WaitForSingleObject(started.Process, (uint)timeout.TotalMilliseconds) != 0) throw new TimeoutException(program + " timed out");
                return GetExitCodeProcess(started.Process, out var code) ? code : throw new Win32Exception();
            }
            finally { CloseHandle(started.Thread); CloseHandle(started.Process); }
        }
        finally { CloseHandle(job); }
    }

    [StructLayout(LayoutKind.Sequential)] private struct ProcessInformation { public IntPtr Process, Thread; public int ProcessId, ThreadId; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern IntPtr CreateJobObjectW(IntPtr security, string? name);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool SetInformationJobObject(IntPtr job, int infoClass, byte[] info, int length);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern bool CreateProcessW(string program, StringBuilder command, IntPtr processSecurity, IntPtr threadSecurity, bool inherit, int flags, byte[] environment, string? folder, byte[] startup, out ProcessInformation started);
    [DllImport("kernel32.dll")] private static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] private static extern bool TerminateProcess(IntPtr process, uint code);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
}