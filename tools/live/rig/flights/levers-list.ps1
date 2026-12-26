#Requires -Version 7
# levers-list.ps1 (2026-12-21): the list of levers for fly-r12-levers.ps1, read and checked. Dot-sourced by it and by night-1221.ps1.
# 2026-12-23: scene glass (F-16C, low clouds: the GPU is the limit there); the list's own fields rule 'net' (readout_levers.py: any proven net gain counts), defaults 'shipped'
# (fly-r12-levers.ps1: what a user has, not the rig's old start keys); judge interval (the frame interval decides) and cost (a figure, no verdict), both only with rule net.
# Every entry comes back: why = '' when it can fly, else the reason. $Payload: the key names must stand in it (UTF-16, as the module reads its ini); '' = not looked.
# A key whose lever left the engine still stands in the payload, in the module's table of retired keys: it is refused by that table, as the package's commit has it.

# "Section/Key" of every retired key of that commit (a commit from before the table has none); throws when this repository has no such commit.
function Get-RetiredKeys([string]$Commit) {
  $src = $(if ($Commit -match '^[0-9a-f]{7,40}$') { @(& git -C $PSScriptRoot show "${Commit}:native/dcsqvcull/src/main/config.inc" 2>$null) -join "`n" })
  if (-not $src) { throw "native/dcsqvcull/src/main/config.inc of commit '$Commit' cannot be read" }
  [regex]::Matches($src, '\{L"(\w+)", L"(\w+)", kRet\w+, ') | ForEach-Object { "$($_.Groups[1].Value)/$($_.Groups[2].Value)" }
}
function Read-Levers([string]$List, [string]$Payload = '') {
  if (-not (Test-Path -LiteralPath $List)) { return [pscustomobject]@{ name = '(the list)'; scene = ''; why = "$List is not there" } }
  try { $j = Get-Content -LiteralPath $List -Raw | ConvertFrom-Json } catch { return [pscustomobject]@{ name = '(the list)'; scene = ''; why = "$List cannot be read: $($_.Exception.Message)" } }
  $hay = $(if ($Payload -and (Test-Path -LiteralPath $Payload)) { [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Payload)) } else { '' })
  $man = $(if ($hay) { [IO.Path]::GetFullPath((Join-Path $Payload '..\..\..\..\release-manifest.json')) }); $retired = @(); $unknown = ''   # <package>\files\components\dcsqvcull\<payload>
  if ($man -and (Test-Path -LiteralPath $man)) { try { $retired = @(Get-RetiredKeys ([string](Get-Content -LiteralPath $man -Raw | ConvertFrom-Json).commit)) } catch { $unknown = "which keys this package has retired is not known: $($_.Exception.Message)" } }
  $seen = @{}; $n = 0; $culls = @{}   # scenes with an entry on the compute cull
  foreach ($e in @($j.levers)) { if (@(@($e.on.PSObject.Properties.Name) + @($e.start.PSObject.Properties.Name)) -contains 'D3D/ComputeCull') { $culls[[string]$e.scene] = $true } }
  foreach ($e in @($j.levers)) {
    $n++; $why = @($unknown | Where-Object { $_ }); $name = [string]$e.name
    if ($name -notmatch '^[A-Za-z]\w{0,30}$') { $why += "'$name' is no name (letters, digits, _)"; $name = "entry $n" }
    elseif ($name -in 'settle', 'end', 'check') { $why += 'this name is a mark of the rig' } elseif ($seen[$name]) { $why += 'the name stands twice' }; $seen[$name] = $true
    if ($e.scene -notin 'heavy', 'ramp', 'low', 'glass') { $why += "scene '$($e.scene)' is not heavy, ramp, low or glass" }
    $off = @($e.off.PSObject.Properties | Where-Object { $_ }); $on = @($e.on.PSObject.Properties | Where-Object { $_ }); $start = @($e.start.PSObject.Properties | Where-Object { $_ })
    if (-not $on.Count -or (@($off.Name | Sort-Object) -join ' ') -ne (@($on.Name | Sort-Object) -join ' ')) { $why += 'off and on must name the same keys' }
    elseif (-not @($on | Where-Object { [string]$_.Value -ne [string]$e.off.($_.Name) }).Count) { $why += 'off and on are the same' }
    if (@($on.Name) -contains 'D3D/ComputeCull' -and -not ([string]$e.start.'D3D/ComputeCull' -match '^[123]$')) { $why += 'D3D/ComputeCull must be on when DCS starts (start: 1, 2 or 3): the terrain shaders are known only then' }
    if (@(@($on.Name) + @($start.Name)) -like 'D3D/StereoTerrain*' -and $culls[[string]$e.scene]) { $why += 'the compute cull is in the same start: the stereo prototype stands aside for it' }
    foreach ($p in $off + $on + $start) {
      if ($p.Name -notmatch '^\w+/\w+$') { $why += "'$($p.Name)' is not Section/Key" } elseif ([string]$p.Value -notmatch '^[\w.+-]+$') { $why += "$($p.Name): value '$($p.Value)'" }
      elseif ($hay -and -not $hay.Contains((@(($p.Name -split '/')[1].ToCharArray()) -join "`0") + "`0", [StringComparison]::Ordinal)) { $why += "the package does not know the key $($p.Name)" }
      elseif ($p.Name -in $retired) { $why += "$($p.Name) is retired in this package: its lever left the engine" }
    }
    $min = 0.0; if (-not [double]::TryParse([string]$e.minutes, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$min) -or $min -lt 1 -or $min -gt 12) { $why += "minutes '$($e.minutes)' is not 1 to 12" }
    $warm = 0; if ($null -ne $e.warmSec -and (-not [int]::TryParse([string]$e.warmSec, [ref]$warm) -or $warm -lt 0 -or $warm -gt 90)) { $why += "warmSec '$($e.warmSec)' is not 0 to 90" }
    if ($e.judge -in 'interval', 'cost') { if ($j.rule -ne 'net') { $why += "judge '$($e.judge)' needs rule net in the list" } }
    elseif ($e.judge -and ($e.judge -ne 'gbuffer' -or -not (([int]($e.start.'D3D/BillboardVbSpreadTiming')) -band 1))) { $why += "judge '$($e.judge)' is not gbuffer with D3D/BillboardVbSpreadTiming 1 at the start" }
    [pscustomobject]@{ name = $name; judge = [string]$e.judge; rule = [string]$j.rule; defaults = [string]$j.defaults; scene = $(if ($e.scene -in 'heavy', 'ramp', 'low', 'glass') { [string]$e.scene } else { '' }); off = $e.off; on = $e.on; start = $(if ($e.start) { $e.start } else { [pscustomobject]@{} })
      minutes = $min; warmSec = $warm; cycles = [Math]::Max(2, [int][Math]::Floor($min * 60 / (80 + $warm))); why = (@($why | Select-Object -Unique) -join '; ') }
  }
}
