using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;

namespace DcsVr.Core;

/// <summary>Where the folder DCS's OpenXR loader reads lives (the managed folder: every profile's layer manifests, layer
/// DLLs and their settings). <see cref="Usual"/>: state root\managed, as always. <see cref="ProgramData"/> and
/// <see cref="ShortPath"/>: an ASCII folder used instead because the usual one is not ASCII. <see cref="Unavailable"/>:
/// the usual folder is not ASCII and no other folder could be used; the layers go there anyway and DCS skips them.</summary>
public enum LayerFolderKind { Usual, ProgramData, ShortPath, Unavailable }

/// <param name="Path">The managed folder (ControlService.ManagedRoot).</param>
/// <param name="Note">Why another folder is used, or why none could be: one line for the log or the Checks page.</param>
public sealed record LayerFolder(string Path, LayerFolderKind Kind, string? Note = null)
{
    public bool Moved => Kind is LayerFolderKind.ProgramData or LayerFolderKind.ShortPath;
}

/// <summary>Whether a candidate folder can hold the layers: it exists and only this Windows user (with SYSTEM and the
/// administrators) can change it, or it does not exist yet and can be created so.</summary>
public sealed record FolderState(bool Usable, string? Problem = null);

/// <summary>
/// The one place that decides where DCS Control puts the OpenXR layers DCS loads. DCS's OpenXR loader (built into
/// Visualizer.dll, OpenXR 1.0.25, std::filesystem build) reads XR_API_LAYER_PATH as UTF-8 and then hands the UTF-8 bytes
/// to std::filesystem and std::ifstream, which read them in the ANSI code page: the folder, the manifest in it and the
/// manifest's library_path are not found as soon as the path has one non-ASCII letter, also one of the ANSI code page
/// ("José" on Windows-1252). Reproduced with the loader's own code (tests/native/loader_path_probe.cpp). So the test is
/// plain ASCII, not "fits the code page". Users whose state folder is ASCII keep exactly the folder they have.
/// Candidates, in order: the usual folder (ASCII); %ProgramData%\DcsControl-&lt;user SID&gt;, created with only this
/// user, SYSTEM and the administrators allowed (another account can neither write there nor rename or replace the folder:
/// ProgramData grants others no delete-child right); the usual folder's 8.3 short name when Windows has an ASCII one
/// (8.3 names can hold OEM code page letters, and volumes can have them turned off). A folder next to the app is not a
/// candidate: the default install is in the same user folder, and another install folder inherits whatever its drive
/// grants (C:\ lets every signed-in user change new folders) and belongs to the updater.
/// </summary>
public static class LayerLocation
{
    public const string ProgramDataPrefix = "DcsControl-";

    /// <summary>True when every character of <paramref name="path"/> is 7-bit ASCII.</summary>
    public static bool IsAscii(string path)
    {
        foreach (var c in path) if (c > 0x7F) return false;
        return true;
    }

