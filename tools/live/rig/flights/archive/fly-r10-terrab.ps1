#Requires -Version 7
# fly-r10-terrab.ps1 (2026-12-10): the r10 CPU Opt TERRAIN LOOKUP A/B on DCS 2.9.33.31054. Is our terrain lookup (CPU Opt
# TerrainLookupOpt=1, the flat-hash scan) faster than DCS's own (TerrainLookupOpt=2: the hook runs DCS's original and times
# it in the same counters; r10/integ native/dcs-cpu-opt)? Six DCS starts, each as fly-r10-terrproof.ps1's start (same
# mission census_f4_germany_f2_terrproof.miz, same schedule: the trigger at mission time 60 s destroys / removes map objects),
# with [Log] PerfIntervalSec=1, alternating mode 2 / 1 / 2 / 1 / 2 / 1 (arms t2a t1a t2b t1b t2c t1c).
# How the mode is set per start: the app writes DcsCpuOpt.ini at the profile apply (TerrainLookupOpt = the profile's
# engineCpuOptTerrain, 0 / 1 only; the rig never edits it and nothing here writes under Saved Games). The profile override
# engineCpuOptTerrain=true makes the app write TerrainLookupOpt=1; each arm's tapEnv puts DCSC_CPU_OPT_TERRAIN_MODE=1 or 2
# into DCS's launch environment (the rig's copy of launch.json, as DCSC_RIG_EXT), which CPU Opt reads at its init: it
# overrides an enabled TerrainLookupOpt (never turns an off hook on) and logs "terrain_mode=<m>(env)" in its init line.
# Trial: a trial-r10 copy whose files\components\dcsqvcull\dcs_cpu_opt.dll (+ .sha256, the app refuses a DLL that does not
# match it) is the r10/integ build with TerrainLookupOpt=2; the app itself is trial-r10's (r10/integ c1ab305e).
# Everything else as fly-r10-terrproof.ps1 (pilot profile with freeVram=false, lowerMonitor=false, keepDcsFront=true; FG /
# DLSS as the pilot has them; [Suite] HoldPose=1 only; the watchdog = readout_verify2933.py --early start-up rows).
# Read-out: readout_terrab.py --run <round> (rule PRE-REGISTERED in its docstring before any flight).
#   pwsh -NoProfile -File fly-r10-terrab.ps1 [-Trial <package>] [-Repo <checkout>] [-PreflightOnly] [-DryRun] [-Force]
# Output: live\filled-terrab-<stamp>[-pre|-dry]\ (terrab.json, playlist.json, preflight.md), the rig's round
#   fg-diag\runs\<yyyyMMdd-HHmm> (one arm folder per start), <round>\readout-terrab.md / .json, live\terrab\last-terrab.json.
# Exit 0 ok (read-out written; the verdict is in the json), 2 pre-flight FAIL, 3 the rig made no round, other = the rig's code.
param([string]$Trial = 'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\trial-r10-terrab',
  [string]$Repo = 'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ',
  [switch]$PreflightOnly, [switch]$DryRun, [switch]$Force)
