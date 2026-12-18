$ErrorActionPreference='Stop'
$reader=Join-Path $PSScriptRoot 'read-helmet-runs.ps1'
$dir=New-Item -ItemType Directory -Force (Join-Path $PSScriptRoot '../../artifacts/helmet-run-fixtures')
function Write-RunFrame([int]$number,[string]$variant) {
    $x=if ($number -eq 1) { '0.5' } else { '-0.5' }
    $matrix="M 1 2 1 1 0 0 0 0 1 0 0 0 0 1 0 $x 0 0 2"
    $data=@("F $number qpc 1 session 3",'R 1 H hmd 1 dcsview 1 recs 2: 1.0x1 2.7x1 ',
        'H 1 2 7 00000000000000ab',$matrix,'D 1 drawn 1.0x1 2.7x1 ')
    switch ($variant) {
        'alias' { $data[4]='H 1 3 7 00000000000000ab'; $data+='D 1 drawn 1.0x1 2.7x2 ' }
        'multi' { $data[3]="$matrix`n$matrix" }
        'missing' { $data[3]='' }
        'wrong' { $data[4]='D 1 drawn 1.0x1 2.5x1' }
        'orphan' { $data[3]=$matrix.Replace('M 1 2','M 3 2') }
        'truncated' { $data[4]='' }
        'stable' { $data[3]=$matrix.Replace('-0.5','0.5') }
        'pose' { $data[3]="$matrix`nW 1 2 1 0 0 0 1 0 0 0 1 0 0 2" }
    }
    Set-Content -LiteralPath (Join-Path $dir "frame_$number.txt") -Encoding ASCII -Value $data
}
Write-RunFrame 1 normal
foreach ($v in 'normal','stable','alias','multi','missing','wrong','orphan','truncated') {
    Write-RunFrame 2 $v
    $reject=$v -in 'wrong','orphan','truncated'
    try { $result=@(& $reader $dir.FullName) }
    catch { if ($reject) { continue }; throw }
    if ($reject -or $result.Count -ne 1 -or $result[0].Decision -ne 'scene') { throw "Unexpected acceptance $v" }
    $r=$result[0]
    if (($v -eq 'normal' -and ($r.Evidence -ne 'observed' -or $r.SpanNdcX -ne 0.5)) -or
        ($v -eq 'stable' -and ($r.Evidence -ne 'observed' -or $r.SpanNdcX -ne 0)) -or
        ($v -eq 'alias' -and $r.Evidence -ne 'alias') -or
        ($v -in 'multi','missing' -and $r.Evidence -ne 'incomplete')) { throw "Wrong result $v" }
}
foreach ($v in 'stereo','quad','missing','stale','duplicate','badtime','missingmatrix') {
    $count=if ($v -eq 'stereo') { 2 } else { 4 }
    foreach ($n in 1,2) {
        Write-RunFrame $n pose
        $file=Join-Path $dir "frame_$n.txt"
        if ($v -eq 'missingmatrix' -and $n -eq 2) {
            Set-Content $file ((Get-Content $file) -cnotmatch '^[MW] ') -Encoding ASCII
        }
        for ($i=0;$i -lt $count;$i++) {
            $id=if ($v -eq 'stale') { 9 } else { $n }
            if ($v -ne 'missing' -or $i -ne 3) {
                Add-Content $file "A $id $i 1 0 0 0 1 0 0 0 1 0 0 0" -Encoding ASCII
            }
            $ts=if ($v -eq 'badtime') { 100 } else { 100+$n }
            $eye="E $n $ts $count $i 0 0 0 1 0 0 0 -1 1 1 -1"
            Add-Content $file $eye -Encoding ASCII
            if ($v -eq 'duplicate') { Add-Content $file $eye -Encoding ASCII }
        }
    }
    $reject=$v -notin 'stereo','quad'
    try { $result=@(& $reader $dir.FullName -ExpectedFrames 2 -RequireComplete) }
    catch {
        if ($v -eq 'missingmatrix' -and $_.Exception.Message -notlike 'Incomplete transform*') { throw }
        if ($reject) { continue }; throw
    }
    if ($reject -or $result.Count -ne 1 -or $result[0].Evidence -ne 'observed') { throw "Bad pose check $v" }
}
foreach ($v in 'repaired','empty','unseen','rejected','lost','mixed','duplicate','wrong','after') {
    foreach ($n in 1,2) {
        Write-RunFrame $n normal
        $file=Join-Path $dir "frame_$n.txt"
        $data=Get-Content $file
        $j='J 1 2 1 2 1 1 1'
        if ($n -eq 2) {
            switch ($v) {
                'empty'     { $data[3]=''; $j='J 1 2 1 1 1 0 0' }
                'unseen'    { $data[3]=''; $j='J 1 2 1 1 1 1 0' }
                'rejected'  { $data[3]=''; $j='J 1 2 1 1 1 1 1' }
                'lost'      { $j='J 1 2 1 1 0 1 1' }
                'mixed'     { $j='' }
                'duplicate' { $j+="`n$j" }
                'wrong'     { $j='J 3 2 1 1 1 1 1' }
                'after'     { $j+="`n$($data[3])" }
            }
        }
        $data[3]+="`n$j"
        Set-Content $file $data -Encoding ASCII
    }
    $reject=$v -in 'mixed','duplicate','wrong','after'
    try { $r=& $reader $dir.FullName }
    catch { if ($reject) { continue }; throw }
    if ($reject -or $r.Decision -ne 'scene' -or ($v -eq 'repaired' -and $r.Repaired -ne 2) -or
        ($v -eq 'empty' -and $r.NoDrawObserved -ne 1) -or ($v -eq 'unseen' -and $r.DrawNoBuffer -ne 1) -or
        ($v -eq 'rejected' -and $r.BufferNoMvp -ne 1) -or ($v -eq 'lost' -and $r.ObserverUncertain -ne 1)) {
        throw "Wrong diagnostic $v"
    }
}
# Load just the pure schedule helper. Never start the flight runner.
$ast=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'run-scenario.ps1'),[ref]$null,[ref]$null)
$fn=$ast.Find({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and
    $n.Name -eq 'Set-HelmetCaptureWindow'},$false)
. ([scriptblock]::Create($fn.Extent.Text))
foreach ($name in 'helmruns','other') {
    $cap=[pscustomobject]@{do='capture';frames=40}
    $sc=[pscustomobject]@{name=$name; arms=@([pscustomobject]@{tracked=@{schedule=@($cap)}})
        schedule=@([pscustomobject]@{do='capture';frames=40},
        [pscustomobject]@{do='capture';frames=120},[pscustomobject]@{do='mark';frames=40})}
    Set-HelmetCaptureWindow $sc
    $expect=if ($name -eq 'helmruns') { 110 } else { 40 }
    if ($sc.schedule.frames -join ',' -ne "$expect,120,40" -or $cap.frames -ne $expect) { throw "Bad capture timing $name" }
}
'PASS 24 helmet trace fixtures and 2 schedule checks'
