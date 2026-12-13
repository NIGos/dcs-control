#Requires -Version 7
# Removes the worktrees and local branches whose work the integration branch already holds. Run by hand from any
# checkout of the repository; by default it only lists what would go and why the rest stays, -Apply does it.
# - A worktree goes only if: it is under .claude/worktrees; its branch has no commit the integration branch lacks
#   (git cherry, so a patch-identical copy counts as merged) or is named in -Superseded; it has no uncommitted or
#   untracked file; and every directory link inside it points inside it (test leftovers). A link pointing anywhere
#   else stops that worktree: on 2026-12-05 a remove followed such links and emptied the main .cache and .tools.
# - Before git worktree remove, each link is removed alone (cmd /c rmdir: the link, never its target) and the
#   worktree is scanned again; any link left stops it.
# - Branches: git branch -D, because -d judges against the checkout's own HEAD, not the integration branch; the
#   selection above already proved each one merged into it (git cherry, or --merged), or it is named in -Superseded.
#   Never: main, the integration branch, the branch of a checkout outside .claude/worktrees (the main checkout,
#   other tools' worktrees), codex/* and hermes/*, and -Keep.
# - Lists, never deletes: folders in .claude/worktrees that git does not know as worktrees, and loose files there.
param([switch]$Apply, [string]$Integ = 'r12/integ', [string[]]$Superseded = @(), [string[]]$Keep = @())
$ErrorActionPreference = 'Stop'
# pwsh -File passes a list as one comma-separated word: -Superseded "a,b" -Keep "c"
$Superseded = @($Superseded | ForEach-Object { $_ -split ',' } | Where-Object { $_ }); $Keep = @($Keep | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$top = (git rev-parse --path-format=absolute --git-common-dir) -replace '[\\/]\.git$', ''
$wtRoot = [IO.Path]::GetFullPath((Join-Path $top '.claude\worktrees')).TrimEnd('\') + '\'
$never = @('main', $Integ) + $Keep

$wts = @(); $cur = $null
foreach ($l in (git -C $top worktree list --porcelain)) {
    if ($l -like 'worktree *') { $cur = [ordered]@{ path = [IO.Path]::GetFullPath($l.Substring(9)); branch = '' }; $wts += $cur }
    elseif ($l -like 'branch *') { $cur.branch = $l.Substring(7) -replace '^refs/heads/', '' }
}
foreach ($w in $wts) { if (-not $w.path.StartsWith($wtRoot, 'OrdinalIgnoreCase') -and $w.branch) { $never += $w.branch } }

function Get-Unique([string]$b) { @(git -C $top cherry $Integ $b 2>$null | Where-Object { $_ -like '+*' }).Count }
function Get-Links([string]$p) { @(Get-ChildItem -LiteralPath $p -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue) }

$go = [Collections.Generic.List[object]]::new(); $stay = [Collections.Generic.List[string]]::new()
foreach ($w in $wts) {
    $p = $w.path; $b = $w.branch; $name = $p.Substring([Math]::Min($p.Length, $wtRoot.Length))
    if (-not $p.StartsWith($wtRoot, 'OrdinalIgnoreCase')) { continue }
    if (-not $b) { $stay.Add("$name (detached HEAD)"); continue }
    if ($never -contains $b -or $b -like 'codex/*' -or $b -like 'hermes/*') { $stay.Add("$name [$b]: protected"); continue }
    $u = Get-Unique $b
    if ($u -gt 0 -and $Superseded -notcontains $b) { $stay.Add("$name [$b]: $u commit(s) not in $Integ"); continue }
    $dirty = @(git -C $p status --porcelain 2>$null)
    if ($dirty.Count) { $stay.Add("$name [$b]: $($dirty.Count) uncommitted or untracked: $(($dirty | Select-Object -First 3) -join '; ')"); continue }
    $links = Get-Links $p
    $outside = @($links | Where-Object { @($_.Target | Where-Object { -not ([IO.Path]::GetFullPath($_)).StartsWith($p, 'OrdinalIgnoreCase') }).Count })
    if ($outside.Count) { $stay.Add("$name [$b]: link to outside the worktree: $($outside[0].FullName) -> $($outside[0].Target -join ',')"); continue }
    $go.Add([pscustomobject]@{ name = $name; path = $p; branch = $b; links = $links; force = ($u -gt 0) })
}

$known = @($wts | ForEach-Object { $_.path.TrimEnd('\') })
$strays = @(Get-ChildItem -LiteralPath $wtRoot -Force | Where-Object { $known -notcontains $_.FullName.TrimEnd('\') -and $_.Name -ne 'README.md' })

$wtBranches = @($wts | ForEach-Object { $_.branch })
$merged = @(git -C $top branch --format '%(refname:short)' --merged $Integ | Where-Object {
    $_ -and $never -notcontains $_ -and $wtBranches -notcontains $_ -and $_ -notlike 'codex/*' -and $_ -notlike 'hermes/*' })
$superOnly = @($Superseded | Where-Object { $wtBranches -notcontains $_ -and $never -notcontains $_ -and (git -C $top branch --list $_) })

"Integration branch: $Integ. Worktrees to remove: $($go.Count); branches without a worktree to delete: $($merged.Count) merged + $($superOnly.Count) superseded."
foreach ($g in $go) { "  remove  $($g.name) [$($g.branch)]$(if ($g.force) { ' (superseded)' })$(if ($g.links.Count) { ", $($g.links.Count) inner link(s)" })" }
foreach ($b in $merged) { "  delete  $b (merged)" }
foreach ($b in $superOnly) { "  delete  $b (superseded)" }
"Staying ($($stay.Count)):"; $stay | ForEach-Object { "  keep    $_" }
if ($strays.Count) { "Not worktrees, left as they are ($($strays.Count)):"; $strays | ForEach-Object { "  look at $($_.Name)" } }
if (-not $Apply) { 'Dry run: nothing changed. -Apply removes and deletes the lines above.'; return }

foreach ($g in $go) {
    foreach ($l in $g.links) { cmd /c rmdir "$($l.FullName)" | Out-Null }
    $left = Get-Links $g.path
    if ($left.Count) { "  STOPPED $($g.name): $($left.Count) link(s) still there"; continue }
    git -C $top worktree remove --force $g.path
    if ((Test-Path -LiteralPath $g.path) -and $g.path.Length -gt $wtRoot.Length) {   # git stops at paths over 260 characters
        Remove-Item -LiteralPath ('\\?\' + $g.path) -Recurse -Force -ErrorAction SilentlyContinue; git -C $top worktree prune
    }
    if (Test-Path -LiteralPath $g.path) { "  FAILED  worktree remove $($g.name)"; continue }
    git -C $top branch -D $g.branch | Out-Null
    "  removed $($g.name) [$($g.branch)]"
}
foreach ($b in $merged) { git -C $top branch -D $b | Out-Null; if (-not $LASTEXITCODE) { "  deleted $b" } }
foreach ($b in $superOnly) { git -C $top branch -D $b | Out-Null; if (-not $LASTEXITCODE) { "  deleted $b (superseded)" } }
git -C $top worktree prune
