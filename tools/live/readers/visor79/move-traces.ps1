# side script of fly-r12-visor79.ps1: the module writes its SymbologyTrace folders beside the developer ini; they go to this start's run folder.
param([Parameter(Mandatory)][string]$Out, [int]$Seconds = 30, [string]$From = (Join-Path $PSScriptRoot '..\engine-visor79\sym_trace'))
$end = (Get-Date).AddSeconds($Seconds); $was = -1; $same = 0
while ((Get-Date) -lt $end -and $same -lt 3) {
  Start-Sleep 2; $n = [long](Get-ChildItem -LiteralPath $From -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum
  if ($n -gt 0 -and $n -eq $was) { $same++ } else { $same = 0 }; $was = $n
}
if ($was -le 0) { 'no traces' | Out-File "$Out.txt"; exit 1 }
$to = Join-Path $Out 'sym_trace'; [void](New-Item -ItemType Directory -Force $to)
Get-ChildItem -LiteralPath $From -Directory | Move-Item -Destination $to -Force
"$([int]($was / 1MB)) MB" | Out-File "$Out.txt"
