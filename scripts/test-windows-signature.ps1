# Tests of scripts/windows-signature.ps1 with a throwaway certificate and a copy of a small Windows program. Needs signtool
# (Windows SDK). No certificate store is changed and nothing is asked of the network.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'windows-signature.ps1')
$failed = 0
function Check([string]$What, [bool]$Ok, [string]$Detail = '') { if ($Ok) { "PASS $What" } else { $script:failed++; "FAIL $What $Detail" } }
function Throws([scriptblock]$Run, [string]$Says) { try { & $Run | Out-Null; $false } catch { "$_".Contains($Says) } }
$folder = Join-Path ([IO.Path]::GetTempPath()) "dcsc-windows-signature-$PID"
New-Item -ItemType Directory -Path $folder -Force | Out-Null
try {
    $program = Join-Path $folder 'program.exe'; $plain = [IO.File]::ReadAllBytes((Join-Path $env:SystemRoot 'System32\where.exe'))
    # Data appended behind it, of a length that is no multiple of eight, as the setup carries its ZIP.
    $plain = [byte[]]($plain + [Text.Encoding]::ASCII.GetBytes('appended data')); [IO.File]::WriteAllBytes($program, $plain)
    Check 'a program without a signature ends where the file ends' ((Get-SignatureStart $plain) -eq $plain.Length)
    Check 'an unsigned program is refused' (Throws { Assert-WindowsSignature $program -Test } 'has no Windows signature')
    $pfx = New-TestCertificate $folder
    Add-WindowsSignature $program -PfxFile $pfx.File -PfxPassword $pfx.Password
    $signed = [IO.File]::ReadAllBytes($program); $start = Get-SignatureStart $signed
    $head = [byte[]]::new(4096); [Array]::Copy($signed, $head, 4096)
    Check 'the signature begins after the appended data and at most seven zeros' ($start -ge $plain.Length -and $start -lt $plain.Length + 8 -and $signed.Length -gt $start) "$start of $($signed.Length)"
    Check 'its beginning is enough to find it' ((Get-SignatureStart $head $signed.Length) -eq $start)
    Check 'a throwaway certificate is no release signature' (Throws { Assert-WindowsSignature $program } 'is not good')
    $changed = [byte[]]$signed.Clone(); $changed[$plain.Length - 1] = $changed[$plain.Length - 1] -bxor 1; $other = Join-Path $folder 'changed.exe'; [IO.File]::WriteAllBytes($other, $changed)
    Check 'a file changed after signing is refused' (Throws { Assert-WindowsSignature $other -Test } 'is not good')
    $cleared = [byte[]]::new($plain.Length); [Array]::Copy($signed, $cleared, $plain.Length); Clear-SignatureEntry $cleared
    $was = [byte[]]$plain.Clone(); Clear-SignatureEntry $was
    Check 'the header is as before signing again' ([Linq.Enumerable]::SequenceEqual($cleared, $was))
    Check 'other files have no signature' ((Get-SignatureStart ([byte[]]::new(600))) -eq 600)
} finally { Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue }
"windows-signature: $failed failure(s)"
exit [int]($failed -gt 0)
