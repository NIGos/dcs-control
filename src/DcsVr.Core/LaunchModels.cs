namespace DcsVr.Core;

/// <summary>Another program's dxgi.dll in DCS's bin folder; Product is its name from the file's version information, if any.</summary>
public sealed record ForeignDxgi(string Path, string? Product, string Sha256)
{
    public string Name => Product ?? "another program";
}

/// <param name="Journal">The applied profile's record (installed files and hashes).</param>
/// <param name="Executable">DCS.exe from the applied launch.json.</param>
/// <param name="OptionsPath">The options.lua the profile changed; null when it left options.lua untouched.</param>
/// <param name="Fovea">pimax-fovea.json: Pimax Play's converted values written at Apply; null when not used.</param>
public sealed record AppliedProfile(TransactionJournal Journal, VrProfile Profile, string ProfilePath, string? Executable, string? OptionsPath, AppliedFovea? Fovea)
{
    /// <summary>The applied profile's folder (managed root\profiles\&lt;id&gt;) where the record put it: the status pages
    /// read the layers' logs here, also after the layer folder moved in a later session (LayerLocation).</summary>
    public string Folder => Path.GetDirectoryName(Path.GetFullPath(ProfilePath))!;
    /// <summary>The pupil shift layer's folder of this profile (<see cref="PupilShiftStatus.FolderName"/>).</summary>
    public string PupilShiftFolder => Path.Combine(Folder, PupilShiftStatus.FolderName);
}
/// <summary>What Launch DCS (or Apply without launching) did to the installed configuration. SettingsRealigned: the
/// profile's own DCS settings in options.lua were set back in place.</summary>
public enum LaunchSyncKind { Unchanged, FoveaUpdated, Applied, SettingsRealigned }
/// <param name="ReplacedProfileId">The profile this one was written over.</param>
/// <param name="Notes">Other programs' files replaced (backed up) by this apply, one sentence each.</param>
public sealed record LaunchSync(LaunchSyncKind Kind, string Message, TransactionJournal Journal, string? ReplacedProfileId = null, IReadOnlyList<string>? Notes = null);
public sealed record LaunchConfiguration(string Executable, Dictionary<string, string> Environment, Dictionary<string, string>? Dependencies = null, IReadOnlyList<string>? AbsentDependencies = null);
