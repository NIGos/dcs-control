$ErrorActionPreference='Stop'
$root=Join-Path $PSScriptRoot '../../artifacts/helmet-view-tests/metadata'
New-Item -ItemType Directory -Force $root | Out-Null
$gate=Join-Path $PSScriptRoot 'check-helmet-view.ps1'
function Write-Fixture([int]$eye=2,[int]$repeatImage=1,[double]$px=0.1,[int]$flip=0) {
    $rows=@('{"header":1,"frames":2}')
    foreach ($n in 0,1) {
        $v=@{fov=@(-0.7853981634,0.7853981634,0.7853981634,-0.7853981634);rect=@(0,0,2,2)}
        $proj=@{type='projection';viewCount=2;views=@($v,$v)}
        $quad=@{type='quad';spaceType=1;eye=$eye;flags=2;rect=@(0,0,64,64);scId=4;releaseSeq=1;
            imageIndex=1;pose=@(0,0,-1,0,0,0,1);size=@(.0625,.0625)}
        if ($n) { $quad.imageIndex=$repeatImage }
        $rows+=(@{n=$n;displayTime=100+$n;layerCount=2;layers=@($proj,$quad)} | ConvertTo-Json -Depth 9 -Compress)
        @{displayTime=100+$n;directSource=96;layerSource=96;releaseSeq=1;maxErrorPx=$px} |
           ConvertTo-Json | Set-Content -LiteralPath (Join-Path $root "registration-$n.json")
        [IO.File]::WriteAllBytes((Join-Path $root "direct-$n.mask"),[byte[]](0,255,255,0))
        [IO.File]::WriteAllBytes((Join-Path $root "layer-$n.mask"),[byte[]](0,255,255,$flip))
    }
    $rows+='{"end":1,"submissions":2}'
    $rows | Set-Content -LiteralPath (Join-Path $root 'capture.jsonl')
}
function Assert-Refused($stage) {
    try { & $gate $root -Stage $stage | Out-Null } catch { return }
    throw "Invalid fixture accepted for $stage"
}
Write-Fixture -px .5
& $gate $root
& $gate $root -Stage Registration
Write-Fixture -eye 1
Assert-Refused Marker
Write-Fixture -repeatImage 2
Assert-Refused Marker
Write-Fixture -px .5001
Assert-Refused Registration
Write-Fixture -flip 255
Assert-Refused Registration
'2 accepted and 4 refused as expected'
