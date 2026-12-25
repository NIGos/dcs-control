# d3d12core.ps1 (2026-12-16): where Windows put D3D12Core.dll in this DCS start. Dot-sourced by run-scenario-fgdiag.ps1; test-d3d12core.ps1 tests it.
# Round 20261216-1330: the DLL landed at 0000029AE6730000, far from the system DLLs (7FF...), Cheeky could not place its D3D12 hooks and DLSS 5 stayed
# off for the whole start. Its log names the address within about 2 s of its first line. The rig writes it into run.json (d3d12core) for every start.
# A package without the product's fix: the start is INVALID (environment), it is closed, and the rig makes ONE new start per run.
# A package with the fix, or one that nobody can place: never restarted, the start is the evidence for the fix. It flies on and is reported.
# Told by the package's commit (release-manifest.json), never by its name: without = it does not contain $D3D12FixCommit. With that empty, only the two
# packages below and what they were built from count as without.
$D3D12FixCommit = 'af31f8f0a3d2c3c26b0532b705e8b42650bcc9da'      # fix/d3d12core-near
$D3D12Without = '433b016658fb01636382c951911d0a11b8f67019', '26e7299e'      # cand-r12n, cand-res3
# The first load in the log: { base; outside; at }, or $null.
function Get-D3D12Core([string]$LogText) {
  $m = [regex]::Match($LogText, '(?m)^(\d\d:\d\d:\d\d\.\d{3}) .*HOOKDBG DLL LOAD .*name=D3D12Core\.dll base=([0-9A-Fa-f]+)')
  if (-not $m.Success) { return $null }
  [pscustomobject]@{ base = $m.Groups[2].Value; outside = [Convert]::ToUInt64($m.Groups[2].Value, 16) -lt 0x7FF000000000; at = $m.Groups[1].Value }
}
# The line of THIS start (the log is written anew by each start). Without a log of this start (Cheeky off) there is no wait.
function Wait-D3D12Core([string]$Log, [datetime]$Started, [scriptblock]$Gone, [double]$MaxSec = 15) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($true) {
    $mine = (Test-Path -LiteralPath $Log) -and (Get-Item -LiteralPath $Log).LastWriteTime -gt $Started
    $c = $(if ($mine) { Get-D3D12Core (Read-Shared $Log) })
    if ($c -or -not $mine -or (& $Gone) -or $sw.Elapsed.TotalSeconds -gt $MaxSec) { return $c }
    Start-Sleep -Milliseconds 500
  }
}
# { commit; fix = without | with | unknown; why }
function Get-D3D12Fix([string]$Commit, [string]$Repo, [string]$Fix = $D3D12FixCommit, [string[]]$Without = $D3D12Without) {
  $o = { param($f, $w) [pscustomobject]@{ commit = $Commit; fix = $f; why = $w } }
  if ($Commit -notmatch '^[0-9a-f]{7,40}$') { return & $o 'unknown' 'the package names no commit' }
  $in = { param($a, $b) & git -C $Repo merge-base --is-ancestor $a $b 2>$null | Out-Null; $LASTEXITCODE }      # 0 yes, 1 no, else git could not tell
  try {
    if ($Fix) { $r = & $in $Fix $Commit; return $(if ($r -eq 0) { & $o 'with' "it contains $Fix" } elseif ($r -eq 1) { & $o 'without' "it does not contain $Fix" } else { & $o 'unknown' 'git does not know the commits' }) }
    foreach ($w in $Without) { if ((& $in $Commit $w) -eq 0) { return & $o 'without' "it is $($w.Substring(0, 8)) or older" } }
  } catch { return & $o 'unknown' "git: $($_.Exception.Message)" }
  & $o 'unknown' 'newer than the packages known to be without the fix'
}
function Get-PackageCommit([string]$Cli) {
  try { [string](Get-Content -LiteralPath (Join-Path (Split-Path (Split-Path $Cli)) 'release-manifest.json') -Raw -ErrorAction Stop | ConvertFrom-Json).commit } catch { '' }
}
# 2026-12-16: the app tells DCS's module the headset's rate at launch (DCSVR_HEADSET_HZ), so an uncapped frame rate near 45 or 72 is not taken for a held one. The rig
# starts DCS itself: it sets the variable for a package that contains 2eac44ce, with the pilot's 90 Hz. Any other package, and one git cannot place, flies without it.
# Returns what the launch environment gets ('' = nothing) and the reason, for run.json.
$HeadsetHzCommit = '2eac44ce2868b11e76b3f59d7b54a58e0736f548'
function Get-HeadsetHz([string]$Commit, [string]$Repo, [string]$Own = '', [string]$Since = $HeadsetHzCommit) {
  if ($Own) { return [pscustomobject]@{ set = ''; value = $Own; why = 'from the launch file' } }
  $f = Get-D3D12Fix $Commit $Repo $Since
  [pscustomobject]@{ set = $(if ($f.fix -eq 'with') { '90' } else { '' }); value = $(if ($f.fix -eq 'with') { '90' } else { '' }); why = $(if ($f.fix -eq 'with') { "the package contains $($Since.Substring(0, 8))" } elseif ($f.fix -eq 'without') { "the package does not contain $($Since.Substring(0, 8))" } else { "unknown package: $($f.why)" }) }
}
# What goes into run.json, and why the start must end ('' = it flies on).
function Get-D3D12Verdict($Core, [scriptblock]$FixOf) {
  if (-not $Core) { return [pscustomobject]@{ record = [ordered]@{ base = $null; outside = $null; note = 'no line in a Cheeky log of this start' }; end = '' } }
  $r = [ordered]@{ base = $Core.base; outside = $Core.outside; at = $Core.at }; $end = ''
  if ($Core.outside) {
    $f = & $FixOf; $r.commit = $f.commit; $r.fix = $f.fix; $r.why = $f.why
    $r.action = $(if ($f.fix -eq 'without') { 'the start ends: INVALID START (environment)' } else { 'the start flies on and is reported' })
    if ($f.fix -eq 'without') { $end = "INVALID START (environment): D3D12Core.dll was loaded at $($Core.base), outside 7FF..., so Cheeky cannot place its D3D12 hooks; the package has no fix for that ($($f.why))" }
  }
  [pscustomobject]@{ record = $r; end = $end }
}
# One new start: only once per run, only when that start's one failure was this and DCS closed by itself.
function Test-D3D12Again([string]$End, [bool]$Used, [int]$Before, $Failed, [bool]$Clean) {
  [bool]($End -and -not $Used -and $Clean -and $Failed.Count -eq $Before + 1 -and ([string]$Failed[$Failed.Count - 1]).EndsWith($End))
}
