# Which commit a checkout is at, and the few facts about it that several release scripts ask (dot-source it).
# Read-SourceCommit: Head is '' outside a git checkout; Changes are the lines of git status --porcelain (uncommitted and
# untracked paths), an error when git cannot read them; Commit is what a build record says: the head, with "-dirty"
# after it when there are changes, or nothing outside a git checkout.
function Read-SourceCommit([string]$Root) {
    $head = try { "$(& git -C $Root rev-parse HEAD 2>$null)".Trim() } catch { '' }
    if ($head -notmatch '^[0-9a-f]{40,64}$') { return [pscustomobject]@{ Head = ''; Changes = @(); Commit = $null } }
    $changes = @(& git -C $Root status --porcelain)
    if ($LASTEXITCODE -ne 0) { throw 'git status failed: the state of the working tree could not be read.' }
    [pscustomobject]@{ Head = $head; Changes = $changes; Commit = $(if ($changes.Count) { "$head-dirty" } else { $head }) }
}
# How a build that is no release names itself: "dev <commit>", with -dirty as above.
function Get-DeveloperLabel($Source) { if ($Source.Head) { "dev $($Source.Head.Substring(0, 8))$(if ($Source.Changes.Count) { '-dirty' })" } else { 'dev' } }
# The commit the tag names on origin (of an annotated tag the commit, not the tag object), '' when origin has no such
# tag; an error when origin cannot be read.
function Get-OriginTagCommit([string]$Root, [string]$Tag) {
    $lines = @(& git -C $Root ls-remote origin "refs/tags/$Tag" "refs/tags/$Tag^{}" 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "origin's tag $Tag could not be read (git ls-remote failed)" }
    $refs = @{}; foreach ($line in $lines) { $sha, $ref = "$line" -split '\s+', 2; if ($ref) { $refs[$ref.Trim()] = $sha.Trim() } }
    if ($refs.Contains("refs/tags/$Tag^{}")) { $refs["refs/tags/$Tag^{}"] } elseif ($refs.Contains("refs/tags/$Tag")) { $refs["refs/tags/$Tag"] } else { '' }
}
# The files of the generic HRTF set (scripts/fetch-hrtf.ps1) that native/binaural/data lacks.
function Get-MissingHrtfFiles([string]$Root) {
    'sadie2_ku100.dcshrtf', 'SADIE_II_LICENSE.txt', 'NOTICE' | Where-Object { -not (Test-Path -LiteralPath (Join-Path $Root "native/binaural/data/$_")) }
}
