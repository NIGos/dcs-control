# R94 text-only trace, one session at a time. Never emit an allow-list.
# Even a constant MVP can carry moving vertices. A changing projection can
# move a fixed origin. Report observations in NDC, not inferred semantics.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Session)
$ErrorActionPreference='Stop'
$frames=@(Get-ChildItem -LiteralPath $Session -File -Filter 'frame_*.txt')
if (!$frames.Count) { throw 'No frame traces. Aggregate cockpit counters contain no run identity.' }
$seen=@{}
$rows=[Collections.Generic.List[object]]::new()
$sessionId=$null
foreach ($file in $frames) {
    $frame=$null
    $view=-1
    foreach ($line in [IO.File]::ReadAllLines($file.FullName)) {
        if ($line -cmatch '^F (\d+) qpc \d+ session (\d+)$') {
            if ($null -ne $frame -or $seen.ContainsKey($Matches[1]) -or
                ($null -ne $sessionId -and $sessionId -ne $Matches[2])) { throw 'Duplicate frame or mixed sessions' }
            $frame=$Matches[1]
            $sessionId=$Matches[2]
            $seen[$frame]=$true
        } elseif ($line -cmatch '^R ') {
            if ($view -ge 0) { throw 'Unclosed HDR replay' }
            if ($line -cmatch '^R ([0-3]) H ') {
                if ($null -eq $frame) { throw 'Missing frame header' }
                $view=[int]$Matches[1]
                $draws=@{}
                $last=0
            }
        } elseif ($line -cmatch '^H ') {
            if ($line -cnotmatch '^H ([0-3]) (\d+) (\d+) ([0-9a-f]{16})$' -or
                [int]$Matches[1] -ne $view -or [int]$Matches[2] -le $last) { throw 'Invalid helmet draw' }
            $last=[int]$Matches[2]
            $row=[pscustomobject]@{Frame=$frame; View=$view; Draw=$last; C8=[int]$Matches[3]; Token=$Matches[4]
                Uploads=0; X=$null; Y=$null}
            $draws[$last]=$row
            $rows.Add($row)
        } elseif ($line -cmatch '^M ') {
            $fields=$line.Split(' ')
            if ($view -lt 0 -or $fields.Count -ne 20 -or [int]$fields[1] -ne $view -or
                !$last -or [int]$fields[2] -ne $last) { throw 'Orphan or incomplete matrix' }
            $row.Uploads++
            $m=[double[]]$fields[4..19]
            foreach ($value in $m) {
                if ([double]::IsNaN($value) -or [double]::IsInfinity($value)) { throw 'Invalid matrix' }
            }
            if ($fields[3] -eq '1' -and $m[15] -gt 1e-6) {
                $row.X=$m[12]/$m[15]
                $row.Y=$m[13]/$m[15]
            }
        } elseif ($view -ge 0 -and $line -cmatch '^D (-?\d+) drawn (.*)$') {
            if ([int]$Matches[1] -ne $view) { throw 'Wrong replay view' }
            $index=0
            $count=0
            foreach ($run in $Matches[2].Trim().Split(' ')) {
                if ($run -eq '-') { continue }
                if ($run -cnotmatch '^(\d+)\.(\d+)x(\d+)$') { throw 'Truncated draw list' }
                $n=[int]$Matches[3]
                if ($n -lt 1 -or $index+$n -gt 65535) { throw 'Invalid draw count' }
                if ($Matches[1] -eq '2') {
                    for ($j=1;$j -le $n;$j++) {
                        if (!$draws.ContainsKey($index+$j) -or $draws[$index+$j].C8 -ne [int]$Matches[2]) {
                            throw 'Type-2 draw missing or mismatched'
                        }
                        $count++
                    }
                }
                $index+=$n
            }
            if ($count -ne $draws.Count) { throw 'Extra helmet draw' }
            $view=-1
        }
    }
    if ($null -eq $frame -or $view -ge 0) { throw 'Incomplete frame' }
}
if (!$rows.Count) { throw 'No type-2 observations' }
foreach ($group in ($rows | Group-Object View,Token)) {
    $first=$group.Group[0]
    $bad=@($group.Group | Where-Object { $_.Uploads -ne 1 -or $null -eq $_.X }).Count
    $unique=@($group.Group.Frame | Sort-Object -Unique).Count
    $status='incomplete'
    $dx=$dy=$null
    if ($unique -lt $group.Count) { $status='alias' }
    elseif (!$bad -and $unique -eq $frames.Count -and $unique -gt 1 -and $first.Token -ne '0000000000000000') {
        $x=$group.Group | Measure-Object X -Minimum -Maximum
        $y=$group.Group | Measure-Object Y -Minimum -Maximum
        $dx=$x.Maximum-$x.Minimum
        $dy=$y.Maximum-$y.Minimum
        $status='observed'
    }
    [pscustomobject]@{View=$first.View; Token=$first.Token; Draws=$group.Count; Frames=$unique
        Invalid=$bad; Evidence=$status; SpanNdcX=$dx; SpanNdcY=$dy; Decision='scene'}
}
