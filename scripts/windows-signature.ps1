# Windows' digital signature (Authenticode) of DCS Control's own programs: the setup, its uninstaller, the launcher, the app
# and the command line program. It is what Windows shows as the publisher. The updater does not look at it: it checks the
# release key's signature (scripts/sign-release.ps1), which is made after this one, over the whole signed file.
# Dot-source it: . (Join-Path $PSScriptRoot 'windows-signature.ps1')
#
# The certificate is a Certum one whose private key stays at Certum: SimplySign Desktop, signed in with the code of the phone
# app, puts it into Windows' certificate store for about two hours. Sign in before a release build; nobody but the owner
# enters the code or the PIN. Nothing here names the certificate, its owner or its number: the one usable certificate from
# Certum is taken. Tests sign with a throwaway certificate in a PFX file (New-TestCertificate).
$windowsTimestampServer = 'http://time.certum.pl'

# Where the parts of a 64-bit program are that signing touches: Entry (in the header, the 8 bytes that name the signature),
# Checksum (in the header), Signature and SignatureBytes (in the file; 0: not signed). $null: not such a program.
function Read-ProgramHeader([byte[]]$Bytes) {
    if ($Bytes.Length -lt 512 -or $Bytes[0] -ne 0x4D -or $Bytes[1] -ne 0x5A) { return $null }
    $at = [BitConverter]::ToInt32($Bytes, 0x3C)
    if ($at -lt 0 -or $at + 264 -gt $Bytes.Length -or [BitConverter]::ToUInt32($Bytes, $at) -ne 0x4550 -or [BitConverter]::ToUInt16($Bytes, $at + 24) -ne 0x20B) { return $null }
    $entry = $at + 24 + 112 + 4 * 8
    [pscustomobject]@{ Entry = $entry; Checksum = $at + 24 + 64; Signature = [long][BitConverter]::ToUInt32($Bytes, $entry); SignatureBytes = [long][BitConverter]::ToUInt32($Bytes, $entry + 4) }
}
# Where a program's signature begins; the file's length when it has none. $Bytes: the file, or its beginning with -Length.
function Get-SignatureStart([byte[]]$Bytes, [long]$Length = $Bytes.Length) {
    $header = Read-ProgramHeader $Bytes
    if (-not $header -or -not $header.Signature -or $header.Signature -gt $Length) { return $Length }
    $header.Signature
}
# The header as before signing, so that a signed program can go in front of something and be signed again with it.
function Clear-SignatureEntry([byte[]]$Bytes) {
    $header = Read-ProgramHeader $Bytes
    if ($header) { [Array]::Clear($Bytes, $header.Entry, 8); [Array]::Clear($Bytes, $header.Checksum, 4) }
}

function Get-SignTool {
    $tool = Get-ChildItem (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin\*\x64\signtool.exe') -ErrorAction SilentlyContinue | Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
    if (-not $tool) { throw 'signtool.exe was not found (Windows SDK).' }
    $tool.FullName
}
# The one certificate a release is signed with. It throws with what to do when there is none.
function Get-ReleaseCertificate {
    $now = Get-Date
    $all = @(Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert -ErrorAction SilentlyContinue | Where-Object { $_.HasPrivateKey -and $_.Issuer -match '(?i)\bcertum\b' })
    $usable = @($all | Where-Object { $_.NotBefore -le $now -and $_.NotAfter -gt $now } | Sort-Object NotAfter -Descending)
    if ($usable.Count) { return $usable[0] }
    if ($all.Count) { throw "The code signing certificate is not valid today (until $($all[0].NotAfter.ToString('yyyy-MM-dd')))." }
    throw 'The code signing certificate is not there: open SimplySign Desktop and sign in with the code of the phone app, then build again.'
}

# Signs programs and checks each signature. -PfxFile: with that certificate and without a time stamp (tests).
function Add-WindowsSignature([Parameter(Mandatory)][string[]]$Files, [string]$PfxFile, [string]$PfxPassword) {
    $tool = Get-SignTool
    $common = @('sign', '/q', '/fd', 'SHA256', '/d', 'DCS Control', '/du', 'https://github.com/NIGos/dcs-control')
    if ($PfxFile) { $common += @('/f', $PfxFile, '/p', $PfxPassword) }
    else { $common += @('/sha1', (Get-ReleaseCertificate).Thumbprint, '/tr', $windowsTimestampServer, '/td', 'SHA256') }
    $said = @(& $tool @common @Files 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) { throw "Windows signature failed: $($said -join ' ')" }
    foreach ($file in $Files) { Assert-WindowsSignature $file -Test:([bool]$PfxFile) }
}
# The file is signed, unchanged since, and (a release) by a publisher Windows trusts, with a time stamp: without one the
# signature would end with the certificate.
function Assert-WindowsSignature([Parameter(Mandatory)][string]$File, [switch]$Test) {
    $name = Split-Path -Leaf $File; $signature = Get-AuthenticodeSignature -LiteralPath $File
    if ($signature.Status -eq 'NotSigned' -or -not $signature.SignerCertificate) { throw "$name has no Windows signature." }
    # A throwaway certificate ends in no root Windows knows; a changed file is a HashMismatch with any certificate.
    if ($Test) { if ($signature.Status -notin 'Valid', 'UnknownError', 'NotTrusted') { throw "$name`: its Windows signature is not good ($($signature.Status))." }; return }
    if ($signature.Status -ne 'Valid') { throw "$name`: its Windows signature is not good ($($signature.Status): $($signature.StatusMessage))" }
    if (-not $signature.TimeStamperCertificate) { throw "$name`: its Windows signature has no time stamp." }
}
# A throwaway code signing certificate in <folder>, outside every certificate store. Returns its file and password.
function New-TestCertificate([Parameter(Mandatory)][string]$Folder) {
    $rsa = [Security.Cryptography.RSA]::Create(2048)
    try {
        $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=DCS Control test', $rsa, [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pkcs1)
        $usage = [Security.Cryptography.OidCollection]::new(); [void]$usage.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3'))
        $request.CertificateExtensions.Add([Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($usage, $true))
        $certificate = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1))
        $file = Join-Path $Folder 'test-signing.pfx'; $password = [Guid]::NewGuid().ToString('N')
        [IO.File]::WriteAllBytes($file, $certificate.Export([Security.Cryptography.X509Certificates.X509ContentType]::Pfx, $password))
        [pscustomobject]@{ File = $file; Password = $password }
    } finally { $rsa.Dispose() }
}
