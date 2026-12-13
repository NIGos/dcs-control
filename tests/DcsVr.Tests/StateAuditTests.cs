using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>State and update code from the 2026-12-13 review: a damaged settings.json set aside, profile copies of going
/// back written through, options.lua's separator after a string entry, INI section headers with a comment and bytes that
/// are not UTF-8, the leftovers of DLSS 5 checks and SOFA imports, DCS builds in other digits, and a case-only preset
/// rename that was cut short.</summary>
static class StateAuditTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string workspace)
    {
        string Fresh(string name) { var path = Path.Combine(root, "state-audit", name); if (Directory.Exists(path)) Directory.Delete(path, true); return Directory.CreateDirectory(path).FullName; }

        test("settings.json that is not JSON is kept as settings.json.damaged-<time>; changes go on from the defaults", () =>
        {
            var state = Fresh("settings-damaged"); var logged = new List<string>();
            var store = new AppSettingsStore(state, logged.Add);
            File.WriteAllText(store.Path, "{ damaged");
            require(store.TryUpdate(s => s with { Notices = false }), "a change is saved");
            var kept = Directory.GetFiles(state, "settings.json.damaged-*");
            require(kept.Length == 1 && File.ReadAllText(kept[0]) == "{ damaged", "the damaged file is kept as it was");
            require(new AppSettingsStore(state).Read() is { Notices: false, CheckForUpdates: true }, "the new file holds the change over the defaults");
            require(logged.Count == 1 && logged[0].Contains(kept[0], StringComparison.Ordinal), "the log says where it went");
            Notices.Dismiss(new AppSettingsStore(state), "welcome-077");
            require(new AppSettingsStore(state).Load().DismissedNotices is ["welcome-077"], "dismissing a notice works again");
            // A second damaged file in the same second does not overwrite the first copy.
            File.WriteAllText(store.Path, "[1,");
            require(store.Load() == new AppSettings() && Directory.GetFiles(state, "settings.json.damaged-*").Length == 2, "a second copy beside the first");
            // A locked file is still left alone (not JSON is not the same as not readable now).
            AtomicFile.WriteText(store.Path, "{\"notices\":false}");
            using (new FileStream(store.Path, FileMode.Open, FileAccess.Read, FileShare.None))
                require(!store.TryUpdate(s => s with { Notices = true }) && Directory.GetFiles(state, "settings.json.damaged-*").Length == 2, "a locked file: nothing is saved, nothing set aside");
            require(store.Load() is { Notices: false }, "the locked file read again afterwards");
        });

        test("Going back: the copies of the draft and presets keep their bytes and times, read-only ones included", () =>
        {
            var state = Fresh("rollback-durable");
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7");
            var day = Path.Combine(state, "presets", "Day.json"); File.WriteAllText(day, "day-7");
            var night = Path.Combine(state, "presets", "Night.json"); File.WriteAllText(night, "night-7");
            var written = new DateTime(2026, 3, 1, 8, 30, 0, DateTimeKind.Utc);
            File.SetLastWriteTimeUtc(day, written); File.SetAttributes(night, FileAttributes.ReadOnly);
            var folder = Rollback.Snapshot(state, "0.7.6-preview", setAside: false, new DateTimeOffset(2026, 12, 13, 10, 0, 0, TimeSpan.Zero))!;
            require(File.ReadAllText(Path.Combine(folder, "draft.json")) == "draft-7" && File.ReadAllText(Path.Combine(folder, "presets", "Day.json")) == "day-7"
                && File.ReadAllText(Path.Combine(folder, "presets", "Night.json")) == "night-7", "the copy holds the same bytes");
            require(File.GetLastWriteTimeUtc(Path.Combine(folder, "presets", "Day.json")) == written, "the preset keeps the time it was last saved");
            require(!Directory.EnumerateFiles(folder, "*.tmp", SearchOption.AllDirectories).Any(), "no temporary file is left");
            // Taken again over the read-only copy: replaced, nothing refused.
            File.WriteAllText(day, "day-7b"); File.SetLastWriteTimeUtc(day, written.AddDays(1));
            folder = Rollback.Snapshot(state, "0.7.6-preview", setAside: false, new DateTimeOffset(2026, 12, 13, 11, 0, 0, TimeSpan.Zero))!;
            require(File.ReadAllText(Path.Combine(folder, "presets", "Day.json")) == "day-7b" && File.GetLastWriteTimeUtc(Path.Combine(folder, "presets", "Day.json")) == written.AddDays(1), "a later copy replaces it");
            File.SetAttributes(night, FileAttributes.Normal);
            foreach (var file in Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories)) File.SetAttributes(file, FileAttributes.Normal);
        });

        test("options.lua: a key added after a last entry whose string is \",\", \";\" or \"{\" gets its separator; such strings are values, not punctuation", () =>
        {
            foreach (var last in new[] { ",", ";", "{", "}" })
            {
                var text = "options = {\n\t[\"graphics\"] = {\n\t\t[\"label\"] = \"" + last + "\"\n\t},\n}\n";
                var patched = new LuaOptions(text).Set(["graphics", "added"], 1);
                var read = new LuaOptions(patched);
                require(read.Get("graphics", "label") == "\"" + last + "\"" && read.Get("graphics", "added") == "1", "last entry \"" + last + "\": " + patched);
            }
            // A real separator after the last entry: none is added twice.
            var withComma = new LuaOptions("options = {\n\t[\"graphics\"] = {\n\t\t[\"label\"] = \"x\",\n\t},\n}\n").Set(["graphics", "added"], true);
            require(!withComma.Contains(",,", StringComparison.Ordinal) && new LuaOptions(withComma).Get("graphics", "added") == "true", withComma);
            // Quoted punctuation in values and keys reads as a string.
            var quoted = new LuaOptions("options = { a = \"{\", [\"}\"] = \"=\", b = \"[\" }");
            require(quoted.Get("a") == "\"{\"" && quoted.Get("}") == "\"=\"" && quoted.Get("b") == "\"[\"", "quoted punctuation");
            var refused = false; try { _ = new LuaOptions("\"options\" = { }"); } catch (InvalidDataException) { refused = true; }
            require(refused, "a string named options is not the options table");
        });

        test("INI: a section header with a comment after it is one section for reading and for writing", () =>
        {
            var text = "[Model] ; the engine module\r\nShaderCacheDir=C:\\old\r\n\r\n[D3D]\r\nBillboardPack=16\r\n";
            var set = IniFile.SetValues(text, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["Model.ShaderCacheDir"] = "D:\\new", ["Model.Added"] = "1" });
            var values = IniFile.Parse(set.Replace("\r\n", "\n"));
            require(values["Model.ShaderCacheDir"] == "D:\\new" && values["Model.Added"] == "1" && values["D3D.BillboardPack"] == "16", set);
            require(set.Split("[Model]").Length == 2 && set.Contains("[Model] ; the engine module", StringComparison.Ordinal), "no second [Model]: " + set);
            require(set.IndexOf("Added=1", StringComparison.Ordinal) < set.IndexOf("[D3D]", StringComparison.Ordinal), "the new key goes in its section");
        });

        test("INI: a file that is not valid in its encoding is not rewritten (no U+FFFD over its bytes)", () =>
        {
            var latin = Encoding.Latin1.GetBytes("[Gaze]\nName=Jérôme\nScale=0.3\n");
            var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["Gaze.Scale"] = "0.4" };
            require(IniFile.DecodeExact(latin) is null && IniFile.Rewrite(latin, values) is null, "code-page bytes: nothing to write");
            require(IniFile.Decode(latin).Contains('\uFFFD'), "the lenient reading still reads it (for comparisons)");
            byte[] utf8 = [0xEF, 0xBB, 0xBF, .. Encoding.UTF8.GetBytes("[Gaze]\nName=Jérôme\nScale=0.3\n")];
            var rewritten = IniFile.Rewrite(utf8, values)!;
            require(rewritten is [0xEF, 0xBB, 0xBF, ..] && Encoding.UTF8.GetString(rewritten, 3, rewritten.Length - 3) == "[Gaze]\nName=Jérôme\nScale=0.4\n", "UTF-8 with its BOM");
            byte[] utf16 = [0xFF, 0xFE, .. Encoding.Unicode.GetBytes("[Gaze]\r\nScale=0.3\r\n")];
            var wide = IniFile.Rewrite(utf16, values)!;
            require(wide is [0xFF, 0xFE, ..] && Encoding.Unicode.GetString(wide, 2, wide.Length - 2) == "[Gaze]\r\nScale=0.4\r\n", "UTF-16 with its BOM");
            byte[] brokenWide = [0xFF, 0xFE, 0x00, 0xD8, 0x41, 0x00]; // a lone high surrogate
            require(IniFile.DecodeExact(brokenWide) is null, "UTF-16 with a lone surrogate");
        });

        test("DLSS 5 check: private copies left in %TEMP% are removed after a day, nothing else", () =>
        {
            var temp = Fresh("dlss-temp"); var now = DateTime.UtcNow;
            string Folder(string name, TimeSpan age)
            {
                var path = Directory.CreateDirectory(Path.Combine(temp, name)).FullName;
                File.WriteAllText(Path.Combine(path, "nvngx_dlssnr.dll"), "x");
                Directory.SetLastWriteTimeUtc(path, now - age); return path;
            }
            var old = Folder("dcsvr-" + Guid.NewGuid().ToString("N"), TimeSpan.FromDays(2));
            var current = Folder("dcsvr-" + Guid.NewGuid().ToString("N"), TimeSpan.FromHours(3));
            var other = Folder("dcsvr-notes", TimeSpan.FromDays(9));
            var upper = Folder("dcsvr-" + Guid.NewGuid().ToString("N").ToUpperInvariant(), TimeSpan.FromDays(9));
            require(NativeBinary.RemoveOldPrivateCopies(temp, now) == 1 && !Directory.Exists(old), "the old copy goes");
            require(Directory.Exists(current) && Directory.Exists(other) && Directory.Exists(upper), "a recent copy and other folders stay");
            require(NativeBinary.RemoveOldPrivateCopies(Path.Combine(temp, "missing"), now) == 0, "a missing folder: nothing, no error");
        });

        test("HRTF library: a SOFA import cut short leaves .import-*.tmp, removed after an hour", () =>
        {
            var state = Fresh("hrtf-stale"); var library = new HrtfLibrary(state);
            Directory.CreateDirectory(library.Folder);
            var old = Path.Combine(library.Folder, ".import-" + Guid.NewGuid().ToString("N") + ".tmp"); File.WriteAllText(old, "x");
            var running = Path.Combine(library.Folder, ".import-" + Guid.NewGuid().ToString("N") + ".tmp"); File.WriteAllText(running, "x");
            File.SetLastWriteTimeUtc(old, DateTime.UtcNow.AddHours(-2));
            require(library.List().Count == 0 && !File.Exists(old) && File.Exists(running), "the first List of a start sweeps the old one only");
            File.SetLastWriteTimeUtc(running, DateTime.UtcNow.AddHours(-2));
            require(library.RemoveStaleImports(DateTime.UtcNow) == 1 && !File.Exists(running), "and so does the next import");
        });

        test("Notices: a DCS build in other digits is not a DCS version (no FormatException)", () =>
        {
            require(Notices.DcsParts("\u0662.9.33") is null && Notices.DcsParts("\uFF12.9") is null && Notices.DcsParts("2.\u0669") is null, "non-ASCII digits refused");
            require(Notices.DcsParts("2.9.33.31054") is [2, 9, 33, 31054] && !Notices.InDcsRange(new("2.9", "2.9"), "\u0662.9"), "ASCII builds as before");
        });

        test("Presets: a case-only rename cut between its two moves shows the preset again", () =>
        {
            var state = Fresh("preset-renaming"); var store = new PresetStore(state);
            Directory.CreateDirectory(store.Root);
            File.WriteAllText(Path.Combine(store.Root, "Day.json.renaming"), "{\"name\":\"day\"}");
            File.WriteAllText(Path.Combine(store.Root, "Night.json"), "{\"name\":\"night\"}");
            File.WriteAllText(Path.Combine(store.Root, "Night.json.renaming"), "{\"name\":\"other\"}");
            require(store.List() is ["Day", "Night"], "the lone one is back: " + string.Join(", ", store.List()));
            require(File.ReadAllText(Path.Combine(store.Root, "Day.json")) == "{\"name\":\"day\"}" && !File.Exists(Path.Combine(store.Root, "Day.json.renaming")), "with its content");
            require(File.ReadAllText(Path.Combine(store.Root, "Night.json")) == "{\"name\":\"night\"}" && File.Exists(Path.Combine(store.Root, "Night.json.renaming")), "one beside a preset of that name is left alone");
            store.Rename("Day", "DAY");
            require(store.List() is ["DAY", "Night"] && !File.Exists(Path.Combine(store.Root, "DAY.json.renaming")), "a case-only rename still works");
        });
    }
}
