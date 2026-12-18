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
'PASS 8 helmet trace fixtures'
