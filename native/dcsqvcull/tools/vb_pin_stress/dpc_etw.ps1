#Requires -Version 7
# Every DPC of a DCS start with its length, driver and routine (BSOD 2026-12-16). Needs an elevated shell.
#   dpc_etw.ps1 -Start -Trace D:\x\load.etl      before DCS is launched
#   dpc_etw.ps1 -Stop  -Trace D:\x\load.etl      15 s after the first world frames, and always before any other xperf / WPR
#   py -3 -I dpc_etw.py D:\x\load.etl            the reading (no admin)
# Only PROC_THREAD + LOADER + DPC: about 10,000 events a second, 40 bytes each (estimate from the in-flight traces: 120 s
# = 50-60 MB), no stacks, no context switches, so no load on the game's threads worth measuring. A circular file keeps the
# last 512 MB. A start that crashes loses at least what was not yet on the disk (-FlushTimer 1: asked for every second, not
# tried), so dpc_watch.exe runs beside it. It is the one "NT Kernel Logger": a WPR / xperf capture at the same time would end it.
param([switch]$Start, [switch]$Stop, [Parameter(Mandatory)][string]$Trace)
$ErrorActionPreference = 'Stop'
$xperf = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Windows Performance Toolkit\xperf.exe'
if (-not (Test-Path -LiteralPath $xperf)) { throw 'xperf.exe not found (Windows Performance Toolkit).' }
if ($Start -eq $Stop) { throw 'Either -Start or -Stop.' }
$raw = "$Trace.raw"
if ($Start) {
    & $xperf -on 'PROC_THREAD+LOADER+DPC' -f $raw -BufferSize 1024 -MinBuffers 64 -MaxBuffers 128 -FileMode Circular -MaxFile 512 -FlushTimer 1
    if ($LASTEXITCODE) { throw "xperf did not start ($LASTEXITCODE): not elevated, or another kernel trace runs." }
} else {
    & $xperf -stop -d $Trace   # merges the image names into the trace
    if ($LASTEXITCODE) { throw "xperf did not stop the trace ($LASTEXITCODE)." }
    Remove-Item -LiteralPath $raw -Force -ErrorAction SilentlyContinue
}
