#Requires -Version 7
# test-queue.ps1 (2026-12-14, test audit Codex A5 / Claude B3): the candidate binding and the exit code of the r12 queues, with
# stub runners in a temporary folder. No flight, no DCS.   pwsh -NoProfile -File test-queue.ps1
$ErrorActionPreference = 'Stop'
$script:fails = 0
function Check([bool]$Ok, [string]$What, $Detail = '') { if ($Ok) { "PASS $What" } else { $script:fails++; "FAIL $What $Detail" } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "queue-$(New-Guid)"; $live = Join-Path $tmp 'live'
New-Item -ItemType Directory -Force $live | Out-Null
. (Join-Path $PSScriptRoot 'candidate.ps1')
function New-Package([string]$Name, [string]$Commit, [string]$Payload) {
  $d = Join-Path $tmp $Name; New-Item -ItemType Directory -Force (Join-Path $d 'files\components\dcsqvcull') | Out-Null
  @{ commit = $Commit } | ConvertTo-Json | Set-Content (Join-Path $d 'release-manifest.json')
  Set-Content (Join-Path $d 'files\components\dcsqvcull\DcsQvCullPayload.dll') $Payload
  $d
}
$a = New-Package 'a' 'aaaa1111' 'one'; $b = New-Package 'b' 'bbbb2222' 'two'; $a2 = New-Package 'a2' 'aaaa1111' 'other build'
$ca = Get-Candidate $a; $day = (Get-Date).Date
$last = Join-Path $live 'verifyr12\last-verifyr12.json'
try {
  # the receipt
  Check ((Get-VerifyStop $live $ca) -match 'not flown') 'no receipt: the gate is shut'
  Write-Last $last 'verifyr12' 'r' 'PASS' $a
  Check ((Get-VerifyStop $live $ca) -eq '') 'a PASS of this package today opens it'
  Check ((Get-VerifyStop $live (Get-Candidate $b)) -ne '') 'a PASS of another commit does not'
  Check ((Get-VerifyStop $live (Get-Candidate $a2)) -ne '') 'nor one of another payload with the same commit'
  $j = Get-Content $last -Raw | ConvertFrom-Json; $j.at = (Get-Date).AddDays(-1).ToString('s'); $j | ConvertTo-Json | Set-Content $last
  Check ((Get-VerifyStop $live $ca) -ne '') 'nor yesterday''s'
  @{ item = 'verifyr12'; verdict = 'PASS'; at = (Get-Date).ToString('s') } | ConvertTo-Json | Set-Content $last
  Check ((Get-VerifyStop $live $ca) -ne '') 'nor one that does not say its package'
  Write-Last $last 'verifyr12' 'r' 'FAIL' $a
  Check ((Get-VerifyStop $live $ca) -match 'FAIL') 'a FAIL keeps it shut'
  # a part
  foreach ($x in @(('smallex', 0, 'GO', $true), ('smallex', 0, 'NO-GO (visible loss: x)', $true), ('smallex', 0, 'NOT RESOLVED', $true), ('smallex', 0, '', $false), ('smallex', 1, 'GO', $false),
      ('smallex', 0, 'KILL (the gain is under 0.05 ms: at most 0.037)', $true), ('tprefetch', 1, 'KILL (fault)', $true), ('verify', 0, 'KILL (x)', $false), ('stock', 0, 'KILL (x)', $false),
      ('smallex', 0, 'NO DATA', $false), ('ccull-low', 0, 'UNDECIDED (x)', $false), ('defprofile', 0, 'NOT FLOWN', $false), ('fgkeys', 0, 'NOT FLOWN', $false), ('smallex', 0, 'INVALID (A/A)', $false), ('rcsmoke', 0, 'SMOKE FAIL', $false), ('rcsmoke', 0, 'SMOKE PASS', $true), ('soak', 0, 'NOT RESOLVED (handles not read)', $false))) {
    Check ((Test-PartDone $x[0] $x[1] $x[2]) -eq $x[3]) "part $($x[0]), exit $($x[1]), '$($x[2])' -> done $($x[3])"
  }
  # the rung ladder
  $f = Join-Path $live 'sfiltgpu\dead-rungs.jsonl'
  Add-DeadRung $f 'sgf' 1 $ca 'r'
  Check ("$(Get-DeadRungs $f 'sgf' $ca)" -eq '1') 'a rung this package flew INVALID is dead'
  Check (-not @(Get-DeadRungs $f 'sgf' (Get-Candidate $b)).Count -and -not @(Get-DeadRungs $f 'sgv' $ca).Count) 'not for another package or arm'
  # the queue itself, with stub runners
  Copy-Item (Join-Path $PSScriptRoot 'fly-r12h-queue.ps1'), (Join-Path $PSScriptRoot 'candidate.ps1') $live
  $stub = { param($item, $verdict, $code) "param([string]`$Trial, [string]`$Commit, [string]`$Only, [string]`$Log, [string]`$Item, [switch]`$PreflightOnly)`n. (Join-Path `$PSScriptRoot 'candidate.ps1')`n$(if ($verdict) { "Write-Last (Join-Path `$PSScriptRoot '$item\last-$item.json') '$item' 'r' '$verdict' `$Trial" })`nexit $code" }
  function Invoke-Queue([string]$Verify, [string]$Smallex, [int]$Code = 0, [string[]]$More = @()) {
    Get-ChildItem $live -Recurse -Filter 'last-*.json' | Where-Object { $More -notcontains '-From' -or $_.Name -ne 'last-verifyr12.json' } | Remove-Item
    & $stub 'verifyr12' $Verify 0 | Set-Content (Join-Path $live 'fly-r12f-queue.ps1')
    & $stub 'defprofile' 'PASS' 0 | Set-Content (Join-Path $live 'fly-r12-defprofile.ps1')
    & $stub 'smallex' $Smallex $Code | Set-Content (Join-Path $live 'fly-r12-fiq.ps1')
    & pwsh -NoProfile -NonInteractive -File (Join-Path $live 'fly-r12h-queue.ps1') -Trial $a -Commit aaaa @More *>&1 | Out-Null
    $LASTEXITCODE
  }
  Check ((Invoke-Queue 'PASS' 'GO') -eq 0) 'queue: every part done -> 0'
  Check ((Invoke-Queue 'PASS' '') -eq 1) 'queue: a part without a verdict -> 1'
  Check ((Invoke-Queue 'PASS' 'GO' 3) -eq 1) 'queue: a part that exits 3 -> 1'
  Check ((Invoke-Queue 'FAIL' 'GO') -eq 1) 'queue: verify FAIL stops it -> 1'
  Check ((Invoke-Queue 'PASS' 'INVALID (A/A)') -eq 1) 'queue: an INVALID part -> 1'
  Write-Last $last 'verifyr12' 'r' 'PASS' $b
  Check ((Invoke-Queue 'PASS' 'GO' 0 @('-From', 'smallex')) -eq 1) 'queue: -From with another package''s verify -> 1'
  Write-Last $last 'verifyr12' 'r' 'PASS' $a
  Check ((Invoke-Queue 'PASS' 'GO' 0 @('-From', 'smallex')) -eq 0) 'queue: -From with this package''s verify -> 0'
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
"$script:fails failed"
exit $(if ($script:fails) { 1 } else { 0 })
