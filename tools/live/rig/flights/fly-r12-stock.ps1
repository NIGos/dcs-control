#Requires -Version 7
# fly-r12-stock.ps1 (2026-12-11): stock vs all, the total gain of the DcsQvCull engine levers as shipped vs the engine kill switch
# (Alt+Shift+F11, the module's [Hotkeys] Toggle; the rig's 'key' step with DCS in front), ONE start, heavy_germany_f4, FG off,
# DLSS 5 off, A/A 2 x 45 s (engine on) + 16 x 45 s ABBA (on off off on x4) = 8 pairs. REPORT with CI: readout_stockall.py
# (pre-registered in its docstring). ~19 min with the start.
#   pwsh -NoProfile -File fly-r12-stock.ps1 [-Trial <package>] [-PreflightOnly] [-DryRun] [-Force]
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r12',
  [string]$Commit = '', [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
# 2026-12-13 evening (r12f prep): part 'stock' of fly-r12f-queue.ps1 (Q48's second half on cand-r12f). The rule is readout_stockall.py's
# docstring, unchanged since 12-11 01:46 (sha16 ca7aea30275caa5a, the one of the cand-r12d REPORT): the pre-flight FAILs if it differs.
# 2026-12-14: sha16 fdc48bdef3f34ea9 = the same rule plus the dated amendment on proof of data (no threshold moved).
# 2026-12-11 night: -Commit <sha prefix> (optional) = the package's release-manifest commit (cand-r12d and later), as fly-r12-soak.ps1; default unchanged.
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
if ($Commit) { $R12Commit = $Commit }
$Item = 'stockall'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = '@@LIVE@@\readout_stockall.py'
$Toggle = Step 'key' @{ vk = 122; mods = @(18, 16) }       # F11 with Alt (VK_MENU 0x12) + Shift (0x10): the engine kill switch
$st = @(Lead) + @(Mark 'settle' 20) + @(Mark 'aa 1' 45) + @(Mark 'aa 2' 45)
$pat = @('on', 'off', 'off', 'on'); $cur = 'on'; $nb = 16
for ($k = 1; $k -le $nb; $k++) {
  $w = $pat[($k - 1) % 4]
  if ($w -ne $cur) { $st += Step 'mark' @{ label = "switch $k" }; $st += (Step 'key' @{ vk = 122; mods = @(18, 16) }); $st += Step 'wait' @{ seconds = 2 }; $cur = $w }   # the mark closes the previous block before the press
  $st += Step 'mark' @{ label = "block $k $w" }
  if ($k -eq 3) { $st += Step 'watchdog' @{ item = $Item; reader = $Reader } }
  $st += Step 'wait' @{ seconds = 45 }
}
$st += Step 'mark' @{ label = 'end' }
if ($cur -ne 'on') { $st += (Step 'key' @{ vk = 122; mods = @(18, 16) }); $st += Step 'wait' @{ seconds = 2 } }
$arm = New-Arm 'sa' $Heavy $st @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false }
$arm | Add-Member -NotePropertyName fgMode -NotePropertyValue 'normal' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Suite = [ordered]@{ HoldPose = '1' } }
$s = New-Scenario $Item 'stockall: DcsQvCull engine as shipped (on) vs its kill switch (off), heavy, FG off, DLSS 5 off; A/A + 8 ABBA pairs; REPORT with 95 % CI (readout_stockall.py).' `
  'CPU Opt, Cheeky worker, OFXR (not in the kill switch); the FG regime; other scenes.' @($arm) $pre @('1 DCS start, heavy, FG off, DLSS 5 off', 'Alt+Shift+F11 pressed 8 times into DCS (kept in front)', 'pilot profile copy (freeVram off, lowerMonitor off)') 'normal'

Write-Host "== pre-flight $Item (trial $Trial)"
Test-Machine $soft
$t = Test-Trial $Trial @('hotkey: engine optimizations')
Test-Tools @{ 'heavy mission' = $Heavy } @('readout_stockall.py', 'readout_refly.py', 'readout_block2.py', 'capcheck.py', 'readout_verify2933.py') @('key')
$StockSha = 'fdc48bdef3f34ea9'   # the rule of 12-11 plus the amendment of 12-14 (proof of data)
$rs = Join-Path $Live 'readout_stockall.py'
$sh = $(if (Test-Path -LiteralPath $rs) { $b = [IO.File]::ReadAllBytes($rs); $n = [Text.Encoding]::UTF8.GetBytes([Text.Encoding]::UTF8.GetString($b).Replace("`r`n", "`n")); ([BitConverter]::ToString([Security.Cryptography.SHA256]::HashData($n)) -replace '-', '').Substring(0, 16).ToLower() } else { 'missing' })
Row 'readout_stockall.py = the pre-registered rule' $(if ($sh -eq $StockSha) { 'OK' } else { 'FAIL' }) "sha16 $sh (want ${StockSha}: a changed reader is a new rule, write it as a dated amendment BEFORE the flight)"
$presses = @($st | Where-Object do -eq 'key').Count
Row 'kill-switch presses' $(if ($presses % 2 -eq 0 -and $presses -ge 8) { 'OK' } else { 'FAIL' }) "$presses presses (even: the engine ends ON)"
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$rc = Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live 'readout_stockall.py'), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun
exit $rc