    /// <summary>The ProgramData layer folders (DcsControl-&lt;this user's SID&gt;) that recorded paths lie in. The folder
    /// is chosen again in every session (<see cref="For"/>): when its check fails later, the layers move, and the folder
    /// an earlier session used is known only from the record. Back to stock DCS hands these to <see cref="RemoveUnused"/>
    /// too, which removes one only when it is this user's own (<see cref="SafeFolder.Check"/>).</summary>
    public static IReadOnlyList<LayerFolder> RecordedProgramData(IEnumerable<string> recordedPaths, string? userSid = null)
    {
        var name = ProgramDataPrefix + (userSid ?? CurrentUserSid());
        var found = new List<LayerFolder>();
        foreach (var recorded in recordedPaths)
        {
            string? folder;
            try { folder = Path.GetDirectoryName(Path.GetFullPath(recorded)); }
            catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException) { continue; }
            while (folder is not null && !Path.GetFileName(folder).Equals(name, StringComparison.OrdinalIgnoreCase)) folder = Path.GetDirectoryName(folder);
            if (folder is not null && !found.Any(f => f.Path.Equals(folder, StringComparison.OrdinalIgnoreCase))) found.Add(new(folder, LayerFolderKind.ProgramData));
        }
        return found;
    }

    /// <summary>The layer folder for <paramref name="stateRoot"/> on this PC, for this Windows user.</summary>
    public static LayerFolder For(string stateRoot) =>
        Choose(Path.Combine(Path.GetFullPath(stateRoot), "managed"), ProgramDataRoot(), CurrentUserSid(), SafeFolder.Check, ShortPath);

    /// <summary>The decision itself, with the machine replaced by its arguments (tests).</summary>
    /// <param name="programData">%ProgramData%; null when Windows has none.</param>
    /// <param name="state">Whether a candidate folder is usable (<see cref="SafeFolder.Check"/>).</param>
    /// <param name="shortPath">The 8.3 spelling of a path, or null.</param>
    internal static LayerFolder Choose(string usual, string? programData, string userSid, Func<string, FolderState> state, Func<string, string?> shortPath)
    {
        if (IsAscii(usual)) return new(usual, LayerFolderKind.Usual);
        var why = $"its usual folder ({usual}) has letters outside plain ASCII, which DCS's OpenXR loader cannot open";
        var problems = new List<string>();
        if (string.IsNullOrWhiteSpace(programData)) problems.Add("Windows has no ProgramData folder");
        else if (!IsAscii(programData)) problems.Add($"the ProgramData folder ({programData}) is not plain ASCII either");
        else
        {
            var candidate = Path.Combine(Path.GetFullPath(programData), ProgramDataPrefix + userSid);
            var found = state(candidate);
            if (found.Usable) return new(candidate, LayerFolderKind.ProgramData, $"OpenXR layers for DCS are in {candidate}: {why}.");
            problems.Add($"{candidate} cannot be used ({found.Problem})");
        }
        if (shortPath(usual) is { } spelled && IsAscii(spelled))
            return new(spelled, LayerFolderKind.ShortPath, $"OpenXR layers for DCS are reached as {spelled} (the folder's short name): {why}.");
        problems.Add("Windows has no plain ASCII short name for the usual folder");
        return new(usual, LayerFolderKind.Unavailable,
            $"DCS will start without DCS Control's OpenXR layers (pupil shift, Quad Views, frame generation, DLSS 5 gaze): {why}, and no other folder could be used: {string.Join("; ", problems)}.");
    }

    /// <summary>Before Apply writes: creates the ProgramData folder with its restricted permissions (and checks them
    /// again). Throws <see cref="IOException"/> when it cannot be made safe.</summary>
    public static void Prepare(LayerFolder folder)
    {
        if (folder.Kind == LayerFolderKind.ProgramData) SafeFolder.Create(folder.Path);
    }

    /// <summary>Back to stock DCS, once nothing recorded lives there any more: the ProgramData folder goes (also what the
    /// layers wrote there at run time, logs included). Nothing else is ever removed. Returns true when it was removed.
    /// <paramref name="problem"/> hears why a folder that should go stayed (not this user's own, a link, or a file in
    /// use); a folder that still holds recorded files is not a problem.</summary>
    public static bool RemoveUnused(LayerFolder folder, IEnumerable<string> recordedPaths, Action<string>? problem = null)
    {
        if (folder.Kind != LayerFolderKind.ProgramData || !Directory.Exists(folder.Path)) return false;
        if (recordedPaths.Any(p => SystemPaths.IsUnderOrSame(Path.GetFullPath(p), folder.Path))) return false;
        string Kept(string why) => $"The OpenXR layer folder {folder.Path} was left in place: {why}.";
        if (SafeFolder.Check(folder.Path) is { Usable: false } state) { problem?.Invoke(Kept(state.Problem ?? "it is not this user's own")); return false; }  // left alone
        try
        {
            if (new DirectoryInfo(folder.Path).Attributes.HasFlag(FileAttributes.ReparsePoint)) { problem?.Invoke(Kept("it is a link to another folder")); return false; }
            Directory.Delete(folder.Path, recursive: true);  // links inside are removed as links, never followed
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            problem?.Invoke(Kept(e.Message.TrimEnd('.')));
            return false;
        }
    }

    private static string? ProgramDataRoot()
    {
        var path = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
        return string.IsNullOrWhiteSpace(path) ? null : path;
    }

    internal static string CurrentUserSid() => WindowsIdentity.GetCurrent().User?.Value ?? "unknown";

    /// <summary>The 8.3 spelling of <paramref name="path"/>: of its nearest existing folder, with the rest appended (the
    /// rest is "managed", or "DcsControl\managed" before the first start). Null when Windows gives none.</summary>
    internal static string? ShortPath(string path)
    {
        var full = Path.GetFullPath(path);
        var existing = full;
        while (!Directory.Exists(existing)) { existing = Path.GetDirectoryName(existing); if (existing is null) return null; }
        var buffer = new char[32768];
        var length = GetShortPathNameW(existing, buffer, buffer.Length);
        if (length == 0 || length >= buffer.Length) return null;
        var shortExisting = new string(buffer, 0, (int)length);
        return Path.TrimEndingDirectorySeparator(shortExisting) + full[Path.TrimEndingDirectorySeparator(existing).Length..];
    }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern uint GetShortPathNameW(string longPath, [Out] char[] shortPath, int length);
}

