#Requires -Version 7
# verify-deployed.ps1 (2026-12-11, E/C round, stall-bisect-plan.md amendment ~12:45): read-only. Waits for the next
# DCS.exe start (a pid not in -SkipPid), lets it load for -SettleSec, then hashes the modules DCS actually loaded from our
# components (Cheeky runtime/host/dxgi, Cheeky OpenXR layer, OFXR, PupilShift, quad views, DcsQvCull, cpu_opt, the
# developer payload copy active_*.dll) and matches each against the expected package's components\ (and names the other
# package when a hash belongs to it instead). Writes -Out (json) and prints one summary line.
param([Parameter(Mandatory)][string]$Expect, [Parameter(Mandatory)][string]$Other, [Parameter(Mandatory)][string]$Out,
  [int]$SettleSec = 45, [int]$TimeoutSec = 900, [int[]]$SkipPid = @())
try { (Get-Process -Id $PID).PriorityClass = 'BelowNormal' } catch { }
function Sha([string]$p) { try { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() } catch { '' } }
function Index([string]$root) {
  $h = @{}
  Get-ChildItem -LiteralPath (Join-Path $root 'files\components') -Recurse -File -Include *.dll, *.asi | ForEach-Object {
    $h[(Sha $_.FullName)] = $_.FullName.Substring((Join-Path $root 'files\components').Length + 1) }
  $h
}
$ix = Index $Expect; $ox = Index $Other
$t0 = Get-Date; $p = $null
while (((Get-Date) - $t0).TotalSeconds -lt $TimeoutSec) {
  $p = Get-Process DCS -ErrorAction SilentlyContinue | Where-Object { $_.Id -notin $SkipPid } | Select-Object -First 1
  if ($p) { break }; Start-Sleep -Seconds 2
}
if (-not $p) { "verify-deployed: no DCS start within $TimeoutSec s" ; exit 2 }
Start-Sleep -Seconds $SettleSec
# DcsQvCull and its payload copy load later than the OpenXR layers (mission load): wait up to 300 s more for both
for ($w = 0; $w -lt 150; $w++) {
  $mn = @(try { (Get-Process -Id $p.Id -ErrorAction Stop).Modules.ModuleName } catch { })
  if (-not (Get-Process -Id $p.Id -ErrorAction SilentlyContinue)) { break }
  if (($mn -contains 'DcsQvCull.dll') -and ($mn | Where-Object { $_ -match '^active_\d+\.dll$' })) { break }
  Start-Sleep -Seconds 2
}
$want = '^(CheekyFoveatedDLSS(Runtime|Host)|dxgi|CheekyOpenXRLayer|XR_APILAYER_.*|DcsQvCull|dcs_cpu_opt|active_\d+)\.dll$'
$mods = @()
try { $mods = @((Get-Process -Id $p.Id -ErrorAction Stop).Modules | Where-Object { $_.ModuleName -match $want }) } catch { "verify-deployed: modules of pid $($p.Id) unreadable: $_"; exit 3 }
$rows = foreach ($m in $mods) {
  $s = Sha $m.FileName
  if ($m.ModuleName -ieq 'dxgi.dll' -and $m.FileName -match '\\Windows\\') { continue }   # the system dxgi, not Cheeky's
  if ($m.ModuleName -match '^XR_APILAYER_RIG_') { continue }                               # the rig's capture layer
  $st = $(if ($ix.ContainsKey($s)) { 'OK' } elseif ($ox.ContainsKey($s)) { 'OTHER PACKAGE' } else { 'UNKNOWN' })
  [ordered]@{ module = $m.ModuleName; path = $m.FileName; sha = $s; status = $st; matches = $(if ($ix.ContainsKey($s)) { $ix[$s] } elseif ($ox.ContainsKey($s)) { $ox[$s] } else { '' }) }
}
$bad = @($rows | Where-Object { $_.status -ne 'OK' })
$need = 'CheekyFoveatedDLSSRuntime.dll', 'CheekyOpenXRLayer.dll', 'XR_APILAYER_XRFrameBridge_diagnostic.dll', 'DcsQvCull.dll'
$miss = @($need | Where-Object { $n = $_; -not ($rows | Where-Object { $_.module -ieq $n }) })
$pay = @($rows | Where-Object { $_.module -match '^active_' })
$verdict = $(if ($bad.Count -eq 0 -and $miss.Count -eq 0 -and $pay.Count -ge 1) { 'DEPLOYED OK' } else { 'DEPLOY CHECK FAIL' })
$res = [ordered]@{ pid = $p.Id; started = $p.StartTime.ToString('s'); expect = $Expect; verdict = $verdict; missing = $miss; modules = @($rows) }
[IO.File]::WriteAllText($Out, ($res | ConvertTo-Json -Depth 5))
"verify-deployed pid $($p.Id): $verdict ($(@($rows).Count) modules, $($bad.Count) not from the expected package$(if ($bad) { ': ' + (($bad | ForEach-Object { "$($_.module)=$($_.status)" }) -join ', ') }), missing: $(if ($miss) { $miss -join ', ' } else { 'none' }), payload copies: $($pay.Count))"
