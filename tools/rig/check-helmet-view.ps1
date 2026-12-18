# Offline only. A successful marker check is NOT a registration pass.
# Registration needs a second tap with independent, same-source symbol masks.
# Stock rigtap supplies projection images and quad metadata only.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Capture,
      [ValidateSet('Marker','Registration')][string]$Stage='Marker')
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=(Resolve-Path -LiteralPath $Capture).Path
$entries=@(Get-Content -LiteralPath (Join-Path $root 'capture.jsonl') | ForEach-Object {ConvertFrom-Json $_})
if ($entries.Count -lt 4 -or $entries[0].header -ne 1 -or $entries[-1].end -ne 1 -or
    $entries[0].frames -ne $entries.Count-2 -or $entries[-1].submissions -ne $entries.Count-2) {
    throw 'Missing or incomplete capture'
}
$release=''
$previous=0
for ($i=1; $i -lt $entries.Count-1; $i++) {
    $s=$entries[$i]
    if ($s.n -ne $i-1 -or $s.displayTime -le $previous -or $s.layerCount -ne $s.layers.Count) {
        throw "Submission sequence at $i"
    }
    $previous=$s.displayTime
    $p=$s.layers[0]
    if ($p.type -ne 'projection' -or $p.viewCount -ne 2) { throw "No stereo projection at $i" }
    $quads=@($s.layers | Where-Object { $_.type -eq 'quad' -and $_.eye -ne 0 })
    if ($quads.Count -ne 1) { throw "Expected one monocular quad at $i" }
    $q=$quads[0]
    if ($q.eye -ne 2 -or $q.spaceType -ne 1 -or $q.flags -ne 2 -or $q.imageIndex -lt 0 -or
        $q.releaseSeq -le 0 -or $q.pose.Count -ne 7 -or $q.size.Count -ne 2) {
        throw "Not a released right premultiplied VIEW quad at $i"
    }
    $norm=0.0
    for ($j=0; $j -lt 7; $j++) {
        $x=[double]$q.pose[$j]
        if ([double]::IsInfinity($x) -or [double]::IsNaN($x)) { throw "Invalid pose at $i" }
        if ($j -ge 3) { $norm += $x*$x }
    }
    if ([Math]::Abs($norm-1) -gt 0.00001) { throw "Invalid orientation at $i" }
    $v=$p.views[1]
    if ($Stage -eq 'Marker') {
        $current="$($q.scId)/$($q.releaseSeq)/$($q.imageIndex)"
        if (($release -and $current -ne $release) -or ($q.rect -join ',') -ne '0,0,64,64') {
            throw "Marker image changed at $i"
        }
        $release=$current
        foreach ($axis in 0,1) {
            $f=$v.fov
            $span=if ($axis -eq 0) { [Math]::Tan($f[1])-[Math]::Tan($f[0]) }
                  else { [Math]::Tan($f[2])-[Math]::Tan($f[3]) }
            $errorPx=[Math]::Abs($q.size[$axis]/$span-1.0/32)*$v.rect[2+$axis]
            if (!($span -gt 0 -and $errorPx -le 0.5)) { throw "Marker extent at $i" }
        }
        continue
    }
    # Unscaled one-byte-per-pixel binary coverage, already mapped through
    # the measured source eye. Never register the images by fitting a shift.
    $n=[int]$s.n
    $evidence=Get-Content -Raw -LiteralPath (Join-Path $root "registration-$n.json") | ConvertFrom-Json
    if ($evidence.displayTime -ne $s.displayTime -or $evidence.directSource -ne $evidence.layerSource -or
        $evidence.directSource -le 0 -or $evidence.releaseSeq -ne $q.releaseSeq -or
        $evidence.maxErrorPx -lt 0 -or !($evidence.maxErrorPx -le 0.5)) { throw "Unregistered at $i" }
    $a=[IO.File]::ReadAllBytes((Join-Path $root "direct-$n.mask"))
    $b=[IO.File]::ReadAllBytes((Join-Path $root "layer-$n.mask"))
    if ($a.Length -ne $v.rect[2]*$v.rect[3] -or $a.Length -ne $b.Length -or
        [Array]::IndexOf($a,[byte]255) -lt 0 -or ![Linq.Enumerable]::SequenceEqual($a,$b)) {
        throw "Missing or displaced strokes at $i"
    }
}
if ($Stage -eq 'Marker') { "Marker metadata OK on $($entries.Count-2) submissions. Registration still required." }
else { "Registration masks OK on $($entries.Count-2) submissions. Runtime warp unmeasured." }
