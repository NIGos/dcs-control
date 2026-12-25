#Requires -Version 7
# fly-r12-vrsceil.ps1 (2026-12-24, written before any flight): the most that coarse shading (VRS) can save on the card in the cockpit view, with the engine's own probe ([Suite] VrsProbe, vrs_probe.h).
# Rule: under 0.5 ms saved with everything coarse = VRS is closed for good (artifacts\research-2026-12-24\VRS\REPORT.md: 25 to 39 % of it could be had without a visible loss). Bounds: readout_vrsceil.py.
# The picture is coarse while a block is on: a measurement, nobody looks at it.
#   One start, F-4E parked in the heavy mission, cockpit, head fixed. Arm A2 only: every raster pass before DLSS at 2x2 over the whole of both focus views. The other arms (G-buffer alone, SSAO alone, cascades)
#   do not change the rule. Quartet OFF ON ON OFF / ON OFF OFF ON, blocks of 5 s behind 1.5 s of settling = 26 s.
#   Gate: a suite of one quartet; the probe must have started, without NvAPI failures, and the focus views' SSAO pixel shader runs must fall to 0.45 or less (0.25 expected), else the start ends. Then -Repeats
#   quartets (8). About 6.5 min flown, 10 min with DCS's start and end.
# Package   any package of this commit, PLUS the payload of a research build of the same source: the probe is not in a shipped one. In the worktree of that source:
#       pwsh -NoProfile -File scripts\build-dcsqvcull.ps1 -Research -BuildOnly
#   gives artifacts\native\dcsqvcull-dev\DcsQvCullPayload.dll there; name it with -Payload. The script flies it as the developer payload; the package stays as it is.
#   pwsh -NoProfile -File fly-r12-vrsceil.ps1 -Trial <package> -Commit <sha prefix> -Payload <research DcsQvCullPayload.dll> [-Repeats 8] [-PreflightOnly] [-DryRun] [-Force]
param([Parameter(Mandatory)][string]$Trial, [Parameter(Mandatory)][string]$Commit, [string]$Payload = '', [ValidateRange(5, 16)][int]$Repeats = 8, [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$MenuStart = $true   # read by fly-r12-lib.ps1 New-Scenario
. (Join-Path $PSScriptRoot 'fly-r12-lib.ps1')
$R12Commit = $Commit; $Item = 'vrsceil'; $Reader = 'readout_vrsceil.py'; $Out = New-OutDir $Item -Pre:$PreflightOnly -Dry:$DryRun
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
$st = @(Lead) + @(Mark 'vrs settle' 45) + @(Mark 'vrs gate' 1) + @(Step 'suite' @{}) + @(Step 'waitsuite' @{ seconds = 120; count = 1 }) + @(Step 'watchdog' @{ item = $Item; reader = "@@LIVE@@\$Reader" })
$st += @(KeyStep 'Suite' @{ VrsProbeRepeats = "$Repeats" }) + @(Step 'wait' @{ seconds = 4 }) + @(Mark 'vrs blocks' 1) + @(Step 'suite' @{}) + @(Step 'waitsuite' @{ seconds = 26 * $Repeats + 90; count = 2 }) + @(Mark 'end' 3)
$prof = @{ frameGen = 'Off'; neuralRendering = $false; foveatedDlss = $false; colorMode = 'Off' }
foreach ($k in 'engineCpuOptInflate', 'engineCpuOptTerrain', 'engineCpuOptGroundRoutes', 'engineCpuOptLowPowerPacer', 'cpuBoost', 'gazeDof', 'gVision', 'binauralAudio', 'depthBoost', 'farDepth', 'peripheryStability', 'dlssImprovements') { $prof[$k] = $false }
$suites = 2 * 25 + 26 * (1 + $Repeats)   # s: per suite about 25 s of start and base list
$arm = New-Arm 'v' $Heavy $st $prof ($suites + 60)
$arm | Add-Member -NotePropertyName simHead -NotePropertyValue 'mode=fixed;x=0;y=0' -Force; $arm | Add-Member -NotePropertyName simHeadBase -NotePropertyValue 'origin' -Force
$pre = [ordered]@{ General = [ordered]@{ Beeps = '0' }; Water = [ordered]@{ SkipHiddenWater = '0' }; Log = [ordered]@{ PerfIntervalSec = '2'; VramIntervalSec = '10' }; Model = [ordered]@{ ShadowInstancing = '1' }; Governor = [ordered]@{ Enabled = '0' }
  D3D = [ordered]@{ EmptyItemSkip = '0'; ComputeCull = '0'; TreeCull = '0'; Meter = '0' }
  Suite = [ordered]@{ HoldPose = '1'; Quick = '1'; BenchEngine = '0'; GpuPassTiming = '0'; GpuPassStats = '0'; GapAttrib = '0'; FrameStartGap = '0'; SrvSpanCount = '0'; BenchSplitFilter = '0'; SplitFilterVerify = '0'; GBufferRecVerify = '0'
    VrsProbe = '5'; VrsProbeArms = '0x04'; VrsProbeRate = '2x2'; VrsProbeViews = '0xC'; VrsProbeRepeats = '1'; VrsProbeSettleMs = '1500'; VrsProbeStartDelay = '10'; VrsProbeImage = '0' } }
$s = New-Scenario $Item "GPU time saved with every raster pass before DLSS at 2x2 in both focus views, $(1 + $Repeats) quartets of the engine's VRS probe (readout_vrsceil.py)." `
  'What could be had without a visible loss; the picture; other scenes and views.' @($arm) $pre @('1 DCS start from the main menu', 'research payload of the engine', 'the picture is coarse in the ON blocks', 'FG off, DLSS 5 off') 'normal'
foreach ($k in $prof.Keys) { $s.profileOverrides | Add-Member -NotePropertyName $k -NotePropertyValue $prof[$k] -Force }

Write-Host "== pre-flight $Item (trial $Trial, commit $Commit)"
Test-Machine $soft
$t = Test-Trial $Trial @()
$pay = $(if ($Payload) { $Payload } else { $t.Payload })
Row 'research payload given' $(if ($Payload -and (Test-Path -LiteralPath $Payload)) { 'OK' } else { 'FAIL' }) $(if ($Payload) { $Payload } else { "-Payload is missing; looked at the package's own instead" })
$hay = $(if (Test-Path -LiteralPath $pay) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($pay)) } else { '' })
Row 'the payload has the VRS probe' $(if ($hay.Contains('vrs probe block %d/%d', [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) $(if ($hay.Contains('vrs probe: not in this build', [StringComparison]::Ordinal)) { 'a shipped build: scripts\build-dcsqvcull.ps1 -Research' } else { $pay })
foreach ($k in 'VrsProbeArms', 'VrsProbeRepeats', 'VrsProbeViews') { Row "the payload knows $k" $(if ($hay.Contains((@($k.ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { 'OK' } else { 'FAIL' }) '' }
Test-Tools @{ 'mission' = $Heavy } @($Reader, 'readout_cascskip.py', 'early_generic.py') @('engineini', 'suite', 'waitsuite', 'orbit', 'simhead')
$self = & py -3 -I -X utf8 (Join-Path $Live $Reader) --selftest 2>&1 | Select-Object -Last 1 | Out-String; Row 'reader self-test' $(if ($LASTEXITCODE) { 'FAIL' } else { 'OK' }) $self.Trim()
$pl = Write-Filled $Item $s $Out $pay -PreflightOnly:$PreflightOnly
$w = [int](@($st | Where-Object do -eq 'wait') | Measure-Object seconds -Sum).Sum; $fly = 15 + $w + $suites + 20 + 15; $min = [Math]::Round((117 + $fly + 80 + 25) / 60, 1)
$j = Get-Content -LiteralPath $pl -Raw | ConvertFrom-Json; $j.items[0].minutes = $min; [IO.File]::WriteAllText($pl, ($j | ConvertTo-Json -Depth 6), $Utf8)
Row 'length' 'INFO' "$([Math]::Round($fly / 60, 1)) min flown, about $min min from start to end"
Write-Preflight $Item $Out $Trial
if ($PreflightOnly) { exit $(if ($script:fails) { 2 } else { 0 }) }
if ($script:fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL)'; exit 2 }
exit (Invoke-Flight $Item $t.Cli $pl $Out @((Join-Path $Live $Reader), '--run', '@@ROUND@@') "readout-$Item.json" -DryRun:$DryRun)
