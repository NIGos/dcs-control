#Requires -Version 7
# live-ready review B1 (2026-12-08): a real test that go-fgdiag passes a playlist item's clickFly to the runner. It takes
# go-fgdiag's own playlist parser (the body of `if ($Playlist) { ... }`) and its Runner-Args function out of the script's
# syntax tree, runs them on a two-item test playlist (one with "clickFly": true, one without) and checks that the
# runner's arguments hold -ClickFly for the first item only. Nothing is started.
#   pwsh -NoProfile -File test-clickfly-passthrough.ps1 -GoFgdiag <go-fgdiag.ps1 or .next.ps1>
# Exit 0 = passthrough works; 1 = it does not (the reason is printed); 2 = the script could not be read.
param([Parameter(Mandatory)][string]$GoFgdiag)
$ErrorActionPreference = 'Stop'
$tok = $null; $err = $null
try { $ast = [System.Management.Automation.Language.Parser]::ParseFile($GoFgdiag, [ref]$tok, [ref]$err) } catch { Write-Host "cannot parse ${GoFgdiag}: $_"; exit 2 }
if ($err.Count) { Write-Host "parse errors in ${GoFgdiag}: $($err[0].Message)"; exit 2 }
$ifs = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.IfStatementAst] -and $n.Clauses[0].Item1.Extent.Text -eq '$Playlist' }, $true) | Select-Object -First 1
$fn = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Runner-Args' }, $true) | Select-Object -First 1
if (-not $ifs) { Write-Host 'no `if ($Playlist) { ... }` playlist parser found'; exit 1 }
if (-not $fn) { Write-Host 'no Runner-Args function found'; exit 1 }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("clickfly-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $tmp | Out-Null
try {
  $sc = Join-Path $tmp 'scenario.json'; '{"name":"t","arms":[{"name":"a"}]}' | Set-Content -LiteralPath $sc
  $Playlist = Join-Path $tmp 'playlist.json'
  @{ items = @(@{ scenario = $sc; arms = 'a'; label = 'with'; clickFly = $true }, @{ scenario = $sc; arms = 'a'; label = 'without' }); pauseSec = 1 } |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $Playlist
  # the parser's free variables: harmless stand-ins (nothing here starts a process)
  $items = @(); $plPause = $null; $plKeep = $false; $plReadyMin = $null; $plMinutes = $null
  $OfxrDll = ''; $TapDir = ''; $AllowInput = $false; $KeepDcsFront = $false
  $Runner = 'runner.ps1'; $Cli = 'cli.exe'; $RigTools = $tmp; $Root = $tmp; $Busy = Join-Path $tmp 'busy.flag'
  $body = $ifs.Clauses[0].Item2.Extent.Text; $body = $body.Substring(1, $body.Length - 2)   # the block without its braces
  . ([scriptblock]::Create($body))
  . ([scriptblock]::Create($fn.Extent.Text))
  if ($items.Count -ne 2) { Write-Host "the parser gave $($items.Count) item(s) from a 2-item playlist"; exit 1 }
  $a1 = @(Runner-Args $items[0] $tmp $tmp); $a2 = @(Runner-Args $items[1] $tmp $tmp)
  $ok1 = $a1 -contains '-ClickFly'; $ok2 = -not ($a2 -contains '-ClickFly')
  Write-Host "item clickFly=true -> -ClickFly $(if ($ok1) { 'passed' } else { 'MISSING' }); item without clickFly -> $(if ($ok2) { 'none (ok)' } else { '-ClickFly (WRONG)' })"
  exit $(if ($ok1 -and $ok2) { 0 } else { 1 })
} catch {
  Write-Host "the extracted parser failed: $_"; exit 1
} finally {
  Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
