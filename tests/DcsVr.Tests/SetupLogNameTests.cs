using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The setup's log in the diagnostic package: the setup writes UTF-8, the Windows PowerShell it starts the
/// console's code page.</summary>
static class SetupLogNameTests
{
    public static void Register() => Test("The diagnostic package removes an accented user name from the setup's log in both of its encodings", () =>
    {
        // Each name, and its bytes as Windows PowerShell writes them with code page 437 (best fit: "Joao", "Lukasz").
        var names = new (string Name, byte[] Oem)[]
        {
            ("Nicol\u00F2", [.. "Nicol"u8, 0x95]), ("Jos\u00E9", [.. "Jos"u8, 0x82]), ("Bj\u00F6rn", [.. "Bj"u8, 0x94, .. "rn"u8]),
            ("Jo\u00E3o", [.. "Joao"u8]), ("\u0141ukasz", [.. "Lukasz"u8]),
        };
        foreach (var (name, oem) in names)
        {
            var log = Path.Combine(root, "setup-log", name + ".log"); Directory.CreateDirectory(Path.GetDirectoryName(log)!);
            byte[] prefix = [.. @"Installed DCS Control in C:\Users\"u8], rest = [.. "\\AppData\\Local\\Programs\\DcsControl.\r\n"u8];
            File.WriteAllBytes(log, [.. prefix, .. Encoding.UTF8.GetBytes(name), .. rest, .. prefix, .. oem, .. rest, .. @"Profile C:\Users\"u8, .. oem, .. "\r\nend\r\n"u8]);
            const string line = "Installed DCS Control in C:\\Users\\<user>\\AppData\\Local\\Programs\\DcsControl.\r\n";
            var text = Diagnostics.Redactor(name, @"C:\Users\" + name, "RIG-01")(Diagnostics.HeadAndTail(log, 1 << 16, 1 << 16));
            Require(text == line + line + "Profile C:\\Users\\<user>\r\nend\r\n", name + ": " + text);
        }
        const string others = @"C:\Users\Public\Documents | C:\Users\Josephine\x";
        Require(Diagnostics.Redactor("Jos\u00E9", "C:\\Users\\Jos\u00E9", "RIG-01")(others) == others, "other folders stay");
        Require(Diagnostics.Redactor("\u0418\u0432\u0430\u043D", "C:\\Users\\\u0418\u0432\u0430\u043D", "RIG-01")(others) == others, "a name without a plain letter matches no other folder");
    });
}
