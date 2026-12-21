#Requires -Version 7
# autoexec-line.ps1 (2026-12-21): one line of the pilot's Saved Games\DCS\Config\autoexec.cfg commented out for one DCS start (GitHub #64), and the file
# put back byte for byte. Dot-sourced by fly-r12-ah64hud.ps1 and night-1221.ps1. Nothing else in the file is touched: the rest is a mod's safety block.
# The record ($Record, json) is written BEFORE the file is changed and removed only after the file is back, so a crash at any moment leaves
# either the untouched file or a record that says how to put it back. Bytes are read and written as Latin1, so every line end stays as it is.
$AxMark = '-- night-1221: '
$AxLine = '(?m)^HUD_MFD_after_DLSS[ \t]*=[ \t]*true(?=[ \t]*\r?$)'
function Get-AxSha([string]$File) { (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant() }
# The whole file at once, times kept: written beside it, flushed, then swapped in. DCS or a scanner may hold it for a moment: up to 10 s.
function Write-AxBytes([string]$File, [byte[]]$Bytes, [datetime]$Time) {
  $tmp = "$File.night-1221.tmp"
  $s = [IO.FileStream]::new($tmp, 'Create', 'Write', 'None'); try { $s.Write($Bytes, 0, $Bytes.Length); $s.Flush($true) } finally { $s.Dispose() }
  $end = (Get-Date).AddSeconds(10)
  while ($true) {
    try { [IO.File]::Replace($tmp, $File, [NullString]::Value); break }
    catch { if ((Get-Date) -ge $end) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue; throw }; Start-Sleep -Milliseconds 250 }
  }
  [IO.File]::SetLastWriteTimeUtc($File, $Time)
}
# Comments the line out. Throws, with the file untouched, when the line is not there exactly once or a record of an earlier change is still open.
function Set-AxOff([string]$File, [string]$Record, [string]$BackupDir) {
  if (Test-Path -LiteralPath $Record) { throw "a change of $File is still open ($Record): put it back first" }
  $b = [IO.File]::ReadAllBytes($File); $t = [Text.Encoding]::Latin1.GetString($b)
  if ($t.Contains($AxMark)) { throw "$File already holds the mark '$AxMark'" }
  $m = [regex]::Matches($t, $AxLine); if ($m.Count -ne 1) { throw "'HUD_MFD_after_DLSS = true' stands $($m.Count) times in $File, once expected: not touched" }
  $n = [Text.Encoding]::Latin1.GetBytes($t.Insert($m[0].Index, $AxMark))
  [void][IO.Directory]::CreateDirectory($BackupDir); $bak = Join-Path $BackupDir 'autoexec.cfg.before'
  [IO.File]::WriteAllBytes($bak, $b); $was = Get-AxSha $bak
  if ($was -ne (Get-AxSha $File)) { throw "the backup $bak is not the file: not touched" }
  $time = [IO.File]::GetLastWriteTimeUtc($File)
  $j = [ordered]@{ file = $File; backup = $bak; was = $was; off = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($n)).ToLowerInvariant(); time = $time.ToString('o'); at = (Get-Date).ToString('o') }
  $s = [IO.FileStream]::new($Record, 'CreateNew', 'Write', 'None'); try { $x = [Text.UTF8Encoding]::new($false).GetBytes(($j | ConvertTo-Json)); $s.Write($x, 0, $x.Length); $s.Flush($true) } finally { $s.Dispose() }
  Write-AxBytes $File $n $time
  if ((Get-AxSha $File) -ne $j.off) { throw "$File is not as written; the record $Record stays" }
  $j.off
}
# Puts the file back. ok = it is as it was before (or nothing was open); text says what was found. Safe to call any number of times.
function Restore-Ax([string]$Record) {
  $r = { param($ok, $text) [pscustomobject]@{ ok = $ok; text = $text } }
  if (-not (Test-Path -LiteralPath $Record)) { return & $r $true 'autoexec.cfg: nothing to put back' }
  try {
    $j = Get-Content -LiteralPath $Record -Raw | ConvertFrom-Json -DateKind String
    if (-not $j.file -or -not $j.was) { throw 'the record is not whole' }
    Remove-Item -LiteralPath "$($j.file).night-1221.tmp" -Force -ErrorAction SilentlyContinue
    if (-not (Test-Path -LiteralPath $j.file)) { return & $r $false "autoexec.cfg is gone; NOT made again. The copy: $($j.backup)" }
    $now = Get-AxSha $j.file
    if ($now -eq $j.was) { Remove-Item -LiteralPath $Record -Force; return & $r $true "autoexec.cfg is as it was (SHA-256 $now)" }
    $time = [datetime]::Parse($j.time, $null, 'RoundtripKind')
    if ($now -eq $j.off) {
      if (-not (Test-Path -LiteralPath $j.backup) -or (Get-AxSha $j.backup) -ne $j.was) { throw "the copy $($j.backup) is not the file of before" }
      Write-AxBytes $j.file ([IO.File]::ReadAllBytes($j.backup)) $time
      $now = Get-AxSha $j.file; if ($now -ne $j.was) { throw "SHA-256 $now after the restore, wanted $($j.was)" }
      Remove-Item -LiteralPath $Record -Force; return & $r $true "autoexec.cfg put back, SHA-256 verified ($now)"
    }
    # Somebody else wrote the file meanwhile: his edits stay, only our mark goes.
    $t = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($j.file)); $k = $t.IndexOf($AxMark, [StringComparison]::Ordinal)
    if ($k -ge 0 -and $t.IndexOf($AxMark, $k + 1, [StringComparison]::Ordinal) -lt 0) {
      Write-AxBytes $j.file ([Text.Encoding]::Latin1.GetBytes($t.Remove($k, $AxMark.Length))) ([IO.File]::GetLastWriteTimeUtc($j.file))
      Move-Item -LiteralPath $Record -Destination "$Record.edited-$(Get-Date -Format 'yyyyMMdd-HHmmss')" -Force
      return & $r $true "autoexec.cfg WAS EDITED by somebody else meanwhile: only our mark was removed, the edits stay. The copy of before: $($j.backup)"
    }
    & $r $false "autoexec.cfg was changed by somebody else (SHA-256 $now) and our mark is not in it once: NOT touched. The copy of before: $($j.backup)"
  } catch { & $r $false "autoexec.cfg NOT put back: $($_.Exception.Message) (record: $Record)" }
}
# The change around one round of the rig, as a job beside it. Off: once the round has its own copies ('deploy hashes: ... written' in steps-agent.log, about
# a minute before DCS starts). Back: 5 s after the first mark (DCS stands in the cockpit; it reads the file only when it starts), or at once when the
# runner has ended, so that the rig's finish, some seconds later, applies the pilot's profile over his own file again. $Log: one line each.
function Watch-AxRound([string]$File, [string]$Record, [string]$BackupDir, [string]$Runs, [string]$Mine, [string]$Log, [string]$EndFile, [string]$Dcs = 'DCS', [int]$SettleSec = 5) {
  function Note([string]$m) { [IO.File]::AppendAllText($Log, "$((Get-Date).ToString('o'))`t$m`n") }
  $t0 = Get-Date; $round = $null; $set = $false; $seen = 0; $cockpit = $null; $why = ''
  try {
    while (-not $why) {
      if (Test-Path -LiteralPath $EndFile) { $why = 'the flight script ended'; break }
      if (-not $round) {
        foreach ($d in @(Get-ChildItem -LiteralPath $Runs -Directory -ErrorAction SilentlyContinue | Where-Object { $_.CreationTime -ge $t0.AddMinutes(-1) -and $_.Name -notlike '*-dry' })) {
          if (Select-String -LiteralPath (Join-Path $d.FullName 'steps-agent.log') -SimpleMatch $Mine -Quiet -ErrorAction SilentlyContinue) { $round = $d.FullName; Note "round $round" }
        }
      }
      if ($round) {
        $sl = @(Get-Content -LiteralPath (Join-Path $round 'steps-agent.log') -ErrorAction SilentlyContinue)
        $run = [int](Get-Process $Dcs -ErrorAction SilentlyContinue | Select-Object -First 1).Id
        if (@($sl -match ' runner exit |round FAILED|FINISH DONE').Count) { $why = 'the runner has ended'; break }
        if (-not $set) {
          if (@($sl -match 'deploy hashes: .*written').Count) {
            if ($run) { Note 'NOT OFF: DCS runs already'; return }
            $h = Set-AxOff $File $Record $BackupDir; $set = $true; Note "off $h"
          }
        } else {
          if ($run -and $run -ne $seen) { $seen = $run; Note "dcs-start $(Get-AxSha $File)" }   # the runner may start DCS a second time by itself: the line stays off for that
          if (-not $cockpit -and @(Get-ChildItem -Path (Join-Path $round 'rig\*\marks.tsv') -File -ErrorAction SilentlyContinue | Where-Object { @(Get-Content -LiteralPath $_.FullName).Count -gt 1 }).Count) { $cockpit = Get-Date; Note "cockpit $(Get-AxSha $File)" }
          if ($cockpit -and ((Get-Date) - $cockpit).TotalSeconds -ge $SettleSec) { $why = 'DCS stands in the cockpit' }
        }
      }
      if (-not $why) { Start-Sleep -Milliseconds 400 }
    }
  } catch { Note "ERROR $($_.Exception.Message)"; $why = 'an error' }
  finally { if (Test-Path -LiteralPath $Record) { $x = Restore-Ax $Record; Note "$(if ($x.ok) { 'back' } else { 'NOT BACK' }) ($why) $($x.text)" } }
}
