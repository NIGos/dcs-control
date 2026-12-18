# R94 text-only trace, one session at a time. Never emit an allow-list.
# Even a constant MVP can carry moving vertices. A changing projection can
# move a fixed origin. Report observations in NDC, not inferred semantics.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Session,[ValidateRange(0,30)][int]$ExpectedFrames=0,
      [switch]$RequireComplete)
$ErrorActionPreference='Stop'
if ($RequireComplete -and !$ExpectedFrames) { throw 'Specify -ExpectedFrames to check complete transform coverage' }
$frames=@(Get-ChildItem -LiteralPath $Session -File -Filter 'frame_*.txt')
if (!$frames.Count) { throw 'No frame traces. Aggregate cockpit counters contain no run identity.' }
if ($ExpectedFrames -and $frames.Count -ne $ExpectedFrames) { throw 'Wrong burst length' }
$previous=$null
$previousTime=0L
$seen=@{}
$rows=[Collections.Generic.List[object]]::new()
$sessionId=$null
foreach ($file in ($frames | Sort-Object { [long]$_.BaseName.Substring(6) })) {
    $frame=$null
    $axes=@{}
    $eyes=@{}
    $time=0L
    $views=0
    $frameStart=$rows.Count
    $view=-1
    foreach ($line in [IO.File]::ReadAllLines($file.FullName)) {
        if ($line -cmatch '^F (\d+) qpc \d+ session (\d+)$') {
            if ($null -ne $frame -or $seen.ContainsKey($Matches[1]) -or
                ($null -ne $sessionId -and $sessionId -ne $Matches[2])) { throw 'Duplicate frame or mixed sessions' }
            $frame=$Matches[1]
            $sessionId=$Matches[2]
            $seen[$frame]=$true
        } elseif ($ExpectedFrames -and $line -cmatch '^[AE] ') {
            $fields=$line.Split(' ')
            if ($null -eq $frame -or $fields[1] -ne $frame) { throw 'Stale camera or pose' }
            if ($fields[0] -eq 'A') {
                $v=[int]$fields[2]
                if ($fields.Count -ne 15 -or $axes.ContainsKey($v)) { throw 'Invalid camera axes row' }
                $axes[$v]=$true
                $values=[double[]]$fields[3..14]
                foreach ($i in 0,3,6) {
                    $norm=$values[$i]*$values[$i]+$values[$i+1]*$values[$i+1]+$values[$i+2]*$values[$i+2]
                    if ([math]::Abs($norm-1) -gt .01) { throw 'Invalid camera axis length' }
                }
            } else {
                $v=[int]$fields[4]
                if ($fields.Count -ne 16 -or $eyes.ContainsKey($v) -or [int]$fields[3] -notin 2,4 -or
                    ($views -and ($views -ne [int]$fields[3] -or $time -ne [long]$fields[2]))) { throw 'Invalid eye pose row' }
                $views=[int]$fields[3]
                $time=[long]$fields[2]
                $eyes[$v]=$true
                $values=[double[]]$fields[5..15]
                $norm=0.
                foreach ($i in 0..3) { $norm+=$values[$i]*$values[$i] }
                if ([math]::Abs($norm-1) -gt .01 -or $values[7] -ge $values[8] -or $values[9] -le $values[10]) {
                    throw 'Invalid eye orientation or FOV'
                }
            }
            foreach ($value in $values) {
                if ([double]::IsNaN($value) -or [double]::IsInfinity($value)) { throw 'Invalid camera or pose' }
            }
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
                Uploads=0; Worlds=0; X=$null; Y=$null; Calls=$null; Buffers=$null; ArmOk=$false; Repaired=$false}
            $draws[$last]=$row
            $rows.Add($row)
        } elseif ($line -cmatch '^J ') {
            if ($line -cnotmatch '^J ([0-3]) (\d+) ([01]) ([012]) ([01]) (\d+) (\d+)$' -or
                $view -lt 0 -or !$last -or [int]$Matches[1] -ne $view -or [int]$Matches[2] -ne $last -or
                $null -ne $row.Calls) { throw 'Orphan or duplicate draw diagnostic' }
            $row.ArmOk=$Matches[3] -eq '1' -and $Matches[4] -ne '0' -and $Matches[5] -eq '1'
            $row.Repaired=$Matches[4] -eq '2'
            $row.Calls=[uint32]$Matches[6]
            $row.Buffers=[uint32]$Matches[7]
            if ($row.Buffers -lt $row.Uploads) { throw 'Fewer observed buffers than matrices' }
        } elseif ($line -cmatch '^M ') {
            $fields=$line.Split(' ')
            if ($view -lt 0 -or $fields.Count -ne 20 -or [int]$fields[1] -ne $view -or
                !$last -or [int]$fields[2] -ne $last -or $null -ne $row.Calls) { throw 'Orphan or incomplete matrix' }
            $row.Uploads++
            $m=[double[]]$fields[4..19]
            foreach ($value in $m) {
                if ([double]::IsNaN($value) -or [double]::IsInfinity($value)) { throw 'Invalid matrix' }
            }
            if ($fields[3] -eq '1' -and $m[15] -gt 1e-6) {
                $row.X=$m[12]/$m[15]
                $row.Y=$m[13]/$m[15]
            }
        } elseif ($ExpectedFrames -and $line -cmatch '^W ') {
            $fields=$line.Split(' ')
            if ($view -lt 0 -or $fields.Count -ne 15 -or [int]$fields[1] -ne $view -or
                !$last -or [int]$fields[2] -ne $last -or $row.Worlds -ge $row.Uploads -or
                $null -ne $row.Calls) { throw 'Orphan world matrix' }
            foreach ($value in [double[]]$fields[3..14]) {
                if ([double]::IsNaN($value) -or [double]::IsInfinity($value)) { throw 'Invalid world matrix' }
            }
            $row.Worlds++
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
    if ($ExpectedFrames) {
        if (($null -ne $previous -and [long]$frame -ne $previous+1) -or $time -le $previousTime -or
            $axes.Count -ne $views -or $eyes.Count -ne $views) { throw 'Missing frame, camera or display time' }
        for ($v=0;$v -lt $views;$v++) {
            if (!$axes.ContainsKey($v) -or !$eyes.ContainsKey($v)) { throw 'Unpaired camera and eye' }
        }
        for ($j=$frameStart;$j -lt $rows.Count;$j++) {
            if ($rows[$j].View -ge $views) { throw 'Draw has no submitted eye' }
        }
        $previous=[long]$frame
        $previousTime=$time
    }
}
if (!$rows.Count) { throw 'No type-2 observations' }
$diagnosed=@($rows | Where-Object { $null -ne $_.Calls }).Count
if ($diagnosed -and $diagnosed -ne $rows.Count) { throw 'Missing draw diagnostic' }
# C10 counts every H, including empty render calls. Keep the descriptive
# mode available for incomplete flights, without silently relaxing C10.
if ($RequireComplete) {
    foreach ($r in $rows) {
        if ($r.Uploads -ne 1 -or $r.Worlds -ne 1 -or $null -eq $r.X -or ($diagnosed -and !$r.ArmOk)) {
            throw "Incomplete transform at frame $($r.Frame) view $($r.View) draw $($r.Draw)"
        }
    }
}
foreach ($group in ($rows | Group-Object View,Token)) {
    $first=$group.Group[0]
    $bad=@($group.Group | Where-Object { $_.Uploads -ne 1 -or $null -eq $_.X -or
        ($ExpectedFrames -and $_.Worlds -ne 1) -or ($diagnosed -and !$_.ArmOk) }).Count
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
    $noDraw=$lost=$missed=$repaired=$rejected=$null
    if ($diagnosed) {
        $noDraw=$lost=$missed=$repaired=$rejected=0
        foreach ($r in $group.Group) {
            if ($r.Repaired) { $repaired++ }
            if (!$r.ArmOk) { $lost++ }
            elseif (!$r.Calls) { $noDraw++ }
            elseif (!$r.Buffers) { $missed++ }
            elseif (!$r.Uploads) { $rejected++ }
        }
    }
    [pscustomobject]@{View=$first.View; Token=$first.Token; Draws=$group.Count; Frames=$unique
        NoDrawObserved=$noDraw; ObserverUncertain=$lost; Repaired=$repaired
        DrawNoBuffer=$missed; BufferNoMvp=$rejected
        Invalid=$bad; Evidence=$status; SpanNdcX=$dx; SpanNdcY=$dy; Decision='scene'}
}
