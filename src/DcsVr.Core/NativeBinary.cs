using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;

namespace DcsVr.Core;

/// <param name="InternalName">The version resource's InternalName: "DLSSNR" for NVIDIA's DLSS-NR runtime, "DLSS" for Super
/// Resolution (nvngx_dlss.dll), "DLSSD" for Ray Reconstruction, "DLSSG" for Frame Generation.</param>
public sealed record BinaryInspection(bool IsX64, bool TrustedSignature, string? Signer, string? Version, string Sha256, string? InternalName = null, string? ProductName = null);

public static class NativeBinary
{
    public static bool IsX64(string path)
    {
        try
        {
            using var reader = new BinaryReader(File.OpenRead(path));
            if (reader.BaseStream.Length < 64 || reader.ReadUInt16() != 0x5a4d) return false;
            reader.BaseStream.Position = 60; var offset = reader.ReadInt32();
            if (offset < 64 || offset > reader.BaseStream.Length - 24) return false;
            reader.BaseStream.Position = offset;
            return reader.ReadUInt32() == 0x4550 && reader.ReadUInt16() == 0x8664;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }
    public static bool SupportsNeuralContract(string? version)
    {
        var parts = version?.Replace(',', '.').Replace(" ", "").Split('.');
        // 310.9 (NVIDIA's faster, smaller model) keeps 310.8's exports and feature contract.
        return parts is { Length: >= 2 } && parts[0] == "310" && parts[1] is "8" or "9";
    }
    /// <summary>True only when the certificate organization is exactly NVIDIA Corporation, not any subject containing the word.</summary>
    public static bool IsNvidiaSigner(string? subject)
    {
        if (string.IsNullOrWhiteSpace(subject)) return false;
        try
        {
            return new X500DistinguishedName(subject).EnumerateRelativeDistinguishedNames()
                .Any(rdn => !rdn.HasMultipleElements && rdn.GetSingleElementType().Value == "2.5.4.10"
                    && string.Equals(rdn.GetSingleElementValue(), "NVIDIA Corporation", StringComparison.Ordinal));
        }
        catch (CryptographicException) { return false; }
    }
    /// <summary>The DLSS 5 runtime checks used for deployment and for the saved copy: the bytes are written to a private
    /// file, so the checked file cannot be swapped between the checks and their use, then they must be an x64 PE with the
    /// DLSS-NR 310.8 contract (310.8 or 310.9) and a verifiable signature from organisation NVIDIA Corporation. With
    /// <paramref name="allowModified"/> (a file the user selected) NVIDIA's runtime changed by a compatibility patch is
    /// accepted too: the patches that run it on RTX 20, 30 and 40 cards rewrite its GPU code, which breaks NVIDIA's
    /// signature. Such a file must carry no signature or NVIDIA's (now invalid) one; a file validly signed by anyone, or
    /// signed by anyone but NVIDIA, is not NVIDIA's runtime and is refused.</summary>
    public static BinaryInspection VerifyNeuralRuntime(byte[] bytes, bool allowModified = false)
    {
        // Bytes that already passed these checks (the same content, hashed once) pass again without a second private copy,
        // signature pass and re-read: every plan build (each Live edit, each Launch) checks the saved copy.
        var sha = Hashing.ContentSha256(bytes);
        if (VerifiedRuntimes.TryGetValue((sha, allowModified), out var verified)) return verified;
        verified = VerifyNeuralRuntimeNow(bytes, sha, allowModified);
        VerifiedRuntimes[(sha, allowModified)] = verified;
        return verified;
    }
    /// <summary>
    /// <see cref="VerifyNeuralRuntime"/> for a file that a plan deploys, without keeping its bytes. When the file's hash
    /// (cached while its size and times stay the same) is one whose content already passed, nothing is read. Otherwise
    /// the file is read once, those bytes are checked (on their private copy) and dropped. Either way the result carries
    /// the hash of verified content, and the deployment writes only bytes that hash to it again (<see cref="FileContent.Read"/>).
    /// </summary>
    public static FileContent VerifyNeuralRuntimeFile(string path, bool allowModified = false)
    {
        var (sha, length) = Hashing.FileSha256AndLength(path);
        if (VerifiedRuntimes.ContainsKey((sha, allowModified))) return FileContent.Verified(path, sha, length);
        var bytes = FileContent.ReadSource(path);
        var verification = VerifyNeuralRuntime(bytes, allowModified);
        return FileContent.Verified(path, verification.Sha256, bytes.LongLength);
    }
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<(string Sha256, bool AllowModified), BinaryInspection> VerifiedRuntimes = new();
    /// <summary>Tests: the private copies made so far (each a dcsvr-* folder in %TEMP%), and forgetting what passed, as
    /// after a restart of the app.</summary>
    internal static long PrivateCopies => Interlocked.Read(ref _privateCopies);
    private static long _privateCopies;
    internal static void ForgetVerified() => VerifiedRuntimes.Clear();
    private const string PrivateCopyPrefix = "dcsvr-";
    /// <summary>Private copies a check could not remove (the app was ended during it, or the file stayed held): each
    /// dcsvr-&lt;32 hex digits&gt; folder in <paramref name="temp"/> last written more than a day before
    /// <paramref name="utcNow"/> goes at the next check. A current check's folder is never that old. Never throws.</summary>
    internal static int RemoveOldPrivateCopies(string temp, DateTime utcNow)
    {
        var removed = 0;
        try
        {
            foreach (var folder in new DirectoryInfo(temp).EnumerateDirectories(PrivateCopyPrefix + "*"))
            {
                var id = folder.Name[PrivateCopyPrefix.Length..];
                if (id.Length != 32 || !id.All(char.IsAsciiHexDigitLower) || utcNow - folder.LastWriteTimeUtc <= TimeSpan.FromDays(1)) continue;
                try { folder.Delete(recursive: true); removed++; }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return removed;
    }
    private static BinaryInspection VerifyNeuralRuntimeNow(byte[] bytes, string sha, bool allowModified)
    {
        Interlocked.Increment(ref _privateCopies);
        RemoveOldPrivateCopies(Path.GetTempPath(), DateTime.UtcNow);
        var privateCopy = Path.Combine(Path.GetTempPath(), PrivateCopyPrefix + Guid.NewGuid().ToString("N"), "nvngx_dlssnr.dll");
        BinaryInspection verification;
        try
        {
            AtomicFile.Write(privateCopy, bytes);
            verification = Inspect(privateCopy);
        }
        // An antivirus scanning the new 170-270 MB DLL holds it for a moment: removed again for about 2 s, else it is left
        // to the sweep of the next check.
        finally { try { AtomicFile.Retry(() => Directory.Delete(Path.GetDirectoryName(privateCopy)!, recursive: true)); } catch (IOException) { } catch (UnauthorizedAccessException) { } }
        if (verification.Sha256 != sha) throw new InvalidDataException("The DLSS 5 runtime changed during verification. Select it again.");
        if (!verification.IsX64) throw new InvalidDataException("The DLSS 5 runtime must be the x64 nvngx_dlssnr.dll.");
        // Another NVIDIA DLL renamed (GitHub #56: nvngx_dlss.dll passes the name, version and signature checks, then NVIDIA's
        // runtime rejects every frame). Before the version check: its message says what the file really is.
        if (NeuralIdentityProblem(verification.InternalName, () => HasNeuralMarkers(bytes)) is { } identity) throw new InvalidDataException(identity);
        if (!SupportsNeuralContract(verification.Version))
            throw new InvalidDataException($"DLSS 5 supports nvngx_dlssnr.dll version 310.8 or 310.9; the selected file is version {verification.Version ?? "unknown"}.");
        if (IsModifiedRuntime(verification))
        {
            var foreign = verification.TrustedSignature || (verification.Signer is not null && !IsNvidiaSigner(verification.Signer));
            if (!allowModified || foreign)
                throw new InvalidDataException(allowModified
                    ? "This is not NVIDIA's nvngx_dlssnr.dll: it is signed by someone else."
                    : "The DLSS 5 runtime must be x64 with a verifiable NVIDIA signature.");
        }
        return verification;
    }

    /// <summary>True for a runtime without a valid NVIDIA signature: NVIDIA's file changed by a compatibility patch.</summary>
    public static bool IsModifiedRuntime(BinaryInspection verification) => !(verification.TrustedSignature && IsNvidiaSigner(verification.Signer));
    public static BinaryInspection Inspect(string path)
    {
        var bytes = File.ReadAllBytes(path);
        var x64 = false;
        if (bytes.Length >= 64 && bytes[0] == 'M' && bytes[1] == 'Z')
        {
            var offset = BitConverter.ToInt32(bytes, 60);
            x64 = offset >= 64 && offset <= bytes.Length - 24 && BitConverter.ToUInt32(bytes, offset) == 0x4550 && BitConverter.ToUInt16(bytes, offset + 4) == 0x8664;
        }
        string? signer = null;
        try
        {
#pragma warning disable SYSLIB0057 // Signed-file extraction has no equivalent in X509CertificateLoader.
            using var certificate = new X509Certificate2(X509Certificate.CreateFromSignedFile(path));
#pragma warning restore SYSLIB0057
            signer = certificate.Subject;
        }
        catch (CryptographicException) { }
        var trusted = x64 && VerifySignatureOffline(path);
        var info = FileVersionInfo.GetVersionInfo(path);
        return new(x64, trusted, signer, info.FileVersion, Hashing.BytesSha256(bytes), info.InternalName, info.ProductName);
    }

    // ---- DLSS-NR identity ------------------------------------------------------------------------------------------

    private const string NeuralNeeds = "DLSS 5 needs NVIDIA's DLSS 5 runtime file, nvngx_dlssnr.dll (about 170-270 MB).";
    /// <summary>Strings only NVIDIA's DLSS-NR runtime carries (its input names); the other DLSS DLLs have neither.</summary>
    private static ReadOnlySpan<byte> ColorMarker => "DLSSNR.Color"u8;
    private static ReadOnlySpan<byte> MotionMarker => "DLSSNR.MVec"u8;

    /// <summary>Null when the file is NVIDIA's DLSS-NR runtime: its InternalName is DLSSNR, or (a copy whose version
    /// resource was changed) it carries DLSS-NR's own strings, checked through <paramref name="hasMarkers"/> only when the
    /// name is not DLSSNR. Otherwise what the file is, in the pilot's words.</summary>
    public static string? NeuralIdentityProblem(string? internalName, Func<bool> hasMarkers)
    {
        var name = internalName?.Trim().ToUpperInvariant();
        if (name == "DLSSNR" || hasMarkers()) return null;
        return name switch
        {
            "DLSS" => "This is nvngx_dlss.dll (DLSS Super Resolution) renamed. " + NeuralNeeds,
            "DLSSD" => "This is nvngx_dlssd.dll (DLSS Ray Reconstruction) renamed. " + NeuralNeeds,
            "DLSSG" => "This is nvngx_dlssg.dll (DLSS Frame Generation) renamed. " + NeuralNeeds,
            _ => "This is not NVIDIA's DLSS 5 runtime. " + NeuralNeeds,
        };
    }

    /// <summary>True when <paramref name="bytes"/> hold both DLSS-NR marker strings.</summary>
    public static bool HasNeuralMarkers(ReadOnlySpan<byte> bytes) => bytes.IndexOf(ColorMarker) >= 0 && bytes.IndexOf(MotionMarker) >= 0;

    /// <summary><see cref="HasNeuralMarkers(ReadOnlySpan{byte})"/> for a stream, read in blocks of <paramref name="block"/>
    /// bytes (the runtime is about 266 MB): each block keeps the previous one's last bytes, so a marker across two blocks
    /// is found too.</summary>
    public static bool HasNeuralMarkers(Stream stream, int block = 1 << 20)
    {
        var keep = Math.Max(ColorMarker.Length, MotionMarker.Length) - 1;
        var buffer = new byte[block + keep];
        int carried = 0; bool color = false, motion = false;
        while (true)
        {
            var read = stream.Read(buffer, carried, block);
            if (read <= 0) return false;
            var window = buffer.AsSpan(0, carried + read);
            color |= window.IndexOf(ColorMarker) >= 0; motion |= window.IndexOf(MotionMarker) >= 0;
            if (color && motion) return true;
            carried = Math.Min(keep, window.Length);
            window[^carried..].CopyTo(buffer);
        }
    }

    private static readonly System.Collections.Concurrent.ConcurrentDictionary<(string Path, long Length, DateTime Written), string?> IdentityResults = new();
    /// <summary><see cref="NeuralIdentityProblem(string?, Func{bool})"/> for a file on disk: its version resource, and only
    /// when that does not say DLSSNR a streamed scan for the marker strings. Remembered while the file's size and time stay
    /// the same, so readiness checks of a saved or selected copy cost a file stat. Null for a missing or unreadable file
    /// (the other checks report it).</summary>
    public static string? NeuralIdentityProblem(string path)
    {
        try
        {
            var full = Path.GetFullPath(path);
            var file = new FileInfo(full);
            if (!file.Exists) return null;
            var key = (full.ToUpperInvariant(), file.Length, file.LastWriteTimeUtc);
            if (IdentityResults.TryGetValue(key, out var known)) return known;
            var problem = NeuralIdentityProblem(FileVersionInfo.GetVersionInfo(full).InternalName, () =>
            {
                using var stream = new FileStream(full, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16, FileOptions.SequentialScan);
                return HasNeuralMarkers(stream);
            });
            IdentityResults[key] = problem;
            return problem;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }

    /// <summary>The file version of the DLSS 5 runtime deployed next to Cheeky in <paramref name="dcsBin"/>
    /// (bin\CheekyFoveatedDLSS\nvngx_dlssnr.dll), as "310.9.16.0"; null when there is none. Cheeky's log names only the
    /// contract it speaks ("DLSS-NR 310.8"), never the file's version.</summary>
    public static string? DeployedNeuralVersion(string? dcsBin)
    {
        try
        {
            if (dcsBin is null) return null;
            var file = Path.Combine(dcsBin, "CheekyFoveatedDLSS", "nvngx_dlssnr.dll");
            return File.Exists(file) && FileVersionInfo.GetVersionInfo(file).FileVersion is { Length: > 0 } version ? version.Replace(" ", "").Replace(',', '.') : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }

    private static bool VerifySignatureOffline(string path)
    {
        var file = new TrustFile { Size = (uint)Marshal.SizeOf<TrustFile>(), Path = Path.GetFullPath(path) };
        var pointer = Marshal.AllocHGlobal(Marshal.SizeOf<TrustFile>());
        Marshal.StructureToPtr(file, pointer, false);
        var data = new TrustData { Size = (uint)Marshal.SizeOf<TrustData>(), UiChoice = 2, UnionChoice = 1, File = pointer, StateAction = 1, ProviderFlags = 0x1010 };
        var action = new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE");
        try { return WinVerifyTrust(new IntPtr(-1), ref action, ref data) == 0; }
        finally
        {
            data.StateAction = 2; _ = WinVerifyTrust(new IntPtr(-1), ref action, ref data);
            Marshal.DestroyStructure<TrustFile>(pointer); Marshal.FreeHGlobal(pointer);
        }
    }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct TrustFile { public uint Size; [MarshalAs(UnmanagedType.LPWStr)] public string Path; public IntPtr FileHandle; public IntPtr KnownSubject; }
    [StructLayout(LayoutKind.Sequential)]
    private struct TrustData
    {
        public uint Size; public IntPtr PolicyCallback; public IntPtr SipClient;
        public uint UiChoice; public uint RevocationChecks; public uint UnionChoice; public IntPtr File;
        public uint StateAction; public IntPtr StateData; public IntPtr UrlReference;
        public uint ProviderFlags; public uint UiContext; public IntPtr SignatureSettings;
    }
    [DllImport("wintrust.dll", ExactSpelling = true)]
    private static extern int WinVerifyTrust(IntPtr window, ref Guid action, ref TrustData data);
}
