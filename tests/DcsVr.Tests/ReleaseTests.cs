using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The release and setup scripts, published archives, release versions and the version's own texts.</summary>
static class ReleaseTests
{
    public static void Register()
    {
        Test("Release scripts: a signed release needs a clean tree, and the manifest names the commit", () =>
        {
            var release = File.ReadAllText(Path.Combine(workspace, "scripts", "build-release.ps1"));
            // Refused before anything is checked, built or deleted, and only -AllowDirty lifts it.
            var refusal = release.IndexOf("if ($Sign -and -not $AllowDirty) {", StringComparison.Ordinal);
            Require(refusal > 0 && refusal < release.IndexOf("check-contracts.ps1", StringComparison.Ordinal) && refusal < release.IndexOf("Remove-Item", StringComparison.Ordinal), "a dirty tree stops a signed build first");
            Require(release.Contains("[switch]$AllowDirty)") && release.Contains("= Read-SourceCommit $workspaceRoot") && release.Contains("if ($sourceChanges.Count) {"), "the check is git's own list of changed and untracked paths");
            Require(release.Contains("if ($sourceCommit) { $manifest.commit = $sourceCommit }") && release.Contains("$sourceCommit = $checkout.Commit"), "the manifest gets the commit, marked when the tree was not clean");
            // The manifest is read strictly: the installer of this version knows the field, and a manifest without it still reads.
            const string file = "\"files\":[{\"path\":\"app.bin\",\"sha256\":\"00\",\"bytes\":1}]";
            var named = JsonData.Deserialize<ReleaseManifest>("{\"schemaVersion\":1,\"product\":\"DcsControl\",\"version\":\"0.6.7-preview\",\"commit\":\"0123abc-dirty\"," + file + "}");
            var earlier = JsonData.Deserialize<ReleaseManifest>("{\"schemaVersion\":1,\"product\":\"DcsControl\",\"version\":\"0.6.6-preview\"," + file + "}");
            Require(named.Commit == "0123abc-dirty" && named.Files.Count == 1 && earlier.Commit is null && earlier.Files.Count == 1, "commit is read when present and optional");
        });
        Test("Release scripts: a signed build stops before packaging when KnownComponents.txt gains hashes; the publish always restores", () =>
        {
            // Review 2026-11-29 #5: the new lines are written (the record step), then a -Sign build stops before the ZIP, the
            // setup and the signatures, so the signed package is built at the commit that holds them.
            var release = File.ReadAllText(Path.Combine(workspace, "scripts", "build-release.ps1")).Replace("\r\n", "\n");
            var written = release.IndexOf("Add-KnownComponents $knownList", StringComparison.Ordinal);
            var stop = release.IndexOf("if ($Sign) { throw \"$($knownAdded.Count) new component hash(es) were added to src/DcsVr.Core/KnownComponents.txt. Commit that file", StringComparison.Ordinal);
            var zip = release.IndexOf("[IO.Compression.ZipFile]::CreateFromDirectory($releaseRoot", StringComparison.Ordinal);
            var signing = release.IndexOf("sign-release.ps1') -Files", StringComparison.Ordinal);
            Require(written > 0 && stop > written && zip > stop && signing > zip, "written, then -Sign stops, before the ZIP and the signing");
            // Audit 2026-12-08 F5: only a signed release labels its lines with the version; any other build is "dev <commit>".
            Require(release.Contains("$knownLabel = if ($Sign) { & (Join-Path $PSScriptRoot 'version.ps1') } else { Get-DeveloperLabel $checkout }", StringComparison.Ordinal), "a build without -Sign is labelled dev <commit>");
            var known = File.ReadAllText(Path.Combine(workspace, "src", "DcsVr.Core", "KnownComponents.txt"));
            foreach (var hash in new[] { "81d85197", "1c063099", "d1c838be", "0168e53c", "b264019c" })
                Require(known.Split('\n').Single(l => l.StartsWith(hash, StringComparison.Ordinal)).TrimEnd('\r').EndsWith(")", StringComparison.Ordinal)
                    && known.Split('\n').Single(l => l.StartsWith(hash, StringComparison.Ordinal)).Contains("(dev ", StringComparison.Ordinal), "integration build " + hash + ": kept, labelled dev");
            var docs = File.ReadAllText(Path.Combine(workspace, "docs", "DEVELOPING.md"));
            Require(docs.Contains("build-release.ps1 -Sign` stops before packaging", StringComparison.Ordinal), "DEVELOPING.md gives the order: build, commit, build -Sign");
            // Review 2026-11-29 #8: ReadyToRun needs its runtime packs restored by the publish itself (NETSDK1094 otherwise).
            Require(release.Contains("'-p:PublishReadyToRun=true'") && !release.Contains("'--no-restore'"), "no --no-restore with ReadyToRun");
        });
        Test("Release scripts: the release test updates from 0.3.0 and from the latest published release, with its state", () =>
        {
            var release = File.ReadAllText(Path.Combine(workspace, "scripts", "test-release.ps1"));
            // Which packages, and where they are looked for: scripts/release-fixtures.ps1 (also read by release-preflight.ps1).
            var fixtures = File.ReadAllText(Path.Combine(workspace, "scripts", "release-fixtures.ps1"));
            Require(fixtures.Contains("$OldestUpgradeFixture = 'DcsVrControl-0.3.0-preview-win-x64'") && release.Contains("$publishedPrevious=Find-OldestUpgradeFixture $fixtureRoots") && release.Contains("$upgradeChecked=$true"), "the 0.3.0 update stays");
            // The published asset only, checked by its digest; never downloaded by the script. One line names the version and
            // GitHub's digest of its ZIP; it is a published version, so never the one being built.
            var latest = System.Text.RegularExpressions.Regex.Match(fixtures, @"(?m)^\$LatestPublishedRelease = @\{ Version = '([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.]+)?)'; ZipSha256 = '([0-9a-f]{64})' \}\r?$");
            Require(latest.Success && ReleaseVersion.Parse(latest.Groups[1].Value) is not null && latest.Groups[1].Value != ProductInfo.Version, "release-fixtures.ps1 names the latest published release and its ZIP digest in one line");
            Require(release.Contains("$latestPublished=$LatestPublishedRelease.Version; $latestPublishedZipSha256=$LatestPublishedRelease.ZipSha256") && release.Contains("$zipHash -ne $latestPublishedZipSha256")
                && !System.Text.RegularExpressions.Regex.IsMatch(release + fixtures, @"^\s*&?\s*gh\s", System.Text.RegularExpressions.RegexOptions.Multiline), "the latest published package is the published asset, never fetched by the script");
            // Found, and the ZIP's digest checked, before the C# suite; so is "DCS Control is running" (the installer refuses beside it).
            var suiteAt = release.IndexOf("tests/DcsVr.Tests", StringComparison.Ordinal);
            foreach (var early in new[] { "Get-Process -Name DcsControl,DcsVrControl", "Find-OldestUpgradeFixture $fixtureRoots", "Find-LatestPublishedFixture $fixtureRoots", "$zipHash -ne $latestPublishedZipSha256" })
                Require(release.IndexOf(early, StringComparison.Ordinal) is > 0 and var at && at < suiteAt, "checked before the C# suite: " + early);
            foreach (var check in new[] { "draft.json", "settings.json", "presets/My Pimax.json", "& $upgradedCli restore --state", "does not read the record of originals", "& $cli app-install --source $releaseRoot --destination $latestInstall --state" })
                Require(release.Contains(check, StringComparison.Ordinal), "the 0.7.2 update checks " + check);
        });
        TestAlone("Setup: a setup file without its package says it is damaged; only the uninstaller looks for an installation (audit 2026-12-08 M1, M2)", () =>
        {
            // M1, run: the program without a package under a download's name, quiet, logs the damage and exits 1; the old code
            // took it for the uninstaller and looked for an installation in its own folder.
            var stub = Path.Combine(workspace, "artifacts", "native", "setup", "DcsControlSetup.exe");
            if (!File.Exists(stub) || File.GetLastWriteTimeUtc(stub) < File.GetLastWriteTimeUtc(Path.Combine(workspace, "native", "setup", "setup.cpp")))
            { Skip("the setup is not built from this setup.cpp (scripts/build-setup.ps1)"); return; }
            var folder = Path.Combine(root, "setup-damaged"); var temp = Path.Combine(folder, "temp"); Directory.CreateDirectory(temp);
            var download = Path.Combine(folder, "DcsControl-9.9.9-preview-Setup.exe"); File.Copy(stub, download, true);
            int Run(string exe, params string[] arguments)
            {
                var start = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true };
                foreach (var argument in arguments) start.ArgumentList.Add(argument);
                start.Environment["TMP"] = temp; start.Environment["TEMP"] = temp;
                using var process = Process.Start(start)!;
                if (!process.WaitForExit(60000)) { process.Kill(true); throw new Exception(exe + " timed out"); }
                return process.ExitCode;
            }
            var code = Run(download, "--quiet");
            var log = Path.Combine(temp, "DcsControl-Setup.log");
            Require(code == 1 && File.Exists(log) && File.ReadAllText(log).Contains("This setup file is damaged or incomplete (no DCS Control package inside). Download it again.")
                && !File.Exists(Path.Combine(temp, "DcsControl-Uninstall.log")), $"exit {code}: " + (File.Exists(log) ? File.ReadAllText(log) : "no setup log"));
            // The uninstaller is still the uninstaller: --uninstall on a folder with no installation goes the uninstall way.
            File.Delete(log);
            var empty = Path.Combine(folder, "empty"); Directory.CreateDirectory(empty);
            Require(Run(download, "--uninstall", "--quiet", "--destination", empty) == 1 && File.Exists(Path.Combine(temp, "DcsControl-Uninstall.log")) && !File.Exists(log), "--uninstall: the uninstaller's way");
            // M2, run: packages whose ZIP directory is malformed, each in a job that may use only so much memory. The size is read
            // before the package's checksum (wrong here on purpose, so nothing is ever unpacked): an impossible size is refused
            // before anything is allocated, and an allocation that fails is caught. Both leave the setup running to its answer.
            const string NoMemory = "not enough memory for its directory";
            (int Code, string Log) Packed(string name, long packageBytes, uint directorySize, uint directoryOffset, long memory)
            {
                var exe = Path.Combine(folder, name + ".exe"); File.Copy(stub, exe, true);
                using (var file = new FileStream(exe, FileMode.Open, FileAccess.ReadWrite))
                {
                    var at = file.Length; file.SetLength(at + packageBytes); file.Position = at + packageBytes - 22;
                    var end = new byte[22 + 56]; // the ZIP's end record, then the setup's trailer: SHA-256, offset, length, marker
                    BitConverter.TryWriteBytes(end.AsSpan(0), 0x06054b50u); BitConverter.TryWriteBytes(end.AsSpan(12), directorySize); BitConverter.TryWriteBytes(end.AsSpan(16), directoryOffset);
                    BitConverter.TryWriteBytes(end.AsSpan(22 + 32), at); BitConverter.TryWriteBytes(end.AsSpan(22 + 40), packageBytes); Encoding.ASCII.GetBytes("DCSCSFX1").CopyTo(end, 22 + 48);
                    file.Write(end);
                }
                File.Delete(log);
                var exit = LimitedProcess.Run(exe, ["--quiet", "--no-launch", "--skip-prerequisites", "--destination", Path.Combine(folder, "never"), "--start-menu", temp, "--desktop", temp, "--uninstall-key", @"HKCU:\Software\DcsControlTests\none"], new() { ["TMP"] = temp, ["TEMP"] = temp }, memory, TimeSpan.FromSeconds(120));
                var text = File.Exists(log) ? File.ReadAllText(log) : "no setup log"; File.Delete(exe);
                return (exit, text);
            }
            void Refused(string what, (int Code, string Log) run, bool allocationFails)
            {
                Require(run.Code == 1 && run.Log.Contains("Failed."), $"{what}: the setup ended with exit {run.Code}, not with its own answer: {run.Log}");
                Require(run.Log.Contains(NoMemory) == allocationFails, what + (allocationFails ? ": the failed allocation is caught and named: " : ": refused before anything is allocated: ") + run.Log);
            }
            Refused("a directory of 3.5 GB", Packed("huge", 4096, 0xE0000000, 0, 256L << 20), false);
            Refused("a directory larger than its package", Packed("outside", 4096, 60u << 20, 0, 48L << 20), false);
            Refused("a directory that ends past its package", Packed("past", 4096, 60u << 20, 0xFC400800, 48L << 20), false);
            Refused("a directory inside its package, with no memory left for it", Packed("nomemory", 62L << 20, 60u << 20, 0, 48L << 20), true);
            Require(!Directory.Exists(Path.Combine(folder, "never")), "nothing was installed");
        });
        Test("Setup: after a failed install it says the version before is unchanged only when the rollback worked", () =>
        {
            var stub = Path.Combine(workspace, "artifacts", "native", "setup", "DcsControlSetup.exe");
            if (!File.Exists(stub) || File.GetLastWriteTimeUtc(stub) < File.GetLastWriteTimeUtc(Path.Combine(workspace, "native", "setup", "setup.cpp")))
            { Skip("the setup is not built from this setup.cpp (scripts/build-setup.ps1)"); return; }
            var folder = Path.Combine(root, "setup-rollback"); var temp = Path.Combine(folder, "temp"); Directory.CreateDirectory(temp); var log = Path.Combine(temp, "DcsControl-Setup.log");
            const string Unchanged = "The installation was rolled back: the version you had, if any, is unchanged.", Mixed = "Files of two versions may be mixed now. Run the setup again to put that right.";
            // The program's own words for a rollback that failed (their source lines), then one that worked.
            var transactions = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.Core/Transactions.cs")); var installer = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.Core/ApplicationInstaller.cs"));
            Require(transactions.Contains("and automatic rollback also failed (") && transactions.Contains("and rollback left files changed by another program.") && installer.Contains("The interrupted application update could not be rolled back"), "the program's words");
            foreach (var (name, line, failed) in new[] { ("also", "Apply failed (disk) and automatic rollback also failed (locked). Restore transaction 0 from Recovery.", true),
                         ("changed", "Apply failed (disk) and rollback left files changed by another program. Restore transaction 0 from Recovery.", true),
                         ("earlier", "The interrupted application update could not be rolled back (app.bin). Close DCS Control and anything using its folder.", true), ("fine", "There is not enough space on the disk.", false) })
            {
                // A package whose installer script only fails with that line, behind the setup's own trailer.
                var release = Path.Combine(folder, name, "DcsControl"); Directory.CreateDirectory(Path.Combine(release, "files", "scripts"));
                File.WriteAllText(Path.Combine(release, "release-manifest.json"), "{}"); File.WriteAllText(Path.Combine(release, "files", "scripts", "installer.ps1"), "Write-Output '" + line + "'\r\nexit 1\r\n");
                var zip = Path.Combine(folder, name + ".zip"); File.Delete(zip); System.IO.Compression.ZipFile.CreateFromDirectory(Path.Combine(folder, name), zip);
                var package = File.ReadAllBytes(zip); var program = File.ReadAllBytes(stub); var exe = Path.Combine(folder, name + ".exe");
                File.WriteAllBytes(exe, [.. program, .. package, .. System.Security.Cryptography.SHA256.HashData(package), .. BitConverter.GetBytes((ulong)program.Length), .. BitConverter.GetBytes((ulong)package.Length), .. Encoding.ASCII.GetBytes("DCSCSFX1")]);
                File.Delete(log);
                var start = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true }; start.Environment["TMP"] = temp; start.Environment["TEMP"] = temp;
                foreach (var argument in new[] { "--quiet", "--no-launch", "--skip-prerequisites", "--destination", Path.Combine(folder, "never"), "--start-menu", temp, "--desktop", temp, "--uninstall-key", @"HKCU:\Software\DcsControlTests\none" }) start.ArgumentList.Add(argument);
                using var process = Process.Start(start)!; if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the setup timed out"); }
                var text = File.Exists(log) ? File.ReadAllText(log) : "no setup log";
                if (!text.Contains(line) && text.Contains("run the setup again")) { Skip("DCS or DCS Control runs on this PC, so the setup stops first"); return; }
                Require(process.ExitCode == 1 && text.Contains(line) && text.Contains(Unchanged) == !failed && text.Contains(Mixed) == failed, name + ": " + text);
            }
        });
        TestAlone("Setup: Windows' digital signature behind the package: the setup still finds it, and the uninstaller keeps its own", () =>
        {
            var stub = Path.Combine(workspace, "artifacts", "native", "setup", "DcsControlSetup.exe");
            if (!File.Exists(stub) || File.GetLastWriteTimeUtc(stub) < File.GetLastWriteTimeUtc(Path.Combine(workspace, "native", "setup", "setup.cpp")))
            { Skip("the setup is not built from this setup.cpp (scripts/build-setup.ps1)"); return; }
            var folder = Path.Combine(root, "setup-signed"); var temp = Path.Combine(folder, "temp"); Directory.CreateDirectory(temp);
            // Signing, as signtool does it: the certificate table behind everything, on a multiple of eight bytes, named in the header
            // together with a checksum. What is in it does not matter to the setup.
            static byte[] Sign(byte[] file, byte fill)
            {
                var at = (file.Length + 7) & ~7; var table = new byte[1408]; Array.Fill(table, fill); BitConverter.TryWriteBytes(table, table.Length);
                byte[] done = [.. file, .. new byte[at - file.Length], .. table]; var pe = BitConverter.ToInt32(done, 0x3C);
                BitConverter.TryWriteBytes(done.AsSpan(pe + 24 + 64), 0x12345678u); BitConverter.TryWriteBytes(done.AsSpan(pe + 168), at); BitConverter.TryWriteBytes(done.AsSpan(pe + 172), table.Length);
                return done;
            }
            static byte[] Header(byte[] file, bool entry) // without the checksum, and without the entry that names the table
            {
                var copy = (byte[])file.Clone(); var pe = BitConverter.ToInt32(copy, 0x3C); copy.AsSpan(pe + 24 + 64, 4).Clear(); if (entry) copy.AsSpan(pe + 168, 8).Clear();
                return copy;
            }
            const string Uninstall = @"Software\DcsControlTests\signed";
            try
            {
                foreach (var (name, extra, inner, outer) in new[] { ("plain", 0, false, false), ("signed", 3, true, true), ("signed-even", 0, true, true), ("only-outside", 5, false, true) })
                {
                    var destination = Path.Combine(folder, name + "-installed"); Directory.CreateDirectory(destination);
                    var release = Path.Combine(folder, name, "DcsControl"); Directory.CreateDirectory(Path.Combine(release, "files", "scripts"));
                    File.WriteAllText(Path.Combine(release, "release-manifest.json"), "{}"); File.WriteAllText(Path.Combine(release, "files", "scripts", "installer.ps1"), "Write-Output 'unpacked: " + name + "'\r\nexit 0\r\n");
                    var zip = Path.Combine(folder, name + ".zip"); File.Delete(zip); System.IO.Compression.ZipFile.CreateFromDirectory(Path.Combine(folder, name), zip);
                    // The trailer is 56 bytes, the program a multiple of eight: the ZIP's length decides how many zeros lie before the signature.
                    using (var file = System.IO.Compression.ZipFile.Open(zip, System.IO.Compression.ZipArchiveMode.Update)) file.Comment = new string('x', 8);
                    var bytes = new FileInfo(zip).Length; var wanted = (int)((extra - bytes % 8 + 8) % 8);
                    using (var file = System.IO.Compression.ZipFile.Open(zip, System.IO.Compression.ZipArchiveMode.Update)) file.Comment = new string('x', 8 + wanted);
                    var package = File.ReadAllBytes(zip); Require(package.Length % 8 == extra, "the fixture's length");
                    var alone = File.ReadAllBytes(stub); var program = inner ? Header(Sign(alone, 0x11), true) : alone;
                    byte[] setup = [.. program, .. package, .. System.Security.Cryptography.SHA256.HashData(package), .. BitConverter.GetBytes((ulong)program.Length), .. BitConverter.GetBytes((ulong)package.Length), .. Encoding.ASCII.GetBytes("DCSCSFX1")];
                    var exe = Path.Combine(folder, name + ".exe"); File.WriteAllBytes(exe, outer ? Sign(setup, 0x22) : setup);
                    var log = Path.Combine(temp, "DcsControl-Setup.log"); File.Delete(log);
                    var start = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true }; start.Environment["TMP"] = temp; start.Environment["TEMP"] = temp;
                    foreach (var argument in new[] { "--quiet", "--no-launch", "--skip-prerequisites", "--destination", destination, "--start-menu", temp, "--desktop", temp, "--uninstall-key", @"HKCU:\" + Uninstall }) start.ArgumentList.Add(argument);
                    using var process = Process.Start(start)!; if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the setup timed out"); }
                    var text = File.Exists(log) ? File.ReadAllText(log) : "no setup log";
                    if (text.Contains("run the setup again")) { Skip("DCS or DCS Control runs on this PC, so the setup stops first"); return; }
                    Require(process.ExitCode == 0 && text.Contains("unpacked: " + name), name + ": exit " + process.ExitCode + ": " + text);
                    var uninstaller = File.ReadAllBytes(Path.Combine(destination, "Uninstall DCS Control.exe"));
                    var expected = inner ? Header(Sign(alone, 0x11), false) : alone;
                    Require(uninstaller.AsSpan().SequenceEqual(expected), $"{name}: the uninstaller is the program with its own signature or none ({uninstaller.Length} of {expected.Length} bytes)");
                }
            }
            finally { Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(Uninstall, false); }
        });
        Test("Setup: deleting the settings needs Back to stock first; DCS's updater and server matter only when DCS is restored", () =>
        {
            var setup = File.ReadAllText(Path.Combine(workspace, "native", "setup", "setup.cpp")).Replace("\r\n", "\n");
            // Review 2026-11-29 #6: the ProgramData layer folder goes only through the app's Back to stock (its own checks).
            var uninstall = setup.IndexOf("void Uninstall(const Options& options, Progress& progress, bool restoreDcs, bool deleteState) {", StringComparison.Ordinal);
            var refuse = setup.IndexOf("if (deleteState && !restoreDcs) return fail(", StringComparison.Ordinal);
            var restoreRun = setup.IndexOf("L\" restore\") != 0)", StringComparison.Ordinal);
            var removal = setup.IndexOf("L\" -Action Uninstall -Destination \"", StringComparison.Ordinal);
            Require(uninstall > 0 && refuse > uninstall && refuse < restoreRun && refuse < removal, "refused before anything is restored or removed");
            Require(setup.Contains("const bool restore = Checked(kRestore) || (remove && !IsWindowVisible(Item(kRestore)));") && setup.Contains("if (g_ui.options.uninstall) CheckChoices();\n    const bool remove = Checked(kDelete);"),
                "the window's choices are brought in step, and deleting with nothing to restore still runs Back to stock");
            Require(setup.Contains("DCS Control's OpenXR layer folder could not be removed: ") && setup.Contains("L\"\\\\DcsControl-\" + name"), "a layer folder Back to stock could not remove is named in the result");
            // Audit 2026-12-12: Back to stock can be complete with originals not put back (a renamed DCS folder, a damaged record,
            // an options.lua replaced whole). Their saved copies are never deleted with the settings, and the result page says so.
            Require(setup.Contains("for (const wchar_t* pattern : {L\"\\\\*.original\", L\"\\\\baseline.json.damaged-*\", L\"\\\\*.replaced\"})")
                && setup.Contains("if (!HoldsOriginals(originals)) { DeleteTree(folder); continue; }\n            DeleteStateKeepingOriginals(folder);")
                && setup.Contains("_wcsicmp(name.c_str(), L\"originals\") == 0) continue;") && !setup.Contains("for (const std::wstring& folder : StateFolders()) DeleteTree(folder);")
                && setup.Contains("so their saved originals were kept: \") + keptOriginals"), "saved originals that were not put back survive the deletion of the settings");
            // Review 2026-11-29 #7: the setup cannot tell another install's updater or server from this DCS's.
            Require(setup.Contains("std::wstring DcsBusy(const std::wstring& then, bool binHelpers) {") && setup.Contains("if (!binHelpers) return std::wstring();")
                && setup.Contains("DcsBusy(L\"run the setup again\", false)") && setup.Contains("DcsBusy(L\"uninstall again\", restoreDcs)") && setup.Contains("DcsBusy(L\"continue\", restoring)"), "only an uninstall that restores DCS waits for them");
            var busy = setup[setup.IndexOf("std::wstring DcsBusy(", StringComparison.Ordinal)..];
            busy = busy[..busy.IndexOf("\n}\n", StringComparison.Ordinal)];
            Require(busy.IndexOf("Running(L\"DCS.exe\", DedicatedServer)", StringComparison.Ordinal) is > 0 and var game && game < busy.IndexOf("if (!binHelpers)", StringComparison.Ordinal) && busy.IndexOf("if (!binHelpers)", StringComparison.Ordinal) < busy.IndexOf("DCS_updater.exe", StringComparison.Ordinal), "DCS.exe itself always blocks");
            // GitHub #62: a DCS.exe started as a dedicated server is such a server.
            Require(busy.IndexOf("if (!binHelpers)", StringComparison.Ordinal) < busy.IndexOf("Running(L\"DCS.exe\"))", StringComparison.Ordinal), "a dedicated server only when DCS is restored");
        });
        Test("Release scripts: a local-only package is refused with -Sign and never signed; each upstream layer is described in one place", () =>
        {
            string Script(string name) => File.ReadAllText(Path.Combine(workspace, "scripts", name));
            var release = Script("build-release.ps1");
            // Refused before anything is checked, built or deleted.
            var refusal = release.IndexOf("if ($LocalOnly -and $Sign) { throw ", StringComparison.Ordinal);
            Require(refusal > 0 && refusal < release.IndexOf("check-contracts.ps1", StringComparison.Ordinal) && refusal < release.IndexOf("Remove-Item", StringComparison.Ordinal), "-LocalOnly with -Sign stops first");
            Require(release.Contains("Assert-BuildStampCurrent $component -AllowLocalOnly:$LocalOnly") && !release.Contains("Assert-BuildStampCurrent $component }"), "local-only stamps pass only with -LocalOnly");
            var signing = release.IndexOf("sign-release.ps1') -Files", StringComparison.Ordinal); var localBranch = release.IndexOf("if ($LocalOnly) {", StringComparison.Ordinal);
            Require(signing > 0 && release.LastIndexOf("sign-release.ps1') -Files", StringComparison.Ordinal) == signing && localBranch > 0 && localBranch < signing
                && release[localBranch..signing].Contains("} else {") && !release[localBranch..signing].Contains("sign-release"), "the only signing call is the branch a local-only build does not take");
            // A sources ZIP of an earlier build of this version would be compared with this checkout by the release test.
            Require(release.Contains("\"artifacts/release/DcsControl-$version-sources.zip\", \"artifacts/release/DcsControl-$version-sources.zip.sha256\")"), "an earlier build's sources ZIP goes with its signatures");
            Require(Script("package-sources.py").Contains("verify-release-archives.ps1"), "the sources ZIP is checked when it is made");
            // One description of a layer (pin, sources, scope, files left alone): the build that writes the checkout and the two
            // checks before a release cannot disagree on what it must be.
            var stamp = Script("build-stamp.ps1"); var layers = Script("layer-source.ps1");
            foreach (var (name, function) in new[] { ("build-ofxr-djules75.ps1", "Get-OfxrLayer"), ("build-quadviews.ps1", "Get-QuadViewsLayer"), ("cheeky-source.ps1", "Get-CheekyLayer") })
                Require(layers.Contains("function " + function + " {") && Script(name).Contains("= " + function) && Script(name).Contains("Sync-LayerSource $"), name + " takes the layer from layer-source.ps1");
            foreach (var name in new[] { "assert-components-current.ps1", "release-preflight.ps1" })
                Require(Script(name).Contains("foreach ($layer in Get-SourceLayers)") && Script(name).Contains("Get-LayerSourceDrift $layer"), name + " compares every layer's checkout with its sources");
            // Cheeky's build stamp covers scripts/build-upstream.ps1: a line changed there asks for a Cheeky rebuild before a release.
            Require(stamp.Contains("cheeky    = @('scripts/build-upstream.ps1', 'scripts/cheeky-source.ps1', 'scripts/layer-source.ps1', 'scripts/cheeky-stereo-runtime.py', 'native/cheeky/source')"), "the inputs of Cheeky's stamp");
        });
        // Three tests, each with a release folder of its own, so they run side by side: together they start PowerShell some fifty times.
        foreach (var part in new[] { "files", "flight matrix", "GitHub" })
            Test($"Release scripts: a signed release is uploaded only after test-release.ps1 -Publish passed for exactly those files ({part})", () =>
            {
                var script = Path.Combine(workspace, "scripts/upload-release.ps1"); var version = ProductInfo.Version;
                var folder = Path.Combine(root, "upload-release", part); Directory.CreateDirectory(folder);
                foreach (var name in new[] { $"DcsControl-{version}-Setup.exe", $"DcsControl-{version}-win-x64.zip" })
                    foreach (var side in new[] { "", ".sha256", ".sig" }) File.WriteAllText(Path.Combine(folder, name + side), "fixture " + name + side);
                // The release ZIP holds the two files the flight matrix must have flown.
                void Zip(string comment)
                {
                    using var zip = new ZipArchive(File.Create(Path.Combine(folder, $"DcsControl-{version}-win-x64.zip")), ZipArchiveMode.Create); zip.Comment = comment;
                    foreach (var (entry, text) in new[] { ("DcsVr.Core.dll", "core"), ("components/dcsqvcull/DcsQvCullPayload.dll", "payload") })
                        using (var writer = new StreamWriter(zip.CreateEntry($"DcsControl-{version}-win-x64/files/{entry}").Open())) writer.Write(text);
                }
                Zip("first");
                string coreHash = Hashing.BytesSha256("core"u8).ToLowerInvariant(), payloadHash = Hashing.BytesSha256("payload"u8).ToLowerInvariant();
                // Overnight review 2026-12-01: the sources ZIP is required, and only a -Sign build's files are uploaded.
                foreach (var side in new[] { "", ".sha256" }) File.WriteAllText(Path.Combine(folder, $"DcsControl-{version}-sources.zip" + side), "fixture sources" + side);
                void Built(bool signed) => File.WriteAllText(Path.Combine(folder, $"DcsControl-{version}-build.json"),
                    $"{{\"version\":\"{version}\",\"signedRelease\":{(signed ? "true" : "false")},\"zipSha256\":\"{Hashing.FileSha256(Path.Combine(folder, $"DcsControl-{version}-win-x64.zip")).ToLowerInvariant()}\",\"setupSha256\":\"{Hashing.FileSha256(Path.Combine(folder, $"DcsControl-{version}-Setup.exe")).ToLowerInvariant()}\"}}");
                Built(true);
                // The tested commit: the local tag's when this checkout has the version's tag (the script checks it), else any.
                var tagCommit = "";
                try
                {
                    using var git = Process.Start(new ProcessStartInfo("git") { ArgumentList = { "-C", workspace, "rev-parse", "--verify", "--quiet", $"refs/tags/v{version}^{{commit}}" }, UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true })!;
                    tagCommit = git.StandardOutput.ReadToEnd().Trim(); git.WaitForExit();
                }
                catch (System.ComponentModel.Win32Exception) { }
                var commit = tagCommit.Length >= 40 ? tagCommit : new string('a', 40);
                string Fixture(string name, string text) { var path = Path.Combine(folder, name); File.WriteAllText(path, text); return path; }
                var passingSuite = Fixture("suite-pass.json", "{\"total\":10,\"passed\":9,\"failed\":[],\"requireAll\":false,\"skipped\":[{\"test\":\"Lua actual DCS parse and patch without writing\",\"reason\":\"opt-in\"}]}");
                var failingSuite = Fixture("suite-fail.json", "{\"total\":10,\"passed\":9,\"failed\":[\"Broken test\"],\"requireAll\":false,\"skipped\":[]}");
                var onlySuite = Fixture("suite-only.json", "{\"total\":3,\"only\":\"Release\",\"passed\":3,\"failed\":[],\"requireAll\":false,\"skipped\":[]}");
                var notes = Fixture("notes.md", $"# {version.Replace('-', ' ')}\n\n## Compatibility\n");
                var oldNotes = Fixture("notes-old.md", "# 0.0.1 preview\n");
                var scenes = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(workspace, "tools/release-matrix/matrix.json")))!["scenes"]!.AsArray().Select(s => (string)s!["id"]!).ToArray();
                string Matrix(string name, string cli, bool partial, string? verdict, string created = "2026-11-29T10:00:00", string? core = null, string group = "matrix", bool baseline = true, string? payload = null, string payloadFrom = "installed by the package")
                {
                    var run = Directory.CreateDirectory(Path.Combine(folder, group, name)).FullName;
                    var extra = $",\"coreSha256\":\"{core ?? coreHash}\",\"payloadSha256\":\"{payload ?? payloadHash}\",\"payloadFrom\":\"{payloadFrom}\"";
                    File.WriteAllText(Path.Combine(run, "results.json"), $"{{\"schema\":1,\"partial\":{(partial ? "true" : "false")},\"created\":\"{created}\",\"package\":{{\"cliVersion\":\"DCS Control {cli}\"{extra}}},\"scenes\":[{string.Join(",", scenes.Select(s => $"{{\"id\":\"{s}\",\"status\":\"ok\"}}"))}]}}");
                    if (verdict is not null) File.WriteAllText(Path.Combine(run, "GATE.json"), $"{{\"verdict\":\"{verdict}\",\"flags\":0,\"baseline\":{(baseline ? "{\"label\":\"previous\",\"cliVersion\":\"DCS Control 0.0.1-preview\",\"created\":\"2026-11-01T10:00:00\",\"partial\":false,\"scenes\":[" + string.Join(",", scenes.Select(s => $"\"{s}\"")) + "]}" : "null")}}}");
                    return Path.Combine(run, "results.json");
                }
                var matrixPass = Matrix("pass", version, false, "pass"); var matrixFail = Matrix("fail", version, false, "fail");
                var matrixPartial = Matrix("partial", version, true, "pass"); var matrixOther = Matrix("other", "0.0.1-preview", false, "pass");
                // The tag here and on origin come from the fixture too: by default both at the tested commit.
                string GitHub(string name, string releases, string assets = "{}", string? tags = null) =>
                    Fixture(name, $"{{\"releases\":[{releases}],\"assets\":{assets},{tags ?? $"\"localTags\":{{\"v{version}\":\"{commit}\"}},\"remoteTags\":{{\"v{version}\":\"{commit}\"}}"}}}");
                var thisRelease = $"{{\"tagName\":\"v{version}\",\"isDraft\":true}}";
                var ghOlder = GitHub("gh-older.json", $"{{\"tagName\":\"v0.0.1-preview\",\"isDraft\":false}},{{\"tagName\":\"v{version}\",\"isDraft\":false}}");
                var ghNewer = GitHub("gh-newer.json", "{\"tagName\":\"v99.0.0-preview\",\"isDraft\":false}");
                var ghDraft = GitHub("gh-draft.json", "{\"tagName\":\"v99.0.0-preview\",\"isDraft\":true}," + thisRelease);
                var ghAssets = GitHub("gh-assets.json", "{\"tagName\":\"v0.0.1-preview\",\"isDraft\":false}," + thisRelease, $"{{\"v{version}\":[\"DcsControl-{version}-Setup.exe\",\"DcsControl-{version}-old-build.zip\"]}}");
                var ghAssetsPublished = GitHub("gh-assets-published.json", $"{{\"tagName\":\"v{version}\",\"isDraft\":false}}", $"{{\"v{version}\":[\"DcsControl-{version}-Setup.exe\"]}}");
                (int Exit, string Output)? Run(params string[] flags)
                {
                    ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
                    foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, "-ReleaseFolder", folder }.Concat(flags)) start.ArgumentList.Add(argument);
                    try
                    {
                        using var run = Process.Start(start)!; var error = run.StandardError.ReadToEndAsync(); var output = run.StandardOutput.ReadToEnd();
                        run.WaitForExit(); return (run.ExitCode, output + error.Result);
                    }
                    catch (System.ComponentModel.Win32Exception) { return null; }
                }
                (int Exit, string Output) Check(params string[] extra) => Run(new[] { "-CheckOnly" }.Concat(extra.Contains("-ReleaseNotes") ? [] : new[] { "-ReleaseNotes", notes }).Concat(extra.Contains("-MatrixResults") ? [] : new[] { "-MatrixResults", matrixPass }).Concat(extra).ToArray())!.Value;
                (int Exit, string Output)? RunRecord(string? suite = null, string? recordCommit = null, string? manifest = null) =>
                    Run(new[] { "-RecordTested", "-NeuralCases", "2", "-Commit", recordCommit ?? commit, "-ManifestCommit", manifest ?? recordCommit ?? commit }.Concat(suite is null ? [] : new[] { "-SuiteResult", suite }).ToArray());
                bool Record(string? suite = null, string? recordCommit = null, string? manifest = null) => RunRecord(suite, recordCommit, manifest) is { Exit: 0 };
                if (part != "files")
                {
                    if (RunRecord(passingSuite) is not { } ready) { Skip("pwsh is not on PATH"); return; }
                    Require(ready.Exit == 0, "the files are recorded as tested: " + ready.Output);
                }
                if (part == "files")
                {
                    // test-release.ps1 takes back an earlier record when it starts and writes one only as its last step, with -Publish.
                    var release = File.ReadAllText(Path.Combine(workspace, "scripts/test-release.ps1"));
                    var cleared = release.IndexOf("Remove-Item -LiteralPath $testedStamp", StringComparison.Ordinal); var recorded = release.IndexOf("if($Publish){ & (Join-Path $PSScriptRoot 'upload-release.ps1') -RecordTested -SuiteResult $suiteResult -NeuralCases $result.neuralDeploymentCases }", StringComparison.Ordinal);
                    Require(cleared > 0 && cleared < release.IndexOf("pilot-settings.ps1') -Action Record", StringComparison.Ordinal) && recorded > release.IndexOf("'result.json'", StringComparison.Ordinal)
                        && release.LastIndexOf("-RecordTested", StringComparison.Ordinal) == release.IndexOf("-RecordTested", StringComparison.Ordinal), "cleared first, recorded last and only with -Publish");
                    // Every -Publish run runs the C# suite (with -NeuralRuntime also --require-all), before the package is checked.
                    var suiteRun = release.IndexOf("if($Publish -or $NeuralRuntime){", StringComparison.Ordinal);
                    Require(suiteRun > 0 && suiteRun < release.IndexOf("app-verify --source", StringComparison.Ordinal) && release.Contains("if($NeuralRuntime){ $suiteArgs+='--require-all' }") && release.Contains("'--result',$suiteResult"), "the suite runs with -Publish, --require-all only with the runtime");
                    Require(!File.ReadAllText(script).Contains("@published --clobber", StringComparison.Ordinal), "assets are replaced only with -Replace");
                    if (Run("-CheckOnly") is not { } untested) { Skip("pwsh is not on PATH"); return; }
                    Require(untested.Exit != 0 && untested.Output.Contains("No passing scripts/test-release.ps1 -Publish run", StringComparison.Ordinal), "no record, no upload: " + untested.Output);
                    Require(Record(passingSuite) && Check() is var tested && tested.Exit == 0 && tested.Output.Contains("are the ones test-release.ps1 -Publish passed", StringComparison.Ordinal)
                        && tested.Output.Contains("9 of 10 passed, 1 skipped", StringComparison.Ordinal) && tested.Output.Contains("SKIP Lua actual DCS parse and patch without writing: opt-in", StringComparison.Ordinal), "the files tested pass, skips listed");
                    Zip("rebuilt");
                    Require(Check() is { } rebuilt && rebuilt.Exit != 0 && rebuilt.Output.Contains($"DcsControl-{version}-win-x64.zip", StringComparison.Ordinal) && rebuilt.Output.Contains("Changed since", StringComparison.Ordinal), "a file changed since the test stops it");
                    Built(true);
                    Require(Record(passingSuite) && Check() is { Exit: 0 }, "tested again, it passes");
                    // Overnight review 2026-12-01: a build without -Sign (signed by hand afterwards) and a build record of other files stop it.
                    Built(false);
                    Require(Check() is var devBuild && devBuild.Exit != 0 && devBuild.Output.Contains("not built with build-release.ps1 -Sign", StringComparison.Ordinal), "a developer build is never uploaded: " + devBuild.Output);
                    var builtRecord = Path.Combine(folder, $"DcsControl-{version}-build.json");
                    File.WriteAllText(builtRecord, File.ReadAllText(builtRecord).Replace("\"signedRelease\":false", "\"signedRelease\":true").Replace("\"zipSha256\":\"", "\"zipSha256\":\"0"));
                    Require(Check() is var otherFiles && otherFiles.Exit != 0 && otherFiles.Output.Contains("is not the one build-release.ps1 -Sign made", StringComparison.Ordinal), "a build record of other files stops it: " + otherFiles.Output);
                    File.Delete(builtRecord);
                    Require(Check() is var noRecord && noRecord.Exit != 0 && noRecord.Output.Contains("No build record", StringComparison.Ordinal), "no build record stops it: " + noRecord.Output);
                    Built(true);
                    File.Move(Path.Combine(folder, $"DcsControl-{version}-sources.zip"), Path.Combine(folder, "sources.zip.away"));
                    Require(Check() is var noSources && noSources.Exit != 0 && noSources.Output.Contains($"Missing release file: DcsControl-{version}-sources.zip", StringComparison.Ordinal), "a release without its sources ZIP stops it: " + noSources.Output);
                    File.Move(Path.Combine(folder, "sources.zip.away"), Path.Combine(folder, $"DcsControl-{version}-sources.zip"));
                    Require(Check() is { Exit: 0 }, "a -Sign build with its sources ZIP passes");
                    // The record's commit and suite.
                    Require(Record() && Check() is var noSuite && noSuite.Exit != 0 && noSuite.Output.Contains("no C# suite result", StringComparison.Ordinal), "a record without the suite stops it");
                    Require(Record(failingSuite) && Check() is var failing && failing.Exit != 0 && failing.Output.Contains("The C# suite failed in the release test: Broken test", StringComparison.Ordinal), "a failed test stops it");
                    Require(Record(onlySuite) && Check() is var onlyRun && onlyRun.Exit != 0 && onlyRun.Output.Contains("ran only part of its tests", StringComparison.Ordinal), "a run of part of the suite stops it");
                    Require(Record(passingSuite, commit + "-dirty") && Check() is var dirty && dirty.Exit != 0 && dirty.Output.Contains("uncommitted changes", StringComparison.Ordinal), "a dirty tree stops it");
                    Require(Record(passingSuite, commit, new string('b', 40)) && Check() is var other && other.Exit != 0 && other.Output.Contains("release-manifest.json", StringComparison.Ordinal), "another commit's package stops it");
                    Require(Record(passingSuite) && Check() is { Exit: 0 }, "back to a good record");
                    File.Delete(Path.Combine(folder, $"DcsControl-{version}-Setup.exe.sig"));
                    Require(Check() is { } unsigned && unsigned.Exit != 0 && unsigned.Output.Contains("Missing release file", StringComparison.Ordinal), "an unsigned setup is never uploaded");
                }
                else if (part == "flight matrix")
                {
                    // The notes heading and the flight matrix.
                    Require(Check("-ReleaseNotes", oldNotes) is var oldHeading && oldHeading.Exit != 0 && oldHeading.Output.Contains("not this version", StringComparison.Ordinal), "notes of another version stop it: " + oldHeading.Output);
                    Require(Check("-MatrixResults", matrixOther) is var noMatrix && noMatrix.Exit != 0 && noMatrix.Output.Contains($"No release flight matrix run of {version}", StringComparison.Ordinal), "a matrix of another version does not count: " + noMatrix.Output);
                    Require(Check("-MatrixResults", matrixFail) is var failedGate && failedGate.Exit != 0 && failedGate.Output.Contains("did not pass", StringComparison.Ordinal), "a failed gate stops it");
                    Require(Check("-MatrixResults", matrixPartial) is var partial && partial.Exit != 0 && partial.Output.Contains("partial", StringComparison.Ordinal), "a partial matrix stops it");
                    Require(Check("-MatrixResults", matrixOther, "-MatrixWaiver", "no headset this week") is var waived && waived.Exit == 0 && waived.Output.Contains("no headset this week", StringComparison.Ordinal), "a waiver is said, not silent");
                    // Overnight review 2026-12-01: a run without -Baseline, or with an engine payload the package did not install, stops it.
                    var matrixNoBaseline = Matrix("no-baseline", version, false, "pass", baseline: false);
                    Require(Check("-MatrixResults", matrixNoBaseline) is var noBaseline && noBaseline.Exit != 0 && noBaseline.Output.Contains("without -Baseline", StringComparison.Ordinal), "a run without a baseline stops it: " + noBaseline.Output);
                    Require(Check("-MatrixResults", matrixNoBaseline, "-MatrixWaiver", "first matrix") is var waivedBaseline && waivedBaseline.Exit == 0 && waivedBaseline.Output.Contains("first matrix", StringComparison.Ordinal), "a waiver lets a run without a baseline");
                    // A GATE.json from an older compare-matrix.ps1 does not say which scenes its baseline measured: compare again.
                    var oldGate = Matrix("old-gate", version, false, "pass"); var oldGateJson = Path.Combine(Path.GetDirectoryName(oldGate)!, "GATE.json");
                    File.WriteAllText(oldGateJson, "{\"verdict\":\"pass\",\"flags\":0,\"baseline\":{\"label\":\"previous\"}}");
                    Require(Check("-MatrixResults", oldGate) is var oldBase && oldBase.Exit != 0 && oldBase.Output.Contains("compare-matrix.ps1 again", StringComparison.Ordinal), "a baseline of unknown scenes stops it: " + oldBase.Output);
                    var matrixGivenPayload = Matrix("given-payload", version, false, "pass", payload: new string('f', 64), payloadFrom: "given (-Payload)");
                    Require(Check("-MatrixResults", matrixGivenPayload) is var givenPayload && givenPayload.Exit != 0 && givenPayload.Output.Contains("did not install", StringComparison.Ordinal), "a run with a given payload stops it: " + givenPayload.Output);
                    // Review 2026-11-29 #2: the newest complete run decides, and it must have flown this package's DcsVr.Core.dll.
                    var olderPass = Matrix("a-older-pass", version, false, "pass", "2026-11-28T10:00:00", group: "runs-newest-fails");
                    Matrix("b-newer-fail", version, false, "fail", "2026-11-29T10:00:00", group: "runs-newest-fails");
                    Require(Check("-MatrixResults", Path.GetDirectoryName(Path.GetDirectoryName(olderPass))!) is var newestFails && newestFails.Exit != 0 && newestFails.Output.Contains("newest complete run", StringComparison.Ordinal) && newestFails.Output.Contains("b-newer-fail", StringComparison.Ordinal), "an older pass does not outvote a newer failure: " + newestFails.Output);
                    // Across a year end: ordered by time, not by how the time reads as text (ConvertFrom-Json makes it a DateTime).
                    Matrix("a-older-fail", version, false, "fail", "2026-12-31T10:00:00", group: "runs-newest-passes");
                    var newestPass = Matrix("b-newer-pass", version, false, "pass", "2027-01-02T10:00:00", group: "runs-newest-passes");
                    Matrix("c-newest-partial", version, true, "fail", "2027-01-03T10:00:00", group: "runs-newest-passes");
                    Require(Check("-MatrixResults", Path.GetDirectoryName(Path.GetDirectoryName(newestPass))!) is var newestPasses && newestPasses.Exit == 0 && newestPasses.Output.Contains("b-newer-pass", StringComparison.Ordinal), "a newer pass after a failure counts; a partial run decides nothing: " + newestPasses.Output);
                    var flewThis = Matrix("flew-this", version, false, "pass", core: coreHash); var flewOther = Matrix("flew-other", version, false, "pass", core: new string('e', 64));
                    Require(Check("-MatrixResults", flewThis) is { Exit: 0 }, "the matrix flew this build");
                    Require(Check("-MatrixResults", flewOther) is var otherBuild && otherBuild.Exit != 0 && otherBuild.Output.Contains("flew another build", StringComparison.Ordinal), "a matrix of another build stops it: " + otherBuild.Output);
                    Require(Check("-MatrixResults", flewOther, "-MatrixWaiver", "core rebuilt for a typo") is var waivedCore && waivedCore.Exit == 0 && waivedCore.Output.Contains("flew another build", StringComparison.Ordinal) && waivedCore.Output.Contains("core rebuilt for a typo", StringComparison.Ordinal), "a waiver lets it, and says both: " + waivedCore.Output);
                }
                else if (part == "GitHub")
                {
                    // The tag, the published releases and the release's assets.
                    Require(Check("-Tag", "v0.0.1-preview", "-GitHubFixture", ghOlder) is var wrongTag && wrongTag.Exit != 0 && wrongTag.Output.Contains($"not this version's: v{version}", StringComparison.Ordinal), "another version's tag stops it: " + wrongTag.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghOlder) is var older && older.Exit == 0 && older.Output.Contains("has no files yet", StringComparison.Ordinal), "newer than every published release, this one empty: " + older.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghNewer) is var newer && newer.Exit != 0 && newer.Output.Contains("is not newer than the published release v99.0.0-preview", StringComparison.Ordinal), "an older version than a published release stops it: " + newer.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghDraft) is { Exit: 0 }, "a draft is not published");
                    // Overnight review 2026-12-01: the updater's version rules (an earlier pre-release of the same number is older; a tag
                    // the updater cannot read is not a release).
                    var shortVersion = version.Split('-')[0];
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", GitHub("gh-alpha.json", $"{{\"tagName\":\"v{shortVersion}-alpha\",\"isDraft\":false}},{{\"tagName\":\"v1.2.3.4\",\"isDraft\":false}}," + thisRelease)) is var alpha && alpha.Exit == 0,
                        "an earlier pre-release of the same number is older, a four-part tag is ignored: " + alpha.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghAssets) is var assets && assets.Exit != 0 && assets.Output.Contains("already has 2 file(s)", StringComparison.Ordinal), "existing assets stop it: " + assets.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghAssets, "-Replace") is var replace && replace.Exit == 0 && replace.Output.Contains("will be replaced", StringComparison.Ordinal)
                        && replace.Output.Contains($"1 not published here deleted: DcsControl-{version}-old-build.zip", StringComparison.Ordinal), "-Replace replaces them and names the stale one: " + replace.Output);
                    // Review 2026-11-29 #3: a published release is not replaced in place without a second switch; stale assets go, after the upload.
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghAssetsPublished, "-Replace") is var live && live.Exit != 0 && live.Output.Contains("already published", StringComparison.Ordinal) && live.Output.Contains("-ReplacePublished", StringComparison.Ordinal), "-Replace alone never touches a published release: " + live.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", ghAssetsPublished, "-Replace", "-ReplacePublished") is { Exit: 0 }, "-ReplacePublished lets it");
                    var upload = Run("-ReleaseNotes", notes, "-MatrixResults", matrixPass, "-Tag", $"v{version}", "-GitHubFixture", ghAssets, "-Replace")!.Value;
                    Require(upload.Exit == 0
                        && upload.Output.IndexOf($"gh (fixture, not run): release upload v{version} ", StringComparison.Ordinal) is var uploadAt and >= 0 && upload.Output.Contains("--clobber", StringComparison.Ordinal)
                        && upload.Output.IndexOf($"gh (fixture, not run): release delete-asset v{version} DcsControl-{version}-old-build.zip --yes", StringComparison.Ordinal) > uploadAt
                        && !upload.Output.Contains($"delete-asset v{version} DcsControl-{version}-Setup.exe", StringComparison.Ordinal) && upload.Output.Contains("still a draft", StringComparison.Ordinal), "upload first, then the stale asset goes; the draft stays a draft: " + upload.Output);
                    // Review 2026-11-29 #4: the tag here and on origin.
                    string Tags(string? local, string? remote) => $"\"localTags\":{{{(local is null ? "" : $"\"v{version}\":\"{local}\"")}}},\"remoteTags\":{{{(remote is null ? "" : $"\"v{version}\":\"{remote}\"")}}}";
                    var other40 = new string('d', 40);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", GitHub("gh-tag-remote-moved.json", thisRelease, tags: Tags(commit, other40))) is var remoteMoved && remoteMoved.Exit != 0 && remoteMoved.Output.Contains("on origin points at " + other40, StringComparison.Ordinal), "a tag on origin at another commit stops it: " + remoteMoved.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", GitHub("gh-tag-none.json", thisRelease, tags: Tags(null, null))) is var noTag && noTag.Exit != 0 && noTag.Output.Contains("no tag", StringComparison.Ordinal), "no tag anywhere stops it: " + noTag.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", GitHub("gh-tag-remote-only.json", thisRelease, tags: Tags(null, commit))) is var remoteOnly && remoteOnly.Exit == 0 && remoteOnly.Output.Contains("No local tag", StringComparison.Ordinal), "the tag on origin alone is enough: " + remoteOnly.Output);
                    Require(Check("-Tag", $"v{version}", "-GitHubFixture", GitHub("gh-tag-local-only.json", thisRelease, tags: Tags(commit, null))) is var localOnly && localOnly.Exit == 0 && localOnly.Output.Contains("not on origin yet", StringComparison.Ordinal), "a tag not pushed yet is said: " + localOnly.Output);
                    Require(Record(passingSuite, new string('c', 40)) && Check("-Tag", $"v{version}", "-GitHubFixture", ghOlder) is var moved && moved.Exit != 0 && moved.Output.Contains("not at the tested commit", StringComparison.Ordinal), "a local tag at another commit stops it");
                    Require(Record(passingSuite), "back to the tested commit");
                }
                else throw new Exception("no cases for " + part);
            });
        Test("Published archives: a vendor runtime, the Sboys archive, a test fixture or an upstream binary in a ZIP stops the check", () =>
        {
            // scripts/verify-release-archives.ps1 reads every entry's name before anything else: one bad name is enough.
            var script = Path.Combine(workspace, "scripts", "verify-release-archives.ps1"); var version = ProductInfo.Version;
            (int Exit, string Output)? Check(string name, string? releaseEntry, string? sourcesEntry)
            {
                var folder = Path.Combine(root, "archive-names", name); Directory.CreateDirectory(folder);
                void Zip(string file, params string[] entries)
                {
                    using (var zip = System.IO.Compression.ZipFile.Open(Path.Combine(folder, file), System.IO.Compression.ZipArchiveMode.Create))
                        foreach (var entry in entries) { using var stream = zip.CreateEntry(entry).Open(); stream.Write("fixture"u8); }
                    File.WriteAllText(Path.Combine(folder, file + ".sha256"), Hashing.FileSha256(Path.Combine(folder, file)).ToLowerInvariant() + "\n");
                }
                Zip($"DcsControl-{version}-win-x64.zip", releaseEntry ?? $"DcsControl-{version}-win-x64/files/readme.txt");
                if (sourcesEntry is not null) Zip($"DcsControl-{version}-sources.zip", "manager/README.md", sourcesEntry);
                File.WriteAllText(Path.Combine(folder, $"DcsControl-{version}-Setup.exe"), "not a setup");
                ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
                foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, "-ReleaseFolder", folder }) start.ArgumentList.Add(argument);
                try
                {
                    using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
                    process.WaitForExit(); return (process.ExitCode, output + error.Result);
                }
                catch (System.ComponentModel.Win32Exception) { return null; }
            }
            var cases = new (string Name, string? Release, string? Sources, string Says)[]
            {
                ("dlss5", $"DcsControl-{version}-win-x64/files/components/cheeky/CheekyFoveatedDLSS/nvngx_dlssnr.dll", null, "vendor runtime"),
                ("optical-flow", $"DcsControl-{version}-win-x64/files/packages/nvofapi64.dll", null, "vendor runtime"),
                ("sboys", $"DcsControl-{version}-win-x64/files/packages/CustomHeadset-1.3.0-Pimax-UI.zip", null, "Sboys driver archive"),
                ("fixture", $"DcsControl-{version}-win-x64/files/docs/interface-fixture/state/draft.json", null, "test fixture"),
                ("upstream-binary", null, "upstream/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "built binary in an upstream tree"),
                ("sources-dlss5", null, "manager/artifacts/nvngx_dlssnr.dll", "vendor runtime"),
            };
            foreach (var (name, release, sources, says) in cases)
            {
                if (Check(name, release, sources) is not { } run) { Skip("PowerShell 7 (pwsh) is not on PATH"); return; }
                Require(run.Exit != 0 && run.Output.Contains(says, StringComparison.Ordinal), name + ": " + run.Output.Trim());
            }
            // The same archives without the bad name get past the names (and stop later, at the fixture's setup, which is none).
            Require(Check("clean", null, null) is { } clean && clean.Exit != 0 && !clean.Output.Contains("must not be distributed", StringComparison.Ordinal) && clean.Output.Contains("setup", StringComparison.OrdinalIgnoreCase), "a clean ZIP is not refused for a name");
        });
        Test("Published archives: a personal-data allow entry for a repository path covers its copy under files/ in the release ZIP", () =>
        {
            var script = Path.Combine(workspace, "scripts", "verify-release-archives.ps1"); var version = ProductInfo.Version;
            (int Exit, string Output)? Check(string name, string docPath)
            {
                var folder = Path.Combine(root, "archive-allow", name); Directory.CreateDirectory(folder);
                var patterns = Path.Combine(folder, "personal-data.txt");
                File.WriteAllText(patterns, "pattern fixture-word \\bxyzzyfixture\\b\nallow fixture-word docs/ALLOWED.md\n");
                var zipPath = Path.Combine(folder, $"DcsControl-{version}-win-x64.zip");
                using (var zip = System.IO.Compression.ZipFile.Open(zipPath, System.IO.Compression.ZipArchiveMode.Create))
                using (var stream = zip.CreateEntry($"DcsControl-{version}-win-x64/files/{docPath}").Open()) stream.Write("a doc naming xyzzyfixture"u8);
                File.WriteAllText(zipPath + ".sha256", Hashing.FileSha256(zipPath).ToLowerInvariant() + "\n");
                File.WriteAllText(Path.Combine(folder, $"DcsControl-{version}-Setup.exe"), "not a setup");
                ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
                foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, "-ReleaseFolder", folder }) start.ArgumentList.Add(argument);
                start.Environment["DCSC_PERSONAL_PATTERNS"] = patterns;
                try
                {
                    using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
                    process.WaitForExit(); return (process.ExitCode, output + error.Result);
                }
                catch (System.ComponentModel.Win32Exception) { return null; }
            }
            if (Check("allowed", "docs/ALLOWED.md") is not { } allowed) { Skip("PowerShell 7 (pwsh) is not on PATH"); return; }
            // Allowed: past the personal-data check, stopped later at the fixture's setup (which is none).
            Require(allowed.Exit != 0 && !allowed.Output.Contains("holds personal data", StringComparison.Ordinal) && allowed.Output.Contains("setup", StringComparison.OrdinalIgnoreCase), "allowed: " + allowed.Output.Trim());
            Require(Check("other", "docs/OTHER.md") is { } other && other.Exit != 0 && other.Output.Contains("holds personal data", StringComparison.Ordinal), "another file is still refused");
        });
        Test("The release test's check of the pilot's own DCS settings fails on a change, and only warns when DCS ran meanwhile", () =>
        {
            var script = Path.Combine(workspace, "scripts/pilot-settings.ps1");
            Require(File.ReadAllText(Path.Combine(workspace, "scripts/test-release.ps1")) is var release && release.Contains("pilot-settings.ps1') -Action Record", StringComparison.Ordinal)
                && release.Contains("pilot-settings.ps1') -Action Compare", StringComparison.Ordinal), "The release test records and compares");
            (int Exit, string Output)? Run(string name, string action, string process = "DcsControlTestNoSuchProcess")
            {
                ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
                // The warnings and the returned object as one line of JSON each (the fixture's paths have no quote in them).
                var command = $"& '{script}' -Action {action} -State '{Path.Combine(root, "pilot-settings", name, "state.json")}' -ConfigFolder '{Path.Combine(root, "pilot-settings", name, "DCS/Config")}' -ProcessName '{process}' 3>&1 | ForEach-Object {{ if ($_ -is [System.Management.Automation.WarningRecord]) {{ $_.Message }} else {{ $_ | ConvertTo-Json -Depth 4 -Compress }} }}";
                foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command }) start.ArgumentList.Add(argument);
                try
                {
                    using var run = Process.Start(start)!; var error = run.StandardError.ReadToEndAsync(); var output = run.StandardOutput.ReadToEnd();
                    run.WaitForExit(); return (run.ExitCode, output + error.Result);
                }
                catch (System.ComponentModel.Win32Exception) { return null; }
            }
            string Fixture(string name) { Make($"pilot-settings/{name}/DCS/Config/autoexec.cfg", "options.graphics.maxfps = 180"); return Make($"pilot-settings/{name}/DCS/Config/options.lua", Lua); }
            // Nothing changed: both files are reported unchanged.
            Fixture("same");
            if (Run("same", "Record") is not { } recorded) { Skip("PowerShell 7 (pwsh) is not on PATH"); return; }
            Require(recorded.Exit == 0 && File.ReadAllText(Path.Combine(root, "pilot-settings/same/state.json")).Contains("\"dcsRunning\": false", StringComparison.Ordinal), "Record: " + recorded.Output);
            Require(Run("same", "Compare") is { Exit: 0 } same && same.Output.Contains("\"dcsRan\":false", StringComparison.Ordinal) && same.Output.Contains("options.lua", StringComparison.Ordinal) && same.Output.Contains("autoexec.cfg", StringComparison.Ordinal)
                && same.Output.Contains("\"changed\":[]", StringComparison.Ordinal), "Unchanged passes");
            // Changed with no DCS anywhere: the test changed the pilot's file, which fails. A removed file fails the same way.
            var changed = Fixture("changed"); Run("changed", "Record"); File.AppendAllText(changed, "\n-- written by a test");
            Require(Run("changed", "Compare") is { } failed && failed.Exit != 0 && failed.Output.Contains("changed during the release test", StringComparison.Ordinal) && failed.Output.Contains("options.lua", StringComparison.Ordinal), "A change without DCS fails");
            var removed = Fixture("removed"); Run("removed", "Record"); File.Delete(removed);
            Require(Run("removed", "Compare") is { } gone && gone.Exit != 0, "A removed file fails");
            // Changed while DCS wrote its log since the run began: DCS rewrites options.lua, so a warning.
            var flown = Fixture("flown"); Run("flown", "Record"); File.AppendAllText(flown, "\n-- written by DCS"); Make("pilot-settings/flown/DCS/Logs/dcs.log", "=== Log opened");
            Require(Run("flown", "Compare") is { Exit: 0 } warned && warned.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal) && warned.Output.Contains("\"dcsRan\":true", StringComparison.Ordinal), "A change with DCS's log written since only warns");
            // A dcs.log from before the run is no DCS.
            var old = Fixture("old-log"); File.SetLastWriteTimeUtc(Make("pilot-settings/old-log/DCS/Logs/dcs.log", "=== Log opened"), DateTime.UtcNow.AddHours(-1)); Run("old-log", "Record"); File.AppendAllText(old, "\n-- written by a test");
            Require(Run("old-log", "Compare") is { } stale && stale.Exit != 0, "An older dcs.log does not excuse a change");
            // A DCS running when the run began, or when it ends (this test's own process stands in for it).
            var self = Process.GetCurrentProcess().ProcessName;
            var running = Fixture("running"); Run("running", "Record", self); File.AppendAllText(running, "\n-- written by DCS");
            Require(Run("running", "Compare") is { Exit: 0 } atStart && atStart.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal), "A DCS running at the start only warns");
            var later = Fixture("later"); Run("later", "Record"); File.AppendAllText(later, "\n-- written by DCS");
            Require(Run("later", "Compare", self) is { Exit: 0 } atEnd && atEnd.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal), "A DCS running at the end only warns");
        });
        Test("Release notes: the section of the running version, from its heading to the next", () =>
        {
            var notes = "# 0.5.7 preview\r\n\r\n**New** in 0.5.7.\r\n- one\r\n\r\n# 0.5.6 preview\n\nSix.\n- a\n  - b\n\n# 0.5.5 preview\n\nFive.\n";
            Require(Updates.ReleaseNotesSection(notes, "0.5.7-preview") == "**New** in 0.5.7.\n- one" && Updates.ReleaseNotesSection(notes, "0.5.6-preview") == "Six.\n- a\n  - b");
            Require(Updates.ReleaseNotesSection(notes, "0.5.5-preview") == "Five." && Updates.ReleaseNotesSection(notes, "0.5.4-preview") is null && Updates.ReleaseNotesSection(notes, "garbage") is null);
            Require(Updates.ReleaseNotesSection("# 0.7.8 preview.2\n\nHot.\n\n# 0.7.8 preview\n\nOld.", "0.7.8-preview.2") == "Hot." && Updates.ReleaseNotesSection("# 0.7.8 preview 2\n\nHot.", "0.7.8-preview.2") == "Hot."
                && Updates.ReleaseNotesSection("# 0.7.8 preview.2\n\nHot.\n\n# 0.7.8 preview\n\nOld.", "0.7.8-preview") == "Old.", "a dotted suffix written with its dot (as the preflight asks) or with a space");
            Require(Updates.ReleaseNotesSection("# 1.0.0\n\nFinal.", "1.0.0") == "Final." && Updates.ReleaseNotesSection("# 0.5.6 preview\n\n# 0.5.5 preview\nx", "0.5.6-preview") is null);
            var shipped = File.ReadAllText(Path.Combine(workspace, "docs/RELEASE_NOTES.md"));
            Require(Updates.ReleaseNotesSection(shipped, ProductInfo.Version) is { Length: > 100 }, "docs/RELEASE_NOTES.md has a section for " + ProductInfo.Version);
        });
        Test("The User Guide and the README name this version: the guide's version line, the newest New in, the downloads", () =>
        {
            var version = ProductInfo.Version; var brief = ReleaseVersion.Parse(version)!.Short;
            var guide = File.ReadAllText(Path.Combine(workspace, "docs/USER_GUIDE.md")); var readme = File.ReadAllText(Path.Combine(workspace, "README.md"));
            var line = System.Text.RegularExpressions.Regex.Match(guide, @"\*\*Version ([0-9][^ ]*)");
            Require(line.Success && line.Groups[1].Value == version, "docs/USER_GUIDE.md says Version " + line.Groups[1].Value + ", the product is " + version);
            var newest = System.Text.RegularExpressions.Regex.Match(readme, @"\*\*New in ([0-9.]+):\*\*");
            Require(newest.Success && newest.Groups[1].Value == brief, "README.md's first New in is " + newest.Groups[1].Value + ", the product is " + brief);
            // Every setup and ZIP a pilot is told to download is this version's.
            foreach (var (name, text) in new[] { ("docs/USER_GUIDE.md", guide), ("README.md", readme) })
            {
                var downloads = System.Text.RegularExpressions.Regex.Matches(text, @"`DcsControl-([0-9][^`]*?)-(Setup\.exe|win-x64\.zip)`").Select(m => m.Groups[1].Value).Where(v => !v.Contains('<')).ToArray();
                Require(downloads.Length >= 2 && downloads.All(v => v == version), name + " names downloads of " + string.Join(", ", downloads.Distinct()) + ", the product is " + version);
            }
            // Not checked: the User Manual (PDF) link. The manual is made by hand for some releases only, so both files still
            // link the 0.6.5 PDF; the test only makes sure they link the same one.
            var manuals = System.Text.RegularExpressions.Regex.Matches(guide + readme, @"releases/download/v[^/]+/DcsControl-[0-9.]+-User-Manual\.pdf").Select(m => m.Value).Distinct().ToArray();
            Require(manuals.Length == 1, "One User Manual link in the guide and the README: " + string.Join(", ", manuals));
        });
    }
}
