#Requires -Version 7
# Removes the worktrees and local branches whose work the integration branch already holds. Run by hand from any
# checkout of the repository; by default it only lists what would go and why the rest stays, -Apply does it.
#   pwsh -NoProfile -File scripts/prune-worktrees.ps1 -Integ <integration branch> [-Apply]
# - -Integ has no default, and a branch git does not know stops the script before anything is listed: against such a
#   name every branch counted as merged (2026-12-26). Any git call that fails stops it too.
# - A worktree goes only if: it is under .claude/worktrees; its branch has no commit the integration branch lacks
#   (git cherry, so a patch-identical copy counts as merged) or is named in -Superseded; it has no uncommitted or
#   untracked file; and it holds no junction or link. One link keeps the worktree, wherever it points: on 2026-12-05 a
#   remove followed such links and emptied the main .cache and .tools. Remove the link alone first (cmd /c rmdir <link>).
#   A worktree somebody has just made, with no commit of its own yet, meets all of this: run -Apply when nobody works.
# - Branches: git branch -D, because -d judges against the checkout's own HEAD, not the integration branch; the
#   selection above already proved each one merged into it (git cherry, or --merged), or it is named in -Superseded.
#   Never: main, the integration branch, the branch of a checkout outside .claude/worktrees (the main checkout,
#   other tools' worktrees), codex/* and hermes/*, and -Keep.
# - Lists, never deletes: folders in .claude/worktrees that git does not know as worktrees, and loose files there.
param([switch]$Apply, [string]$Integ, [string[]]$Superseded = @(), [string[]]$Keep = @())
$ErrorActionPreference = 'Stop'
if (-not $Integ) { throw 'Which branch holds the merged work? -Integ <branch>. Nothing was looked at.' }
# pwsh -File passes a list as one comma-separated word: -Superseded "a,b" -Keep "c"
$Superseded = @($Superseded | ForEach-Object { $_ -split ',' } | Where-Object { $_ }); $Keep = @($Keep | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
function Invoke-Git([string[]]$Arguments) {
    $lines = @(& git @Arguments)
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments -join ' ') ended with exit $LASTEXITCODE." }
    return $lines
}
$top = "$(Invoke-Git @('rev-parse', '--path-format=absolute', '--git-common-dir'))" -replace '[\\/]\.git$', ''
# A local branch, by its short name: its own worktree is known by that name and stays.
& git -C $top rev-parse --verify --quiet "refs/heads/$Integ^{commit}" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "There is no branch '$Integ' here: what it holds cannot be told, so nothing was listed or removed." }
$wtRoot = [IO.Path]::GetFullPath((Join-Path $top '.claude\worktrees')).TrimEnd('\') + '\'
$never = @('main', $Integ) + $Keep

$wts = @(); $cur = $null
foreach ($l in (Invoke-Git @('-C', $top, 'worktree', 'list', '--porcelain'))) {
    if ($l -like 'worktree *') { $cur = [ordered]@{ path = [IO.Path]::GetFullPath($l.Substring(9)); branch = '' }; $wts += $cur }
    elseif ($l -like 'branch *') { $cur.branch = $l.Substring(7) -replace '^refs/heads/', '' }
}
foreach ($w in $wts) { if (-not $w.path.StartsWith($wtRoot, 'OrdinalIgnoreCase') -and $w.branch) { $never += $w.branch } }

function Get-Unique([string]$b) { @(Invoke-Git @('-C', $top, 'cherry', $Integ, $b) | Where-Object { $_ -like '+*' }).Count }
# The links in a folder, itself included. One that cannot be read in full is an error: it could hide a link.
function Get-Links([string]$p) { @(Get-Item -LiteralPath $p -Force | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) + @(Get-ChildItem -LiteralPath $p -Recurse -Force -Attributes ReparsePoint) }

$go = [Collections.Generic.List[object]]::new(); $stay = [Collections.Generic.List[string]]::new()
foreach ($w in $wts) {
    $p = $w.path; $b = $w.branch; $name = $p.Substring([Math]::Min($p.Length, $wtRoot.Length))
    if (-not $p.StartsWith($wtRoot, 'OrdinalIgnoreCase')) { continue }
    if (-not $b) { $stay.Add("$name (detached HEAD)"); continue }
    if ($never -contains $b -or $b -like 'codex/*' -or $b -like 'hermes/*') { $stay.Add("$name [$b]: protected"); continue }
    $u = Get-Unique $b
    if ($u -gt 0 -and $Superseded -notcontains $b) { $stay.Add("$name [$b]: $u commit(s) not in $Integ"); continue }
    if (-not (Test-Path -LiteralPath $p)) { $stay.Add("$name [$b]: its folder is gone (git worktree prune)"); continue }
    $dirty = @(Invoke-Git @('-C', $p, 'status', '--porcelain'))
    if ($dirty.Count) { $stay.Add("$name [$b]: $($dirty.Count) uncommitted or untracked: $(($dirty | Select-Object -First 3) -join '; ')"); continue }
    $links = Get-Links $p
    if ($links.Count) { $stay.Add("$name [$b]: holds $($links.Count) link(s); look where each goes, then take the link alone away, the first: cmd /c rmdir `"$($links[0].FullName)`" (-> $($links[0].Target -join ','))"); continue }
    $go.Add([pscustomobject]@{ name = $name; path = $p; branch = $b; force = ($u -gt 0) })
}

$known = @($wts | ForEach-Object { $_.path.TrimEnd('\') })
$strays = @(Get-ChildItem -LiteralPath $wtRoot -Force | Where-Object { $known -notcontains $_.FullName.TrimEnd('\') -and $_.Name -ne 'README.md' })

$wtBranches = @($wts | ForEach-Object { $_.branch })
$merged = @(Invoke-Git @('-C', $top, 'branch', '--format', '%(refname:short)', '--merged', $Integ) | Where-Object {
    $_ -and $never -notcontains $_ -and $wtBranches -notcontains $_ -and $_ -notlike 'codex/*' -and $_ -notlike 'hermes/*' })
$superOnly = @($Superseded | Where-Object { $wtBranches -notcontains $_ -and $never -notcontains $_ -and (Invoke-Git @('-C', $top, 'branch', '--list', $_)) })

"Integration branch: $Integ. Worktrees to remove: $($go.Count); branches without a worktree to delete: $($merged.Count) merged + $($superOnly.Count) superseded."
foreach ($g in $go) { "  remove  $($g.name) [$($g.branch)]$(if ($g.force) { ' (superseded)' })" }
foreach ($b in $merged) { "  delete  $b (merged)" }
foreach ($b in $superOnly) { "  delete  $b (superseded)" }
"Staying ($($stay.Count)):"; $stay | ForEach-Object { "  keep    $_" }
if ($strays.Count) { "Not worktrees, left as they are ($($strays.Count)):"; $strays | ForEach-Object { "  look at $($_.Name)" } }
if (-not $Apply) { 'Dry run: nothing changed. -Apply removes and deletes the lines above.'; return }

foreach ($g in $go) {
    if (@(Get-Links $g.path).Count) { "  STOPPED $($g.name): a link came in since it was looked at"; continue }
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
