using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Where the OpenXR layers DCS loads are deployed (LayerLocation): DCS's loader opens only plain ASCII paths
/// (tests/native/loader_path_probe.cpp), so a Windows user folder with other letters gets an ASCII folder instead. Fake
/// paths for the decision; real folders below the run's own folder for the permissions, the apply and Back to stock.</summary>
static class LayerLocationTests
{
    const string Sid = "S-1-5-21-1000-2000-3000-1001";
    const string Lua = "options = { VR = {enable=false, openxr_quadView = true}, graphics = { Upscaling = \"DLSS\", maxFPS=89, }, }";

    static readonly Func<string, FolderState> Usable = _ => new(true);
    static readonly Func<string, string?> NoShortName = _ => null;

    public static void Register(Action<string, Action> test, Action<bool, string> require, string root)
    {
        test("Layer folder: an ASCII state folder keeps its managed folder exactly", () =>
        {
            var usual = @"C:\Users\Jose\AppData\Local\DcsControl\managed";
            var chosen = LayerLocation.Choose(usual, @"C:\ProgramData", Sid, _ => throw new Exception("not consulted"), _ => throw new Exception("not consulted"));
            require(chosen == new LayerFolder(usual, LayerFolderKind.Usual), "the usual folder, nothing else looked at");
            var state = Path.Combine(root, "layer-folder/ascii/state");
            var service = new ControlService(root, state);
            require(service.ManagedRoot == Path.Combine(Path.GetFullPath(state), "managed") && service.LayerFolder.Kind == LayerFolderKind.Usual, "the service's managed folder is the one it always was: " + service.ManagedRoot);
        });

        test("Layer folder: a non-ASCII user folder (é, Polish, CJK) moves to ProgramData", () =>
        {
            foreach (var name in new[] { "Jos\u00e9", "J\u00fcrgen", "\u0141ukasz", "\u5f20\u4f1f" })
            {
                var usual = $@"C:\Users\{name}\AppData\Local\DcsControl\managed";
                var chosen = LayerLocation.Choose(usual, @"C:\ProgramData", Sid, Usable, NoShortName);
                require(chosen.Kind == LayerFolderKind.ProgramData && chosen.Path == @"C:\ProgramData\DcsControl-" + Sid, name + ": " + chosen);
                require(LayerLocation.IsAscii(chosen.Path) && chosen.Note!.Contains(usual) && chosen.Note.Contains(chosen.Path), "the log line names both folders: " + chosen.Note);
            }
        });

        test("Layer folder: a name in the ANSI code page moves too (the loader reads UTF-8 bytes as ANSI)", () =>
        {
            // José fits Windows-1252 without a best-fit or default character; 张伟 does not. Both fail in DCS's loader
            // (loader_path_probe: exists/list/open/library FAIL for both), so the rule is ASCII, not "fits the code page".
            require(FitsCodePage("Jos\u00e9", 1252) && !FitsCodePage("\u5f20\u4f1f", 1252) && !FitsCodePage("\u0141ukasz", 1252), "WideCharToMultiByte with WC_NO_BEST_FIT_CHARS");
            foreach (var name in new[] { "Jos\u00e9", "\u5f20\u4f1f" })
                require(LayerLocation.Choose($@"C:\Users\{name}\AppData\Local\DcsControl\managed", @"C:\ProgramData", Sid, Usable, NoShortName).Moved, name + " is moved");
        });

        test("Layer folder: fallbacks in order, and a clear reason when none works", () =>
        {
            var usual = "C:\\Users\\Jos\u00e9\\AppData\\Local\\DcsControl\\managed";
            var refused = new Func<string, FolderState>(_ => new(false, "another Windows account owns it"));
            var viaShort = LayerLocation.Choose(usual, @"C:\ProgramData", Sid, refused, p => p.Replace("Jos\u00e9", "JOSE~1"));
            require(viaShort.Kind == LayerFolderKind.ShortPath && viaShort.Path == @"C:\Users\JOSE~1\AppData\Local\DcsControl\managed", "the 8.3 name when ProgramData cannot be used: " + viaShort);
            var oemShort = LayerLocation.Choose(usual, @"C:\ProgramData", Sid, refused, p => p.Replace("Jos\u00e9", "JOS\u00c9~1"));
            require(oemShort.Kind == LayerFolderKind.Unavailable && oemShort.Path == usual, "a short name with an OEM letter is not ASCII either");
            require(oemShort.Note!.Contains("another Windows account owns it") && oemShort.Note.Contains("plain ASCII") && oemShort.Note.Contains("short name"), "the reason names each cause: " + oemShort.Note);
            var noProgramData = LayerLocation.Choose(usual, "D:\\Donn\u00e9es", Sid, _ => throw new Exception("a non-ASCII ProgramData is not a candidate"), NoShortName);
            require(noProgramData.Kind == LayerFolderKind.Unavailable && noProgramData.Note!.Contains("ProgramData"), "a non-ASCII ProgramData is skipped: " + noProgramData.Note);
        });

        test("Layer folder: the short name of a folder that does not exist yet keeps the rest of the path", () =>
        {
            var existing = Directory.CreateDirectory(Path.Combine(root, "layer-folder/short")).FullName;
            var spelled = LayerLocation.ShortPath(Path.Combine(existing, "DcsControl", "managed"));
            require(spelled is not null && spelled.EndsWith(@"\DcsControl\managed", StringComparison.Ordinal) && Path.GetFullPath(SystemPaths.Canonical(spelled)).Equals(Path.Combine(existing, "DcsControl", "managed"), StringComparison.OrdinalIgnoreCase), "short spelling: " + spelled);
        });

        test("Layer folder: only this user, SYSTEM and the administrators may change it", () =>
        {
            var me = WindowsIdentity.GetCurrent().User!;
            require(SafeFolder.ChildProblem(Owned(SafeFolder.Restricted(me), me), me) is null, "the folder as DCS Control creates it");
            var planted = Owned(SafeFolder.Restricted(me), me);
            planted.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.AuthenticatedUserSid, null), FileSystemRights.Modify, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            require(SafeFolder.ChildProblem(planted, me) is { } problem && problem.Contains("can change files"), "another account that can write is refused");
            var readers = Owned(SafeFolder.Restricted(me), me);
            readers.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null), FileSystemRights.ReadAndExecute, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            require(SafeFolder.ChildProblem(readers, me) is null, "others may read");
            var other = new SecurityIdentifier(Sid);
            require(SafeFolder.ChildProblem(Owned(SafeFolder.Restricted(me), other), me) is { } owner && owner.Contains("owns"), "a folder another account made first is refused");
            // ProgramData as Windows sets it: users may create folders, only SYSTEM and the administrators delete them.
            var programData = Owned(new DirectorySecurity(), new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null));
            programData.SetAccessRuleProtection(true, false);
            programData.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null), FileSystemRights.FullControl, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            programData.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.CreatorOwnerSid, null), FileSystemRights.FullControl, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.InheritOnly, AccessControlType.Allow));
            programData.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null), FileSystemRights.ReadAndExecute, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            programData.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null), FileSystemRights.WriteData | FileSystemRights.AppendData | FileSystemRights.WriteExtendedAttributes | FileSystemRights.WriteAttributes, InheritanceFlags.ContainerInherit, PropagationFlags.None, AccessControlType.Allow));
            require(SafeFolder.ParentProblem(programData, me) is null, "ProgramData's own permissions protect the folder");
            programData.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null), FileSystemRights.DeleteSubdirectoriesAndFiles, InheritanceFlags.None, PropagationFlags.None, AccessControlType.Allow));
            require(SafeFolder.ParentProblem(programData, me) is { } parent && parent.Contains("delete or rename"), "a parent that lets others delete folders is refused");
        });

        test("Layer folder: created with restricted permissions; one planted first is refused", () =>
        {
            var me = WindowsIdentity.GetCurrent().User!;
            var parent = RestrictedParent(root, "layer-folder/create", me);
            var folder = Path.Combine(parent, LayerLocation.ProgramDataPrefix + "test");
            require(SafeFolder.Check(folder).Usable, "creatable: " + SafeFolder.Check(folder).Problem);
            SafeFolder.Create(folder);
            var acl = new DirectoryInfo(folder).GetAccessControl();
            var rules = acl.GetAccessRules(true, true, typeof(SecurityIdentifier)).Cast<FileSystemAccessRule>().ToArray();
            require(acl.AreAccessRulesProtected && rules.All(r => !r.IsInherited) && rules.Select(r => r.IdentityReference).Distinct().Count() == 3 && SafeFolder.Check(folder).Usable, "protected, three accounts: " + string.Join(", ", rules.Select(r => r.IdentityReference + " " + r.FileSystemRights)));
            SafeFolder.Create(folder);  // again: the same folder is fine
            var planted = Path.Combine(parent, LayerLocation.ProgramDataPrefix + "planted");
            var open = SafeFolder.Restricted(me);
            open.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.WorldSid, null), FileSystemRights.FullControl, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            new DirectoryInfo(planted).Create(open);
            var refused = false;
            try { SafeFolder.Create(planted); } catch (IOException e) { refused = e.Message.Contains("can change files"); }
            require(refused && !SafeFolder.Check(planted).Usable, "a folder everyone can write is never used");
        });

        test("Layer folder: the DCS environment, the launch check, the status reader and Back to stock use the ASCII folder", () =>
        {
            var me = WindowsIdentity.GetCurrent().User!;
            var parent = RestrictedParent(root, "layer-folder/flow/programdata", me);
            var moved = Path.GetFullPath(Path.Combine(parent, LayerLocation.ProgramDataPrefix + me.Value));
            var state = Path.Combine(root, "layer-folder/flow/state");
            var service = new ControlService(root, state) { LayerFolder = new(moved, LayerFolderKind.ProgramData, "OpenXR layers for DCS are in " + moved + ": test.") };
            var exe = Make(root, "layer-folder/flow/game/bin/DCS.exe", "fixture"); var options = Make(root, "layer-folder/flow/sg/DCS/Config/options.lua", Lua);
            var runtime = Make(root, "layer-folder/flow/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(root, "layer-folder/flow/runtime.dll", "fixture");
            var dll = Make(root, "layer-folder/flow/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var profile = new VrProfile { Id = "ascii-test", QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true };
            var plan = new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll)).Build(profile, inventory, service.ManagedRoot);
            var layerPath = plan.LaunchEnvironment["XR_API_LAYER_PATH"];
            require(layerPath == Path.Combine(moved, "profiles", "ascii-test", "layers"), "XR_API_LAYER_PATH: " + layerPath);
            var manifest = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("pupil-shift.json", StringComparison.Ordinal)).Content);
            require(manifest.Contains(JsonEscaped(Path.Combine(moved, "profiles", "ascii-test", "pupilshift", "XR_APILAYER_DCSVR_pupil_shift.dll"))), "library_path in the ASCII folder: " + manifest);
            require(!Directory.Exists(moved), "nothing is created before Apply");
            service.Apply(plan);
            require(SafeFolder.Check(moved).Usable && new DirectoryInfo(moved).GetAccessControl().AreAccessRulesProtected, "Apply creates it with its restricted permissions");
            require(File.ReadAllText(service.Originals.LogPath).Split('\n').Count(l => l.Contains("OpenXR layers for DCS are in " + moved)) == 1, "one log line says where the layers went");
            require(!Directory.Exists(Path.Combine(state, "managed", "profiles")), "nothing goes to the usual folder");
            // The launch check reads every installed file where the record says it is.
            var start = service.PrepareLaunchApplied();
            require(start.Environment["XR_API_LAYER_PATH"] == layerPath, "the launch environment points at the ASCII folder");
            // The Pupil shift page reads the layer's log from the folder the service names.
            var folder = PupilShiftStatus.Folder(service.ManagedRoot, profile.Id);
            File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LogName), "10:00:02.000 stats: frames=90 shifted=90 restored=360 gaze x[-1.0..1.0] y[0.0..0.0] deg, max shift 0.20 mm; runtime left eye vs head x[-32.77..-32.77] z[0.00..0.00] mm; cant 6.1 deg, runtime IPD 65.5 mm, rendered IPD 64.0 mm\n");
            require(folder.StartsWith(moved, StringComparison.OrdinalIgnoreCase) && PupilShiftStatus.Read(folder, false).Last is { CantDeg: 6.1 }, "PupilShift.log is found there");
            // Back to stock DCS: the recorded files go, then the folder itself with what the layers wrote at run time.
            Directory.CreateDirectory(Path.Combine(folder, "..", "ofxr")); File.WriteAllText(Path.Combine(folder, "..", "ofxr", "ofxr-bridge-flight-20261129-101010-pid1.log"), "ofxr");
            require(service.RestoreOriginals(exe, options).Complete && !Directory.Exists(moved), "Back to stock DCS removes the ASCII folder");
            require(File.ReadAllText(options) == Lua && File.ReadAllText(service.Originals.LogPath).Contains("Removed " + moved), "options.lua back, and the removal logged");
        });

        test("Layer folder: a later session whose folder moved reads the status where the record put the layers, and Back to stock still removes the old ProgramData folder", () =>
        {
            var me = WindowsIdentity.GetCurrent().User!;
            var parent = RestrictedParent(root, "layer-folder/flip/programdata", me);
            var moved = Path.GetFullPath(Path.Combine(parent, LayerLocation.ProgramDataPrefix + me.Value));
            var state = Path.Combine(root, "layer-folder/flip/state");
            var earlier = new ControlService(root, state) { LayerFolder = new(moved, LayerFolderKind.ProgramData, "OpenXR layers for DCS are in " + moved + ": test.") };
            var exe = Make(root, "layer-folder/flip/game/bin/DCS.exe", "fixture"); var options = Make(root, "layer-folder/flip/sg/DCS/Config/options.lua", Lua);
            var runtime = Make(root, "layer-folder/flip/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(root, "layer-folder/flip/runtime.dll", "fixture");
            var dll = Make(root, "layer-folder/flip/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var profile = new VrProfile { Id = "flip-test", QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true };
            earlier.Apply(new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll)).Build(profile, inventory, earlier.ManagedRoot));
            File.WriteAllText(Path.Combine(PupilShiftStatus.Folder(moved, profile.Id), PupilShiftStatus.LogName), "10:00:02.000 stats: frames=90 shifted=90 restored=360 gaze x[-1.0..1.0] y[0.0..0.0] deg, max shift 0.20 mm; runtime left eye vs head x[-32.77..-32.77] z[0.00..0.00] mm; cant 6.1 deg, runtime IPD 65.5 mm, rendered IPD 64.0 mm\n");
            // The next session's check of the ProgramData folder failed: it would put new layers in the usual folder.
            var later = new ControlService(root, state) { LayerFolder = new(Path.Combine(Path.GetFullPath(state), "managed"), LayerFolderKind.Usual) };
            var applied = later.ReadAppliedProfile()!;
            require(applied.PupilShiftFolder.StartsWith(moved, StringComparison.OrdinalIgnoreCase) && PupilShiftStatus.Read(applied.PupilShiftFolder, false).Last is { CantDeg: 6.1 }, "the status is read where the record put the layer: " + applied.PupilShiftFolder);
            require(later.ProfilesFolder() == Path.Combine(moved, "profiles") && applied.Folder == Path.Combine(moved, "profiles", profile.Id), "the profiles folder too: " + later.ProfilesFolder());
            require(later.RestoreOriginals(exe, options).Complete && !Directory.Exists(moved), "Back to stock DCS removes the folder an earlier session used");
            require(File.ReadAllText(later.Originals.LogPath).Contains("Removed " + moved) && later.ProfilesFolder() == Path.Combine(later.ManagedRoot, "profiles"), "logged; nothing applied afterwards");
            // Only this user's folder name is taken from the record.
            require(LayerLocation.RecordedProgramData([Path.Combine(parent, LayerLocation.ProgramDataPrefix + Sid, "profiles", "x", "profile.json"), Path.Combine(root, "elsewhere", "profile.json")], me.Value).Count == 0, "another SID's folder, or any other folder, is never named");
            require(LayerLocation.RecordedProgramData([Path.Combine(moved, "profiles", "x", "a.json"), Path.Combine(moved, "profiles", "y", "b.json")], me.Value) is [{ Kind: LayerFolderKind.ProgramData } one] && one.Path == moved, "one folder for all its files");
        });

        test("Layer folder: Back to stock says when the ASCII folder could not be removed, and why", () =>
        {
            var me = WindowsIdentity.GetCurrent().User!;
            var parent = RestrictedParent(root, "layer-folder/kept", me);
            var folder = Path.Combine(parent, LayerLocation.ProgramDataPrefix + "busy");
            SafeFolder.Create(folder);
            var layer = new LayerFolder(folder, LayerFolderKind.ProgramData);
            var heard = new List<string>();
            // A file the layer still holds open (a log of a DCS that has not quite exited).
            var log = Path.Combine(folder, "ofxr.log");
            using (var open = new FileStream(log, FileMode.Create, FileAccess.ReadWrite, FileShare.None))
                require(!LayerLocation.RemoveUnused(layer, [], heard.Add) && Directory.Exists(folder), "a file in use keeps the folder");
            require(heard.Count == 1 && heard[0].Contains(folder) && heard[0].Contains("left in place"), "and it is said: " + string.Join(" | ", heard));
            // Recorded files still inside: expected, not a problem.
            heard.Clear();
            require(!LayerLocation.RemoveUnused(layer, [log], heard.Add) && heard.Count == 0, "a folder still in use by the record is not reported");
            // A folder another account could change is left alone, and that is said too.
            var planted = Path.Combine(parent, LayerLocation.ProgramDataPrefix + "open");
            var openAcl = SafeFolder.Restricted(me);
            openAcl.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(WellKnownSidType.WorldSid, null), FileSystemRights.FullControl, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            if (!Directory.Exists(planted)) new DirectoryInfo(planted).Create(openAcl);
            require(!LayerLocation.RemoveUnused(new(planted, LayerFolderKind.ProgramData), [], heard.Add) && Directory.Exists(planted) && heard.Count == 1 && heard[0].Contains("can change files"), "a folder that is not this user's own: " + string.Join(" | ", heard));
            // Free again: removed, nothing said.
            heard.Clear();
            require(LayerLocation.RemoveUnused(layer, [], heard.Add) && !Directory.Exists(folder) && heard.Count == 0, "removed once the file is closed");
        });

        test("Layer folder: the Checks page names the cause when no ASCII folder can be used", () =>
        {
            var state = Path.Combine(root, "layer-folder/checks/state");
            var exe = Make(root, "layer-folder/checks/game/bin/DCS.exe", "fixture"); var options = Make(root, "layer-folder/checks/sg/DCS/Config/options.lua", Lua);
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options };
            var none = LayerLocation.Choose("C:\\Users\\\u5f20\u4f1f\\AppData\\Local\\DcsControl\\managed", null, Sid, Usable, NoShortName);
            var blocked = new ControlService(root, state) { LayerFolder = none };
            var check = Readiness.Check(new VrProfile(), inventory, blocked).Checks.SingleOrDefault(c => c.Id == "layer-folder");
            require(check is { State: CheckState.Warning } && check.Detail.Contains("plain ASCII") && check.Detail.Contains("without"), "a warning that says why: " + check?.Detail);
            require(Readiness.Check(new VrProfile(), inventory, new ControlService(root, state)).Checks.All(c => c.Id != "layer-folder"), "nothing new on an ASCII PC");
            require(Readiness.Check(new VrProfile { Desktop = true }, inventory, blocked).Checks.All(c => c.Id != "layer-folder"), "not for a monitor profile (no OpenXR)");
        });
    }

    static DirectorySecurity Owned(DirectorySecurity security, SecurityIdentifier owner) { security.SetOwner(owner); return security; }

    static string RestrictedParent(string root, string relative, SecurityIdentifier me)
    {
        var path = Path.Combine(root, relative);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        if (!Directory.Exists(path)) new DirectoryInfo(path).Create(SafeFolder.Restricted(me));
        return path;
    }

    static string Make(string root, string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }

    static string JsonEscaped(string path) => path.Replace("\\", "\\\\");

    /// <summary>True when <paramref name="text"/> converts to <paramref name="codePage"/> without a best-fit or default
    /// character (WC_NO_BEST_FIT_CHARS and lpUsedDefaultChar).</summary>
    static bool FitsCodePage(string text, uint codePage)
    {
        const uint NoBestFit = 0x400;
        var buffer = new byte[text.Length * 4 + 4];
        var n = WideCharToMultiByte(codePage, NoBestFit, text, text.Length, buffer, buffer.Length, IntPtr.Zero, out var usedDefault);
        return n > 0 && usedDefault == 0;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern int WideCharToMultiByte(uint codePage, uint flags, [MarshalAs(UnmanagedType.LPWStr)] string wide, int wideLength, byte[] narrow, int narrowLength, IntPtr defaultChar, out int usedDefault);
}
