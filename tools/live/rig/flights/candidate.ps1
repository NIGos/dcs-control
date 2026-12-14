#Requires -Version 7
# candidate.ps1 (2026-12-14, test audit Codex A5 / Claude B3): which package a flight result belongs to. Dot-sourced by the r12
# runners (they write live\<item>\last-<item>.json through Write-Last) and by the queues (they read it through Get-Receipt).
# A receipt without a commit and a payload hash, or with another package's, is no result for this queue.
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
# The receipt of $Item written since $Since by this candidate, else $null.
function Get-Receipt([string]$Live, [string]$Item, [datetime]$Since, $Cand) {
  $f = Join-Path $Live "$Item\last-$Item.json"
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
# Is a part done? A measurement may end in any read verdict (GO, NO-GO, REPORT, NOT RESOLVED); a gate part must pass.
function Test-PartDone([string]$Part, [int]$Rc, [string]$Verdict) {
  if ($Rc -or -not $Verdict -or $Verdict -cmatch '^(none|pre-flight|NO DATA|NOT FLOWN|NO READ-OUT|INVALID|KILL|ABORT)|\bFAIL') { return $false }
  if ($Part -in 'rcsmoke', 'verify', 'soak', 'defprofile') { return $Verdict -cmatch 'PASS' -and $Verdict -cnotmatch 'NOT RESOLVED' }
  $true
}
# sgf / sgv / sgs rung ladder: the rungs this candidate already flew INVALID by "not GPU-limited" (Claude B3: 4 starts repeated rung 1).
function Get-DeadRungs([string]$File, [string]$Arm, $Cand) {
  if (-not (Test-Path -LiteralPath $File)) { return @() }
  @(Get-Content -LiteralPath $File | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } } | Where-Object { $_.arm -eq $Arm -and $_.commit -eq $Cand.commit -and $_.payload -eq $Cand.payload } | ForEach-Object { [int]$_.rung } | Sort-Object -Unique)
}
function Add-DeadRung([string]$File, [string]$Arm, [int]$Rung, $Cand, [string]$Round) {
  New-Item -ItemType Directory -Force (Split-Path $File) | Out-Null
  [ordered]@{ arm = $Arm; rung = $Rung; commit = $Cand.commit; payload = $Cand.payload; round = $Round; at = (Get-Date).ToString('s') } | ConvertTo-Json -Compress | Add-Content -LiteralPath $File -Encoding utf8
}