/// <summary>The permission rules for the ProgramData layer folder. Only this user, SYSTEM, the administrators and
/// TrustedInstaller may change the folder or anything in it; its parent (ProgramData) must not let anyone else delete,
/// rename or re-permission what is in it.</summary>
public static class SafeFolder
{
    private const int GenericAll = 0x10000000, GenericWrite = 0x40000000;
    /// <summary>Rights that let a holder change, add, delete or re-permission files.</summary>
    internal const int WriteRights = (int)(FileSystemRights.WriteData | FileSystemRights.AppendData | FileSystemRights.WriteExtendedAttributes
        | FileSystemRights.WriteAttributes | FileSystemRights.DeleteSubdirectoriesAndFiles | FileSystemRights.Delete
        | FileSystemRights.ChangePermissions | FileSystemRights.TakeOwnership) | GenericAll | GenericWrite;
    /// <summary>Rights on a parent that let a holder take away or swap a child folder.</summary>
    internal const int ReplaceChildRights = (int)(FileSystemRights.DeleteSubdirectoriesAndFiles | FileSystemRights.Delete
        | FileSystemRights.ChangePermissions | FileSystemRights.TakeOwnership) | GenericAll;

    private static readonly SecurityIdentifier System = new(WellKnownSidType.LocalSystemSid, null);
    private static readonly SecurityIdentifier Administrators = new(WellKnownSidType.BuiltinAdministratorsSid, null);
    private static readonly SecurityIdentifier TrustedInstaller = new("S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464");
    private static readonly SecurityIdentifier CreatorOwner = new(WellKnownSidType.CreatorOwnerSid, null);
    private static readonly SecurityIdentifier OwnerRights = new("S-1-3-4");

    private static SecurityIdentifier Me => WindowsIdentity.GetCurrent().User ?? throw new InvalidOperationException("No Windows user.");

    private static bool Trusted(SecurityIdentifier sid, SecurityIdentifier me) =>
        sid == me || sid == System || sid == Administrators || sid == TrustedInstaller;

