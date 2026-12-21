#Requires -Version 7
# fly-r12-ccull.ps1 (2026-12-15, written before any flight; not run; 2026-12-21 the small-draw skip): queue Q84, the observer of
# the periphery terrain's compute cull ([D3D] ComputeCull=1: nothing is drawn differently). Read by readout_ccull.py
# with specs\ccull_observer.json (UNDECIDED: once more with -First <round folder of that start>; the rule: at most 0.032 ms of the render thread per heavy frame, at least 80 % of the
# surface triangles recognised). ONE start per -Mission: low (census_germany_low.miz, F-16C at 450 m, the scene of the
# bench's 0.32 / 0.58 ms) or heavy (heavy_germany_f4.miz, limited by the CPU). Both must PASS.
# Pilot's regime as flown, HoldPose, [Governor] Enabled 0, the start keys of block5\cum_heavy.json. Lead 25 s, 'f1' 60 s, 'turn'
# 40 s (the head turns 20 degrees a second: patches come and go), 'f1 again' 10 s, F2 'f2' 60 s. ~4 min of flight, ~9 min a
# start. No A/B: no gain is claimed.
#   pwsh -NoProfile -File fly-r12-ccull.ps1 -Trial <package> -Commit <sha prefix> -Mission low|heavy
#        [-Repo <worktree with the readers and the spec>] [-First <round of an UNDECIDED start>] [-PreflightOnly] [-DryRun] [-Force]
# -Repo: the worktree the package was built from (its readers and specs; required).
# 2026-12-21 (dev/ccull-078): the observer with the small-draw skip, read by the NEW rule specs\ccull_observer_20261221.json
# (-Rule 20261221, the default: the 12-15/16 rule unchanged plus the skip's checks). -Rule 20261215 reads the old rule alone
# (specs\ccull_observer.json), e.g. for a package without the skip. The split filter is set on (DCS's default): the skip reads its notes.
# -Lever (2026-12-21, dev/compute-cull-lever): the lever itself, ComputeCull=3 with no floor and its own check, read by
# specs\ccull_lever_20261221.json. The key is there when DCS starts: the terrain's shaders are known only if DCS makes them after it.
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [ValidateSet('low', 'heavy')][string]$Mission = 'low', [ValidateSet('20261221', '20261215')][string]$Rule = '20261221',
  [string]$Repo = '', [string]$First = '', [switch]$Lever,
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
if ((Test-Path (Join-Path $PSScriptRoot 'skip-ccull.flag')) -and -not $PreflightOnly -and -not $DryRun) { 'ccull put off 2026-12-16: the smoke 20261216-1002 forecast its cost over the limit. The small-draw skip (dev/ccull-078) is built; remove skip-ccull.flag only after its GPU bench (native\dcsqvcull\tools\compute_cull_bench\run-observer-perf.ps1) gives a skip / as-flown ratio of 0.75 or less'; exit 1 }
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
if (-not $Repo) { '-Repo <worktree of the package> is required (its readers and specs)'; exit 2 }
$R12Commit = $Commit; $R12Repo = $Repo   # Test-Trial / Write-Filled read these
if ($Lever -and $First) { '-First belongs to the observer''s undecided band, not to -Lever'; exit 2 }
$Item = $(if ($Lever) { "ccull-lever-$Mission" } else { "ccull-$Mission" }); $Arm = 'ccull'
$Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$Reader = Join-Path $R12Repo "tools\live\readers\$(if ($Lever) { 'readout_logcheck' } else { 'readout_ccull' }).py"
$SpecName = $(if ($Lever) { 'ccull_lever_20261221' } elseif ($Rule -eq '20261215') { 'ccull_observer' } else { 'ccull_observer_20261221' })
$Spec = Join-Path $R12Repo "tools\live\readers\specs\$SpecName.json"
$Mis = $(if ($Mission -eq 'low') { Join-Path $Missions 'census_germany_low.miz' } else { $Heavy })

