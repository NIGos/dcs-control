# far-steps.ps1 (2026-12-23): F1's steps for a flight (research F\TONIGHT.md), dot-sourced behind fly-r12-lib.ps1 by fly-r12-rtcore.ps1 -Tail b and fly-r12-f1.ps1.
# The terrain counters are in already (EmptyItemSkip 0, [Diag] TerrainItems / Scope / Merge 1). A capture: 24 frames of both peripheries in a row, then the folder is moved into the round.
function FarCount([int]$Sec = 120) { @(KeyStep 'Diag' @{ TerrainItemsFar = '1' }) + @(Mark 'far count' $Sec) }
function FarShots([string]$Name) {
  @(KeyStep 'Diag' @{ TerrainItemsFarShots = '24' }) + @(Mark "far shots $Name" 45) + @(KeyStep 'Diag' @{ TerrainItemsFarShots = '0' }) +
    @(Step 'sidescript' @{ script = '@@LIVE@@\far-shots-move.ps1'; name = "far_$Name"; seconds = 40 }) + @(Mark "far shots $Name over" 25)
}
$FarTurn = 'mode=targets;targets=-30,0|30,0;move_ms=3000;dwell_ms=0'; $FarStill = 'mode=fixed;x=0;y=0'   # 20 degrees a second
