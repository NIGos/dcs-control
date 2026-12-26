using System.IO.Compression;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The diagnostic package after a flight, when another set of features was applied since.</summary>
static class FlownProfileTests
{
    public static void Register()
    {
        Test("The diagnostic package has the flight's logs also when another set of features was applied after the flight", () =>
        {
            var options = Make("flown/sg/DCS/Config/options.lua", "options={}"); var dcsLog = Make("flown/sg/DCS/Logs/dcs.log", "log");
            var ofxr = Make("flown/managed/profiles/qv-fg/ofxr/ofxr-bridge-flight-20261226-100000-pid42.log", "flight"); var pupil = Make("flown/managed/profiles/qv-fg/" + PupilShiftStatus.FolderName + "/PupilShift.log", "stats");
            Make("flown/managed/profiles/qv/profile.json", "{}");
            var applied = Path.Combine(root, "flown", "managed", "profiles", "qv"); var flown = Path.Combine(root, "flown", "managed", "profiles", "qv-fg");
            string[] Package()
            {
                var zip = Path.Combine(root, "flown", "package.zip");
                Diagnostics.CreatePackage(new(null, applied, options, null, RuntimeKind.Pimax, Path.Combine(root, "flown/local"), Path.Combine(root, "flown/roaming")), "{}", zip);
                using var archive = ZipFile.OpenRead(zip); return [.. archive.Entries.Select(e => e.FullName).Where(n => n.StartsWith("dcs-control/flight-profile/", StringComparison.Ordinal))];
            }
            Require(Diagnostics.FlownProfile(applied, dcsLog) is { } found && Path.GetFullPath(found) == Path.GetFullPath(flown), "the folder of the flight");
            Require(Package() is { Length: 2 } both && both.Any(n => n.Contains("ofxr-bridge-flight-", StringComparison.Ordinal)) && both.Any(n => n.EndsWith("PupilShift.log", StringComparison.Ordinal)), "both logs: " + string.Join(", ", Package()));
            // Flown with the applied profile, or logs of an older session: nothing of another folder.
            Require(Diagnostics.FlownProfile(flown, dcsLog) is null, "the applied profile flew");
            foreach (var log in new[] { ofxr, pupil }) File.SetLastWriteTimeUtc(log, File.GetLastWriteTimeUtc(dcsLog).AddDays(-3));
            Require(Diagnostics.FlownProfile(applied, dcsLog) is null && Package().Length == 0, "an older session");
        });
    }
}