    /// <summary>The folder (if it exists) or its parent (if it does not) passes the rules.</summary>
    public static FolderState Check(string path)
    {
        try
        {
            var me = Me;
            var info = new DirectoryInfo(path);
            if (info.Exists)
            {
                if (info.Attributes.HasFlag(FileAttributes.ReparsePoint)) return new(false, "it is a link to another folder");
                return ChildProblem(info.GetAccessControl(), me) is { } problem ? new(false, problem) : new(true);
            }
            if (File.Exists(path)) return new(false, "a file has its name");
            var parent = info.Parent;
            if (parent is null || !parent.Exists) return new(false, "its parent folder does not exist");
            return ParentProblem(parent.GetAccessControl(), me) is { } parentProblem ? new(false, parentProblem) : new(true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidOperationException or ArgumentException or IdentityNotMappedException)
        {
            return new(false, e.Message.TrimEnd('.'));
        }
    }

    /// <summary>Creates the folder with only this user, SYSTEM and the administrators allowed (nothing inherited), then
    /// checks it. A folder that is already there is used only when it passes the same check (another account made one
    /// with this name first: refused).</summary>
    public static void Create(string path)
    {
        var info = new DirectoryInfo(path);
        if (!info.Exists)
        {
            var parent = Check(path);
            if (!parent.Usable) throw new IOException($"{path} cannot be created safely: {parent.Problem}.");
            info.Create(Restricted(Me));
        }
        var state = Check(path);
        if (!state.Usable) throw new IOException($"{path} cannot be used for DCS's OpenXR layers: {state.Problem}.");
    }

    /// <summary>Full control for <paramref name="user"/>, SYSTEM and the administrators, for the folder and all below it;
    /// nothing inherited from ProgramData.</summary>
    internal static DirectorySecurity Restricted(SecurityIdentifier user)
    {
        var security = new DirectorySecurity();
        security.SetAccessRuleProtection(isProtected: true, preserveInheritance: false);
        foreach (var sid in new[] { System, Administrators, user })
            security.AddAccessRule(new FileSystemAccessRule(sid, FileSystemRights.FullControl, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        return security;
    }

    /// <summary>Null when only trusted accounts can change the folder or what it holds; else what lets someone else in.</summary>
    internal static string? ChildProblem(FileSystemSecurity security, SecurityIdentifier me)
    {
        if (security.GetOwner(typeof(SecurityIdentifier)) is not SecurityIdentifier owner || !Trusted(owner, me))
            return "another Windows account owns it";
        foreach (FileSystemAccessRule rule in security.GetAccessRules(true, true, typeof(SecurityIdentifier)))
        {
            if (rule.AccessControlType != AccessControlType.Allow || rule.IdentityReference is not SecurityIdentifier sid) continue;
            if (Trusted(sid, me) || sid == OwnerRights) continue;  // OWNER RIGHTS: the owner, who is trusted here
            // CREATOR OWNER only gives rights to the creator of a new item, and nobody else can create one.
            if (sid == CreatorOwner && rule.PropagationFlags.HasFlag(PropagationFlags.InheritOnly)) continue;
            if (((int)rule.FileSystemRights & WriteRights) != 0) return $"{Name(sid)} can change files in it";
        }
        return null;
    }

    /// <summary>Null when nobody but trusted accounts can delete, rename or re-permission the parent's children.</summary>
    internal static string? ParentProblem(FileSystemSecurity security, SecurityIdentifier me)
    {
        if (security.GetOwner(typeof(SecurityIdentifier)) is not SecurityIdentifier owner || !Trusted(owner, me))
            return "another Windows account owns its parent folder";
        foreach (FileSystemAccessRule rule in security.GetAccessRules(true, true, typeof(SecurityIdentifier)))
        {
            if (rule.AccessControlType != AccessControlType.Allow || rule.IdentityReference is not SecurityIdentifier sid) continue;
            if (Trusted(sid, me) || sid == OwnerRights) continue;
            if (rule.PropagationFlags.HasFlag(PropagationFlags.InheritOnly)) continue;  // applies to children, not this folder
            if (((int)rule.FileSystemRights & ReplaceChildRights) != 0) return $"{Name(sid)} can delete or rename folders in its parent";
        }
        return null;
    }

    private static string Name(SecurityIdentifier sid)
    {
        try { return sid.Translate(typeof(NTAccount)).Value; }
        catch (Exception e) when (e is IdentityNotMappedException or SystemException) { return sid.Value; }
    }
}