$st = @(Lead) + @(StartCheck $Item)
$st += Mark 'f1' 60
# the head: PoseRotateDps turns nothing with the installed Quad-Views-Foveated (mix.ps1); the capture layer's program
# sweeps 120 degrees in 6 s (20 degrees a second, as the 12-15 rule says), back and forth, for 40 s.
$st += Step 'simhead' @{ program = 'mode=targets;targets=-60,0|60,0;move_ms=6000;dwell_ms=0' }
$st += Mark 'turn' 40
$st += Step 'simhead' @{ program = 'mode=fixed;x=0;y=0' }
$st += Mark 'f1 again' 10
$st += Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }
$st += Mark 'f2' 60
$st += Step 'mark' @{ label = 'end' }
$armObj = New-Arm $Arm $Mis $st @{} 0
$armObj | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force
$armObj | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$cum = Get-Content -LiteralPath (Join-Path $Live 'block5\cum_heavy.json') -Raw | ConvertFrom-Json
$d3d = [ordered]@{}; foreach ($p in $cum.engineIniPre.D3D.PSObject.Properties) { $d3d[$p.Name] = [string]$p.Value }
$d3d['ComputeCull'] = '1'; $d3d['ComputeCullLogSec'] = '10'; $d3d['SplitFilter'] = '1'
if ($Lever) { $d3d['ComputeCull'] = '3'; $d3d['ComputeCullFloor'] = '0'; $d3d['ComputeCullCheck'] = '61' }
$suite = [ordered]@{ HoldPose = '1'; PoseRotateDps = '0'; BenchEngine = '0'; GpuPassTiming = '0'; GapAttrib = '0'; FrameStartGap = '0'
  SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0' }
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }
  Suite = $suite; Governor = [ordered]@{ Enabled = '0' }; D3D = $d3d; RtMeasure = $cum.engineIniPre.RtMeasure }
$says = $(if ($Lever) { "Compute cull lever ($Mission): the culled draws compared with DCS's own bit for bit, and its render-thread cost (specs\$SpecName.json).", 'Any gain in frame time (no A/B).' }
  else { "Compute cull observer ($Mission): its render-thread cost per heavy frame and the share of the surface's triangles it recognises (specs\$SpecName.json).", 'Any gain (nothing is drawn differently); the cost of the GPU replacement.' })
$s = New-Scenario $Item $says[0] $says[1] @($armObj) $pre `
  @('1 DCS start (~9 min)', 'the simulated head sweeps 20 degrees a second for 40 s', '[Governor] Enabled 0 for this start') 'normal'

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
# A package without the observer cannot answer.
if (Test-Path -LiteralPath $t.Payload) {
  $has = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('compute cull: observer on', [StringComparison]::Ordinal)
  Row 'payload has the observer' $(if ($has) { 'OK' } else { 'FAIL' }) $(if ($has) { '' } else { 'package older than dev/compute-cull-proto' })
  if ($Lever) {
    $lv = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('compute cull lever: ready after', [StringComparison]::Ordinal)
    Row 'payload has the lever' $(if ($lv) { 'OK' } else { 'FAIL' }) $(if ($lv) { '' } else { 'package older than dev/compute-cull-lever' })
  }
  if ($Rule -eq '20261221') {  # the skip's counters: a package from dev/ccull-078 or later
    $skip = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($t.Payload)).Contains('small_odd=', [StringComparison]::Ordinal)
    Row 'payload has the small-draw skip' $(if ($skip) { 'OK' } else { 'FAIL' }) $(if ($skip) { '' } else { 'package older than dev/ccull-078: fly -Rule 20261215 or build a newer one' })
  }
}
Test-Tools @{ 'mission' = $Mis; 'block5\cum_heavy.json' = (Join-Path $Live 'block5\cum_heavy.json'); (Split-Path $Reader -Leaf) = $Reader; "$SpecName.json" = $Spec } @('start_check.py') @('orbit', 'engineini', 'startcheck', 'simhead')
if ($First) { Row 'first start' $(if (Test-Path -LiteralPath $First -PathType Container) { 'OK' } else { 'FAIL' }) $First }
$pl = Write-Filled $Item $s $Out $t.Payload -PreflightOnly:$PreflightOnly
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
$ra = @($Reader, '--spec', $Spec, '--run', '@@ROUND@@') + $(if ($First) { @('--first', $First) } else { @() })
$rc = Invoke-Flight $Item $t.Cli $pl $Out $ra "readout-logcheck-$SpecName.json" -DryRun:$DryRun
exit $rc
