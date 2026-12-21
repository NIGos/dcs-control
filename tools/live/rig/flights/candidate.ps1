#Requires -Version 7
# candidate.ps1 (2026-12-14, test audit Codex A5 / Claude B3): which package a flight result belongs to. Dot-sourced by the r12
# runners (they write live\<item>\last-<item>.json through Write-Last) and by the queues (they read it through Get-Receipt).
# A receipt without a commit and a payload hash, or with another package's, is no result for this queue.
# Programs that must not run in a test flight (the pilot, 2026-12-16): TobiiGameHub.exe (1.1 cores in two flights), and an open TeamViewer session, which is
# TeamViewer_Desktop.exe. Only named: no script closes them. The Tobii services stay, the headset's eye tracking needs them. DCSC_DISTURBERS: tests only.
function Get-Disturbers {
  $n = @($(if ($env:DCSC_DISTURBERS) { $env:DCSC_DISTURBERS -split ',' } else { 'TobiiGameHub', 'TeamViewer_Desktop' }))
  @(Get-Process $n -ErrorAction SilentlyContinue | ForEach-Object ProcessName | Sort-Object -Unique)
}
# What the stall recorder of these rounds saw (dpc.log of every start; run-scenario-fgdiag.ps1): one sentence for beside the verdict, never a verdict. '' = no record.
function Get-StallNote([string[]]$Round) {
  $logs = @($Round | ForEach-Object { Get-ChildItem -LiteralPath (Join-Path $_ 'rig') -Recurse -Filter 'dpc.log' -File -ErrorAction SilentlyContinue }); if (-not $logs.Count) { return '' }
  $max = 0; $n = 0; $at = @()
  foreach ($l in $logs) { foreach ($x in @(Get-Content -LiteralPath $l.FullName -ErrorAction SilentlyContinue)) {
      if ($x -match 'longest burst (\d+) ms') { $max = [Math]::Max($max, [int]$Matches[1]) }
      elseif ($x -match '^(\S+) dpc_watch: RUNNING for (\d+) ms now on CPU (\d+)') { $max = [Math]::Max($max, [int]$Matches[2]); if ([int]$Matches[2] -ge 100 -and [int]$Matches[2] -lt 240) { $n++; $at += "$($Matches[1].Substring(0, 8)) CPU $($Matches[3])" } } } }
  "driver stalls: $(if ($n) { "$n OF 100 ms OR MORE, longest $max ms ($(@($at | Select-Object -First 3) -join ', '))" } else { "none of 100 ms or more, longest $max ms" }), $($logs.Count) start(s)"
}
# Starts of these rounds with D3D12Core.dll outside 7FF... (run.json d3d12core, d3d12core.ps1): always named beside the verdict. '' = none.
function Get-StartNote([string[]]$Round) {
  $n = @(foreach ($q in $Round) { foreach ($f in @(Get-ChildItem -Path (Join-Path $q 'rig\*\run.json') -File -ErrorAction SilentlyContinue)) {
        try { $j = Get-Content -LiteralPath $f.FullName -Raw | ConvertFrom-Json } catch { continue }
        if ($j.d3d12core.outside) {      # with what the fix itself wrote (af31f8f0)
          $x = @(Select-String -Path (Join-Path $f.DirectoryName 'cheeky\CheekyFoveatedDLSS-Standalone.log') -Pattern 'D3D12Core\.dll is loaded at .*?(\d of 2 address blocks)', '(\d+ kept address block\(s\) given back)' -ErrorAction SilentlyContinue | ForEach-Object { $_.Matches[0].Groups[1].Value })
          "$(Split-Path $f.DirectoryName -Leaf): D3D12Core.dll at $($j.d3d12core.base), $($j.d3d12core.action); the fix's lines: $(if ($x.Count) { $x -join ', ' } else { 'none' })" } } })
  $(if ($n.Count) { "STARTS WITH D3D12Core.dll OUTSIDE 7FF: $($n -join '; ')" } else { '' })
}
function Get-Candidate([string]$Trial) {
  $man = Join-Path $Trial 'release-manifest.json'; $pay = Join-Path $Trial 'files\components\dcsqvcull\DcsQvCullPayload.dll'
  $c = ''; try { $c = [string](Get-Content -LiteralPath $man -Raw -ErrorAction Stop | ConvertFrom-Json).commit } catch { }
  $h = $(if (Test-Path -LiteralPath $pay) { (Get-FileHash -LiteralPath $pay -Algorithm SHA256).Hash.ToLowerInvariant() } else { '' })
  [pscustomobject]@{ commit = $c; payload = $h; trial = $Trial }
}
function Write-Last([string]$File, [string]$Item, [string]$Round, [string]$Verdict, [string]$Trial, [string]$FlownPayload) {
  $c = Get-Candidate $Trial
  if ($FlownPayload -and (Test-Path -LiteralPath $FlownPayload)) { $c.payload = (Get-FileHash -LiteralPath $FlownPayload -Algorithm SHA256).Hash.ToLowerInvariant() }
  New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
  $r = [ordered]@{ item = $Item; round = $Round; verdict = $Verdict; at = (Get-Date).ToString('s'); commit = $c.commit; payload = $c.payload }
  [IO.File]::WriteAllText($File, ($r | ConvertTo-Json), [Text.UTF8Encoding]::new($false))
}
# The receipt of $Item written since $Since by this candidate, else $null. A background flight has a file of its own (last-<item>-background.json, -Background):
# it is an early look and never stands for the flight the release needs, nor takes the place of that one's receipt (2026-12-16).
function Get-Receipt([string]$Live, [string]$Item, [datetime]$Since, $Cand, [switch]$Background) {
  $f = Join-Path $Live "$Item\last-$Item$(if ($Background) { '-background' }).json"
  if (-not (Test-Path -LiteralPath $f) -or -not $Cand.commit -or -not $Cand.payload) { return $null }
  try { $j = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json; if ([datetime]$j.at -ge $Since.AddSeconds(-1) -and $j.commit -eq $Cand.commit -and $j.payload -eq $Cand.payload) { return $j } } catch { }
  $null
}
# '' = open; else why this candidate may not fly on (no verify PASS of its own today).
function Get-VerifyStop([string]$Live, $Cand) {
  $j = Get-Receipt $Live 'verifyr12' (Get-Date).Date $Cand
  if ($j -and [string]$j.verdict -match '^PASS') { return '' }
  "verify $(if ($j) { "verdict '$($j.verdict)'" } else { 'not flown today' }) for commit '$($Cand.commit)' payload '$(([string]$Cand.payload).PadRight(12).Substring(0, 12).Trim())'"
}
# Is a part done? A measurement may end in any read verdict (GO, NO-GO, KILL, REPORT, NOT RESOLVED); a release part must pass. UNDECIDED: the same start once more, by hand (-First).
# KILL is the reader's word, also with a runner that ended in an error: an end of DCS that says nothing about the key reads NO DATA (2026-12-16:
# tprefetch's KILL was listed as "not done" and would have flown again).
function Test-PartDone([string]$Part, [int]$Rc, [string]$Verdict) {
  if ($Verdict -cmatch '\(background\)' -and $Part -in 'rcsmoke', 'verify', 'soak', 'defprofile', 'stock') { return $false }   # a report: the one in front is still owed
  if ($Verdict -cmatch '^KILL\b') { return $Part -notin 'rcsmoke', 'verify', 'soak', 'defprofile', 'stock' }
  if ($Rc -or -not $Verdict -or $Verdict -cmatch '^(none|pre-flight|NO DATA|NOT FLOWN|NO READ-OUT|INVALID|UNDECIDED|ABORT)|\bFAIL') { return $false }
  if ($Part -in 'rcsmoke', 'verify', 'soak', 'defprofile') { return $Verdict -cmatch 'PASS' -and $Verdict -cnotmatch 'NOT RESOLVED' }
  $true
}
# A background smoke or soak that passed: nothing is wrong, and nothing is done for the release. $Rc 4: a queue's word for exactly this.
function Test-BackgroundReport([int]$Rc, [string]$Verdict) { $Rc -in 0, 4 -and $Verdict -cmatch '^(SMOKE|SOAK) PASS \(background\)' }
# sgf / sgv / sgs rung ladder: the rungs this candidate already flew INVALID by "not GPU-limited" (Claude B3: 4 starts repeated rung 1).
function Get-DeadRungs([string]$File, [string]$Arm, $Cand) {
  if (-not (Test-Path -LiteralPath $File)) { return @() }
  @(Get-Content -LiteralPath $File | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } } | Where-Object { $_.arm -eq $Arm -and $_.commit -eq $Cand.commit -and $_.payload -eq $Cand.payload } | ForEach-Object { [int]$_.rung } | Sort-Object -Unique)
}
function Add-DeadRung([string]$File, [string]$Arm, [int]$Rung, $Cand, [string]$Round) {
  New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
  [ordered]@{ arm = $Arm; rung = $Rung; commit = $Cand.commit; payload = $Cand.payload; round = $Round; at = (Get-Date).ToString('s') } | ConvertTo-Json -Compress | Add-Content -LiteralPath $File -Encoding utf8
}
# The smoke flight's word on each research key (fly-r12-smoke.ps1), one line per key and flight, newest last. It holds for the payload that was flown and no other.
function Get-SmokeFile([string]$Live) { Join-Path $Live 'keysmoke\keys.jsonl' }
function Add-Smoke([string]$Live, [string]$Key, [string]$Verdict, [string]$Payload, [string]$Round) {
  $f = Get-SmokeFile $Live; New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null
  [ordered]@{ key = $Key; verdict = $Verdict; payload = $Payload; round = $Round; at = (Get-Date).ToString('s') } | ConvertTo-Json -Compress | Add-Content -LiteralPath $f -Encoding utf8
}
# '' = the key WORKS in this payload; else why a long flight with it may not start.
function Get-SmokeStop([string]$Live, [string]$Key, $Cand) {
  $f = Get-SmokeFile $Live
  $j = @($(if (Test-Path -LiteralPath $f) { Get-Content -LiteralPath $f | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } } }) | Where-Object { $_.key -eq $Key -and $Cand.payload -and $_.payload -eq $Cand.payload })
  if (-not $j.Count) { return "$Key has no smoke flight with this payload (fly-r12-smoke.ps1)" }
  if ($j[-1].verdict -cne 'WORKS') { return "$Key is '$($j[-1].verdict)' in the smoke flight of this payload ($($j[-1].round))" }
  ''
}