$ErrorActionPreference = 'Stop'
$Item = 'terrab'
$Arms = [ordered]@{ t2a = 2; t1a = 1; t2b = 2; t1b = 1; t2c = 2; t1c = 1 }     # the flying order; pairs (t2x, t1x)
$Live = $PSScriptRoot
$Main = 'E:\Storage\Code Projects\DCSControl'
$FgDiag = Join-Path $Main 'artifacts\motion-study\fg-diag'
$Lane = Join-Path $Main 'artifacts\.lane'
$Ramp = Join-Path $Main 'artifacts\gpu-review\live\missions\census_f4_germany_f2_terrproof.miz'
$MakeMiz = Join-Path $Main 'artifacts\gpu-review\live\missions\make_terrproof_miz.py'
$CpuLog = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Scripts\DcsQvCull\cpu-opt\DcsCpuOpt.log'
$WantCommit = 'c1ab305e'      # the trial app's commit (only the CPU Opt DLL is newer)
$Utf8 = New-Object Text.UTF8Encoding($false)
$stamp = Get-Date -Format 'yyyyMMdd-HHmm'
$Out = $null
for ($k = 1; $k -le 50 -and -not $Out; $k++) {
  $cand = Join-Path $Live "filled-$Item-$stamp$(if ($k -gt 1) { "-$k" })$(if ($PreflightOnly) { '-pre' } elseif ($DryRun) { '-dry' })"
  try { New-Item -ItemType Directory -Path $cand -ErrorAction Stop | Out-Null; $Out = $cand } catch { if (-not (Test-Path -LiteralPath $cand)) { throw } }
}
if (-not $Out) { throw "no free folder filled-$Item-$stamp[-2..-50]" }
function Find-Round([datetime]$Since, [string]$PlaylistPath, [string]$Filled) {   # as run-refly.ps1
  $runsDir = Join-Path $FgDiag 'runs'
  $hits = foreach ($d in @(Get-ChildItem -LiteralPath $runsDir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d{8}-\d{4}' })) {
    $log = Join-Path $d.FullName 'steps-agent.log'
    if (-not (Test-Path -LiteralPath $log)) { continue }
    $lw = (Get-Item -LiteralPath $log).LastWriteTime
    if ($lw -lt $Since) { continue }
    if (Select-String -LiteralPath $log -SimpleMatch -Quiet -Pattern @("(playlist $PlaylistPath)", "$Filled\")) { [pscustomobject]@{ Dir = $d; At = $lw } }
  }
  @($hits | Sort-Object At -Descending | Select-Object -First 1 | ForEach-Object Dir)[0]
}
$report = [Collections.Generic.List[string]]::new()
$fails = 0; $warns = 0
$soft = $(if ($DryRun -or $PreflightOnly) { 'WARN' } else { 'FAIL' })
function Row([string]$What, [string]$State, [string]$Detail = '') {
  if ($State -eq 'FAIL') { $script:fails++ } elseif ($State -eq 'WARN') { $script:warns++ }
  $script:report.Add("| $What | $State | $($Detail -replace '\|', '/') |")
  $c = @{ OK = 'Green'; WARN = 'Yellow'; FAIL = 'Red'; INFO = 'Gray' }[$State]
  Write-Host ("{0,-5} {1}{2}" -f $State, $What, $(if ($Detail) { ": $Detail" })) -ForegroundColor $c
}
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }
function Has-String([byte[]]$Bytes, [string]$s) {   # ASCII or UTF-16LE, as run-block1.ps1
  $hay = [Text.Encoding]::Latin1.GetString($Bytes)
  foreach ($e in @([Text.Encoding]::ASCII, [Text.Encoding]::Unicode)) { if ($hay.Contains([Text.Encoding]::Latin1.GetString($e.GetBytes($s)), [StringComparison]::Ordinal)) { return $true } }
  $false
}
function Step([string]$Do, [hashtable]$More) { $h = [ordered]@{ do = $Do }; foreach ($k in $More.Keys) { $h[$k] = $More[$k] }; [pscustomobject]$h }
function Mark([string]$L, [int]$Sec) { (Step 'mark' @{ label = $L }), (Step 'wait' @{ seconds = $Sec }) }

# ---- the scenario: fly-r10-terrproof.ps1's schedule, one arm per start ------------------------------------------------
$st = @((Step 'orbit' @{ cmd = [ordered]@{ view = 'air'; mode = 'off' }; label = 'F2' }), (Step 'wait' @{ seconds = 15 }),
  (Step 'orbit' @{ cmd = [ordered]@{ view = 'cockpit'; mode = 'off' }; label = 'F1' }), (Step 'wait' @{ seconds = 10 }))
$st += Mark 'proof start' 5                                                          # FLY+~40 s: before the trigger (mission time 60 s, ~FLY+58 s)
$st += Step 'watchdog' @{ item = $Item; reader = '@@LIVE@@\readout_verify2933.py' }     # the start-up rows (ABORT on 2.9.32, a refused hook...)
$st += Mark 'proof trigger window' 75                                                # NO rig action from ~FLY+45 to ~FLY+120 (the frozen rule: newest
                                                                                     # perf line older than 3 x PerfIntervalSec = 3 s here)
$st += Mark 'proof after' 15                                                         # >= 60 s after the trigger: CPU Opt's 30 s interval lines
$st += Step 'mark' @{ label = 'end' }
$i = 0; $w = 0
foreach ($s in $st) { $i++; $s | Add-Member -NotePropertyName at -NotePropertyValue ([Math]::Round(15 + 0.01 * $i, 2)) -Force; if ($s.do -eq 'wait') { $w += [int]$s.seconds } }
$s = Get-Content -LiteralPath (Join-Path $Live 'template.json') -Raw | ConvertFrom-Json
# the arm's tapEnv keeps the template's rig extension: the runner reads DCSC_RIG_EXT from the ARM's tapEnv when it has one
$rigExt = [string]$s.tapEnv.DCSC_RIG_EXT
$armDefs = foreach ($n in $Arms.Keys) {
  $a = [pscustomobject][ordered]@{ name = $n; options = @($false); mission = $Ramp; seconds = [int](15 + $w + 5); schedule = @($st)
    tapEnv = [pscustomobject][ordered]@{ DCSC_RIG_EXT = $rigExt; DCSC_CPU_OPT_TERRAIN_MODE = [string]$Arms[$n] } }
  $a | Add-Member -NotePropertyName estSeconds -NotePropertyValue ([int](5 + 15 + $w + 20)) -Force
  $a
}
$s.name = $Item; $s.mission = $Ramp
$s.measures = 'r10 CPU Opt terrain lookup A/B on DCS 2.9.33.31054 (fly-r10-terrab.ps1): 6 starts on census_f4_germany_f2_terrproof.miz (map objects destroyed / removed at mission time 60 s), TerrainLookupOpt 2 / 1 / 2 / 1 / 2 / 1 by DCSC_CPU_OPT_TERRAIN_MODE; terr_us / terr_calls per start, the mode-2 shadow check (terr_shadow_miss), worst frame time / fps in FLY+55..+80 s. readout_terrab.py: GO / KILL / NOT RESOLVED by its pre-registered rule.'
$s.cannotJudge = 'Other missions (the hook runs only for destroyed / removed map objects); other DCS builds; the cockpit / HUD image.'
$po = $s.profileOverrides
foreach ($n in 'frameGen', 'neuralRendering') { $po.PSObject.Properties.Remove($n) }      # the pilot's own FG / DLSS
foreach ($kv in ([ordered]@{ freeVram = $false; lowerMonitor = $false; engineCpuOptTerrain = $true }).GetEnumerator()) { $po | Add-Member -NotePropertyName $kv.Key -NotePropertyValue $kv.Value -Force }
$s.engineIniPre = [pscustomobject][ordered]@{
  General = [ordered]@{ Beeps = '0' }; Log = [ordered]@{ PerfIntervalSec = '1'; VramIntervalSec = '10' }
  Suite = [ordered]@{ HoldPose = '1' } }
$s.sideEffects = @('6 DCS starts (~160 s after FLY each), DCS kept in front, no other input; simulated head and gaze; held view',
  'the mission destroys / removes map objects near Ramstein (mission only; nothing on disk changes)',
  'pilot profile copy (freeVram off, lowerMonitor off, Faster terrain lookups on), FG / DLSS as the pilot has them',
  'DCS launch environment of the rig copy: DCSC_CPU_OPT_TERRAIN_MODE=1 or 2 per start', 'developer ini: [Suite] HoldPose=1, [Log] PerfIntervalSec=1; no test suite',
  'DcsCpuOpt.log read (never written); the pilot profile re-applied after')
$s | Add-Member -NotePropertyName fgMode -NotePropertyValue 'pilot' -Force
$s | Add-Member -NotePropertyName minFps -NotePropertyValue 15 -Force
$s | Add-Member -NotePropertyName schedule -NotePropertyValue @() -Force
$s | Add-Member -NotePropertyName arms -NotePropertyValue @($armDefs) -Force
$s | Add-Member -NotePropertyName flyOrder -NotePropertyValue @($Arms.Keys) -Force
$s.seconds = $armDefs[0].seconds
$s | Add-Member -NotePropertyName keepDcsFront -NotePropertyValue $true -Force
$each = [Math]::Round(($armDefs[0].estSeconds + 270) / 60.0, 1)
$minutes = [Math]::Round($Arms.Count * $each + ($Arms.Count - 1) * 1.0 + 4, 0)      # + the ready check between items, + the round
Write-Host "== pre-flight $Item ($($Arms.Count) starts, ~$each min each, ~$minutes min in all; trial $Trial)"

# ---- machine state ------------------------------------------------------------------------------------------------
foreach ($p in 'DCS', 'DcsControl') { if (Get-Process $p -ErrorAction SilentlyContinue) { Row "$p closed" $soft "$p is running" } else { Row "$p closed" 'OK' } }
$busy = Join-Path $Lane 'pilot-busy.flag'; $lock = Join-Path $Lane 'quiet.lock'
if (Test-Path -LiteralPath $busy) { Row 'pilot-busy.flag absent' $soft 'the pilot uses the PC: no flight' } else { Row 'pilot-busy.flag absent' 'OK' }
if (Test-Path -LiteralPath $lock) { Row 'quiet.lock absent' $soft "held: $((Get-Content -LiteralPath $lock -TotalCount 1))" } else { Row 'quiet.lock absent' 'OK' }
$prompts = @(Get-Process PickerHost, consent, CredentialUIBroker -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid $($_.Id)" })
Row 'no picker / consent window' $(if ($prompts.Count) { 'WARN' } else { 'OK' }) $(if ($prompts.Count) { "open: $($prompts -join '; ') - close it before the flight" } else { 'none open' })
$free = [Math]::Round((Get-PSDrive E).Free / 1GB)
Row 'free disk on E:' $(if ($free -ge 15) { 'OK' } else { 'FAIL' }) "$free GB (15 GB wanted: 6 starts)"

# ---- the trial package ----------------------------------------------------------------------------------------------
if (-not (Test-Path -LiteralPath $Trial)) { Row 'trial package' 'FAIL' "missing: $Trial (a trial-r10 copy with the TerrainLookupOpt=2 dcs_cpu_opt.dll)"; $Trial = $null }
else { $Trial = (Resolve-Path -LiteralPath $Trial).Path }
$cli = $(if ($Trial) { Join-Path $Trial 'files\DcsVr.Cli.exe' }); $comp = $(if ($Trial) { Join-Path $Trial 'files\components' })
if ($cli -and (Test-Path -LiteralPath $cli)) { Row 'trial CLI' 'OK' "$cli ($((Get-Item -LiteralPath $cli).VersionInfo.FileVersion))" } else { Row 'trial CLI' 'FAIL' "missing: $cli" }
$man = $(if ($Trial) { Join-Path $Trial 'release-manifest.json' })
$mc = ''
if ($man -and (Test-Path -LiteralPath $man)) { $m = Get-Content -LiteralPath $man -Raw | ConvertFrom-Json; $mc = [string]$m.commit; Row 'release manifest' $(if ($mc.StartsWith($WantCommit)) { 'OK' } else { 'FAIL' }) "version $($m.version), commit $mc (want r10/integ ${WantCommit}: the app; CPU Opt checked below)" } else { Row 'release manifest' 'FAIL' "missing: $man" }
$payloadSrc = $(if ($comp) { Join-Path $comp 'dcsqvcull\DcsQvCullPayload.dll' })
$payOk = $payloadSrc -and (Test-Path -LiteralPath $payloadSrc -PathType Leaf)
Row 'trial payload' $(if ($payOk) { 'OK' } else { 'FAIL' }) $(if ($payOk) { "$payloadSrc (sha $((Sha $payloadSrc).Substring(0, 12)); no rebuild: the package as it is)" } else { "missing: $payloadSrc" })
$cpuDll = $(if ($comp) { Join-Path $comp 'dcsqvcull\dcs_cpu_opt.dll' })
if ($cpuDll -and (Test-Path -LiteralPath $cpuDll)) {
  $h = Sha $cpuDll; $want = $(if (Test-Path -LiteralPath "$cpuDll.sha256") { (Get-Content -LiteralPath "$cpuDll.sha256" -Raw).Trim().ToLowerInvariant() })
  Row 'trial CPU Opt == its .sha256' $(if ($h -eq $want) { 'OK' } else { 'FAIL' }) "sha $($h.Substring(0, 12)), .sha256 $(if ($want) { $want.Substring(0, [Math]::Min(12, $want.Length)) } else { 'missing' }) (the app refuses a DLL that does not match)"
  $bytes = [IO.File]::ReadAllBytes($cpuDll)
  foreach ($str in 'DCSC_CPU_OPT_TERRAIN_MODE', 'measure_orig@0x', 'terr_shadow_miss=', 'terrain_mode=') {
    Row "CPU Opt has '$str'" $(if (Has-String $bytes $str) { 'OK' } else { 'FAIL' }) 'the TerrainLookupOpt=2 build (r10/integ native/dcs-cpu-opt)'
  }
} else { Row 'trial CPU Opt' 'FAIL' "missing: $cpuDll" }
if ((Test-Path -LiteralPath $Repo) -and $mc) {
  $null = & git -C $Repo merge-base --is-ancestor 60d8227a $mc 2>$null; $okA = $LASTEXITCODE -eq 0
  Row 'commit 60d8227a (2.9.33 takes 2.9.32 layouts)' $(if ($okA) { 'OK' } else { 'FAIL' }) "in $mc ($Repo)"
} else { Row 'commit 60d8227a' 'WARN' "repo or manifest commit missing: $Repo" }

# ---- DCS, the readers, the rig ------------------------------------------------------------------------------------------
$dl = Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Saved Games\DCS\Logs\dcs.log'
$ver = $(if (Test-Path -LiteralPath $dl) { (Select-String -LiteralPath $dl -Pattern 'APP \(Main\): DCS/(\S+)' | Select-Object -First 1 | ForEach-Object { $_.Matches[0].Groups[1].Value }) })
Row 'DCS of the last start' $(if ($ver -eq '2.9.33.31054') { 'OK' } elseif ($ver) { 'WARN' } else { 'INFO' }) $(if ($ver) { "dcs.log: DCS/$ver (the read-out wants 2.9.33.31054)" } else { 'no dcs.log version line' })
$tools = [ordered]@{
  'rig go-fgdiag.ps1' = Join-Path $FgDiag 'go-fgdiag.ps1'
  'rig runner' = Join-Path $FgDiag 'tools\run-scenario-fgdiag.ps1'
  'live\readout_terrab.py' = Join-Path $Live 'readout_terrab.py'
  'live\readout_verify2933.py (watchdog)' = Join-Path $Live 'readout_verify2933.py'
  'live\early.py' = Join-Path $Live 'early.py'
  'live\exitrule.py' = Join-Path $Live 'exitrule.py'
  "mission $(Split-Path $Ramp -Leaf)" = $Ramp
  'mission builder make_terrproof_miz.py' = $MakeMiz
}
foreach ($k in $tools.Keys) { Row $k $(if (Test-Path -LiteralPath $tools[$k]) { 'OK' } else { 'FAIL' }) $tools[$k] }
$rs = $tools['rig runner']
if (Test-Path -LiteralPath $rs) { foreach ($n in @("'watchdog'", "'mark'", "'orbit'", 'function Keep-DcsFront', "'tapEnv'", 'function Save-CpuOptLog')) { $has = Select-String -LiteralPath $rs -SimpleMatch $n -Quiet; Row "rig runner has $n" $(if ($has) { 'OK' } else { 'FAIL' }) $rs } }
$gn = Join-Path $FgDiag 'go-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $gn) -and (Sha $gn) -ne (Sha $tools['rig go-fgdiag.ps1'])) { Row 'go-fgdiag == .next' 'WARN' 'swap-next.ps1 has not run since the last .next edit' } else { Row 'go-fgdiag == .next' 'OK' }
$rn = Join-Path $FgDiag 'tools\run-scenario-fgdiag.next.ps1'
if ((Test-Path -LiteralPath $rn) -and (Sha $rn) -ne (Sha $rs)) { Row 'rig runner == .next' 'WARN' 'run-scenario-fgdiag.ps1 and its .next twin differ' } else { Row 'rig runner == .next' 'OK' }
$py = & py -3 -I -c "import sys; sys.path.insert(0, r'$Live'); import readout_terrab, readout_verify2933, early, exitrule; print('ok')" 2>&1 | Out-String
Row 'reader imports' $(if ($py.Trim() -eq 'ok') { 'OK' } else { 'FAIL' }) $py.Trim()
$cs = & py -3 -I (Join-Path $Live 'readout_terrab.py') --check-source --repo $Repo 2>&1 | Out-String
Row 'reader literals in the source' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) (($cs -split "`n" | Where-Object { $_ -match '^MISS|literals found' }) -join '; ').Trim()
$mc2 = & py -3 -I $MakeMiz check 2>&1 | Out-String
Row 'proof mission check (make_terrproof_miz.py check)' $(if ($LASTEXITCODE -eq 0) { 'OK' } else { 'FAIL' }) (($mc2 -split "`n" | Where-Object { $_ -match '^(CHECK|DCS luae|zone )' }) -join '; ').Trim()
$cpuBefore = $(if (Test-Path -LiteralPath $CpuLog) { Get-Item -LiteralPath $CpuLog })
Row 'DcsCpuOpt.log (read only)' 'INFO' $(if ($cpuBefore) { "$CpuLog, $($cpuBefore.Length) bytes, last write $($cpuBefore.LastWriteTime.ToString('s'))" } else { "$CpuLog absent now (CPU Opt writes it at its init)" })

# ---- fill ---------------------------------------------------------------------------------------------------------
$eng = Join-Path $Live 'engine-terrab'
$payDst = Join-Path $eng 'payload\DcsQvCullPayload.dll'; $engIni = Join-Path $eng 'DcsQvCull.ini'
if ($PreflightOnly) { Row 'payload copy' 'INFO' "-PreflightOnly: not copied ($payloadSrc -> $payDst at the flight)" }
elseif ($payOk) { New-Item -ItemType Directory -Force (Join-Path $eng 'payload') | Out-Null; Copy-Item -LiteralPath $payloadSrc -Destination $payDst -Force; Row 'payload copy' 'OK' $payDst }
$j = { param($v) ($v | ConvertTo-Json).Trim('"') }
$map = [ordered]@{ '@@PAYLOAD@@' = (& $j $payDst); '@@ENGINE_INI@@' = (& $j $engIni); '@@REPO@@' = (& $j $Repo); '@@LIVE@@' = (& $j $Live) }
$txt = $s | ConvertTo-Json -Depth 20
foreach ($k in $map.Keys) { $txt = $txt.Replace($k, $map[$k]) }
$fp = Join-Path $Out "$Item.json"
[IO.File]::WriteAllText($fp, $txt, $Utf8)
$left = @(Select-String -LiteralPath $fp -Pattern '@@[A-Z_]+@@' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique)
Row 'placeholders filled' $(if ($left.Count) { 'FAIL' } else { 'OK' }) $(if ($left.Count) { "left: $($left -join ', ')" } else { $fp })
$f = Get-Content -LiteralPath $fp -Raw | ConvertFrom-Json
$fpo = $f.profileOverrides
$okFlags = $fpo.freeVram -eq $false -and $fpo.lowerMonitor -eq $false -and $fpo.engineCpuOptTerrain -eq $true -and $f.keepDcsFront -eq $true -and $null -eq $fpo.frameGen -and $null -eq $fpo.neuralRendering -and $f.fgMode -eq 'pilot'
Row 'test flags' $(if ($okFlags) { 'OK' } else { 'FAIL' }) 'freeVram=false, lowerMonitor=false, engineCpuOptTerrain=true (TerrainLookupOpt=1 in the ini), keepDcsFront=true; FG / DLSS / foveated: the pilot''s'
Row 'developer payload / ini' $(if ([string]$fpo.engineDevPayloadPath -eq $payDst -and [string]$fpo.engineDevIniPath -eq $engIni -and [string]$f.engineDevIni -eq $engIni -and $fpo.engineDevMode -eq $true) { 'OK' } else { 'FAIL' }) "$($fpo.engineDevPayloadPath); $($f.engineDevIni)"
$ei = $f.engineIniPre
$okKeys = $ei.Suite.HoldPose -eq '1' -and $ei.Log.PerfIntervalSec -eq '1' -and $null -eq $ei.Shadows -and $null -eq $ei.Suite.FrameStartGap
$okArms = (@($f.arms | ForEach-Object { "$($_.name)=$($_.tapEnv.DCSC_CPU_OPT_TERRAIN_MODE)" }) -join ',') -eq (@($Arms.Keys | ForEach-Object { "$_=$($Arms[$_])" }) -join ',') -and
  @($f.arms | Where-Object { $_.tapEnv.DCSC_RIG_EXT -and (Test-Path -LiteralPath $_.tapEnv.DCSC_RIG_EXT -PathType Leaf) }).Count -eq $Arms.Count
$okSch = $true
foreach ($a in @($f.arms)) {
  $sch = @($a.schedule)
  $okSch = $okSch -and @($sch | Where-Object { $_.do -in 'suite', 'waitsuite' }).Count -eq 0 -and @($sch | Where-Object { $_.do -eq 'watchdog' -and $_.item -eq $Item -and (Test-Path -LiteralPath $_.reader) }).Count -eq 1 -and $a.mission -eq $Ramp
}
Row 'keys / arms / schedule as designed' $(if ($okKeys -and $okArms -and $okSch) { 'OK' } else { 'FAIL' }) "[Log] PerfIntervalSec=1, [Suite] HoldPose=1; arms $(@($f.arms | ForEach-Object { "$($_.name) mode $($_.tapEnv.DCSC_CPU_OPT_TERRAIN_MODE)" }) -join ', '); watchdog, no suite; $(Split-Path $Ramp -Leaf)"
# one playlist item per start: a failed start does not stop the others (keepGoing); the ready check between them
$pl = Join-Path $Out 'playlist.json'
$plItems = @(foreach ($n in $Arms.Keys) { [ordered]@{ scenario = $fp; arms = $n; label = "$Item $n (TerrainLookupOpt $($Arms[$n]))"; minutes = $each } })
[IO.File]::WriteAllText($pl, ([ordered]@{ items = $plItems; pauseSec = 60; readyMinSec = 15; keepGoing = $true; expectedMinutes = [int]$minutes } | ConvertTo-Json -Depth 6), $Utf8)
Row 'estimate' 'INFO' "$($Arms.Count) DCS starts, about $minutes min (each ~$each min: flight ~$($armDefs[0].estSeconds) s no suite + 270 s start; ready checks + round ~$([int]($minutes - $Arms.Count * $each)) min)"
Row 'headset' 'INFO' 'awake recipe: headset on its stand facing the light, screen saver Off, Pimax Play running'
$md = @("# Pre-flight $Item $stamp", '', "trial: $Trial", "payload: $payloadSrc -> $payDst$(if ($PreflightOnly) { ' (not copied: -PreflightOnly)' })", "repo: $Repo", '', '| check | state | detail |', '|---|---|---|') + $report + @('', "FAIL $fails, WARN $warns")
[IO.File]::WriteAllLines((Join-Path $Out 'preflight.md'), $md)
Write-Host "pre-flight: FAIL $fails, WARN $warns -> $(Join-Path $Out 'preflight.md')"
if ($PreflightOnly) { exit $(if ($fails) { 2 } else { 0 }) }
if ($fails -and -not $Force -and -not $DryRun) { Write-Host 'not flying (pre-flight FAIL; -Force to fly anyway)'; exit 2 }

# ---- the flight ---------------------------------------------------------------------------------------------------
try { (Get-Process -Id $PID).PriorityClass = 'Normal' } catch { }    # DCS inherits the rig's priority
$rigStart = (Get-Date).AddSeconds(-2)
$ga = @('-NoProfile', '-File', (Join-Path $FgDiag 'go-fgdiag.ps1'), '-Cli', $cli, '-Playlist', $pl)
if ($DryRun) { $ga += '-DryRun' }
Write-Host "pwsh $($ga -join ' ')"
& pwsh @ga
$rc = $LASTEXITCODE
$round = Find-Round $rigStart $pl $Out
if (-not $round) { Write-Host "the rig made no round folder for $pl (exit $rc)"; exit $(if ($rc) { $rc } elseif ($DryRun) { 0 } else { 3 }) }
Write-Host "round: $($round.FullName) (rig exit $rc)"
Copy-Item -LiteralPath (Join-Path $Out 'preflight.md') -Destination $round.FullName -Force
if ($DryRun) { Write-Host 'dry run: no read-out (nothing flown)'; exit $rc }
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
# CPU Opt's log: the rig copies it into every arm folder before its restore (Save-CpuOptLog, DcsCpuOpt.copy.json); said here
foreach ($n in $Arms.Keys) {
  $armDir = @(Get-ChildItem -LiteralPath (Join-Path $round.FullName 'rig') -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^$Item`_$n`_\d{4}-\d{4}_(on|off)$" } | Sort-Object Name -Descending)[0]
  if (-not $armDir) { Write-Host "$n`: no arm folder (not flown)"; continue }
  $cj = Join-Path $armDir.FullName 'DcsCpuOpt.copy.json'
  if (Test-Path -LiteralPath $cj) { $rm = Get-Content -LiteralPath $cj -Raw | ConvertFrom-Json; Write-Host "$n`: DcsCpuOpt.log kept by the rig (written this start: $($rm.writtenThisStart)$(if ($rm.why) { "; $($rm.why)" }))" }
  else { Write-Host "$n`: no DcsCpuOpt.copy.json in $($armDir.FullName) (the read-out marks the start not usable)" }
}
& py -3 -I (Join-Path $Live 'readout_terrab.py') --run $round.FullName
$rr = $LASTEXITCODE
$vj = Join-Path $round.FullName "readout-$Item.json"
$verdict = $(if (Test-Path -LiteralPath $vj) { [string](Get-Content -LiteralPath $vj -Raw | ConvertFrom-Json).verdict } else { 'NO READ-OUT' })
New-Item -ItemType Directory -Force (Join-Path $Live $Item) | Out-Null
[IO.File]::WriteAllText((Join-Path $Live "$Item\last-$Item.json"), ([ordered]@{ item = $Item; round = $round.FullName; verdict = $verdict; at = (Get-Date).ToString('s') } | ConvertTo-Json), $Utf8)
Write-Host "VERDICT $Item`: $verdict"
exit $(if ($rc) { $rc } else { $rr })
