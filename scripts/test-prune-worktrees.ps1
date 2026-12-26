#Requires -Version 7
# scripts/prune-worktrees.ps1 in a repository made here: work that is merged nowhere is never removed, also when the
# integration branch's name is wrong, a git call fails or a worktree holds a link.   pwsh -NoProfile -File scripts/test-prune-worktrees.ps1
$ErrorActionPreference = 'Stop'; $script:failed = 0; $script:count = 0
function Check([string]$What, [bool]$Ok, [string]$Detail = '') { $script:count++; if ($Ok) { "  ok   $What" } else { $script:failed++; "  FAIL $What $Detail" } }
$prune = Join-Path $PSScriptRoot 'prune-worktrees.ps1'
$scratch = Join-Path ([IO.Path]::GetTempPath()) "dcsc-prune-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
$repo = Join-Path $scratch 'repo'; $trees = Join-Path $repo '.claude/worktrees'; $outside = Join-Path $scratch 'outside'
function Invoke-Repo([Parameter(ValueFromRemainingArguments)][string[]]$Arguments) {
    $lines = @(& git -C $repo -c user.name=test -c user.email=test@example.invalid -c core.hooksPath=none @Arguments 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments -join ' '): $($lines -join ' ')" }; $lines
}
function Prune([string[]]$Arguments) {
    Push-Location $repo
    try { $script:output = @(& pwsh -NoProfile -NonInteractive -File $prune @Arguments 2>&1 | ForEach-Object { "$_" }) -join "`n"; $LASTEXITCODE } finally { Pop-Location }
}
function State { "$((Invoke-Repo for-each-ref '--format=%(refname:short) %(objectname:short)' refs/heads) -join ', ') | $((Get-ChildItem -LiteralPath $trees -Directory | Sort-Object Name | ForEach-Object Name) -join ' ')" }
function Listed([string]$Name) { $output -match "(?m)^\s+remove\s+$([regex]::Escape($Name)) " }
try {
    New-Item -ItemType Directory -Path $repo, $outside -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $outside 'keep.txt') 'not the worktree''s'
    Invoke-Repo init --quiet --initial-branch=main | Out-Null
    Set-Content -LiteralPath (Join-Path $repo '.gitignore') ".claude/`nartifacts/"; Invoke-Repo add . | Out-Null; Invoke-Repo commit --quiet -m first | Out-Null
    foreach ($name in 'integ', 'merged', 'open', 'dirty', 'linked', 'broken') { Invoke-Repo worktree add --quiet -b "b/$name" (Join-Path $trees $name) main | Out-Null }
    Set-Content -LiteralPath (Join-Path $trees 'open/work.txt') 'merged nowhere'
    Invoke-Repo -C (Join-Path $trees 'open') add . | Out-Null; Invoke-Repo -C (Join-Path $trees 'open') commit --quiet -m work | Out-Null
    Set-Content -LiteralPath (Join-Path $trees 'dirty/new.txt') 'not committed'
    Invoke-Repo branch b/loose main | Out-Null
    # In an ignored folder, as test leftovers are: git status says nothing of it.
    New-Item -ItemType Directory -Path (Join-Path $trees 'linked/artifacts/real') -Force | Out-Null
    New-Item -ItemType Junction -Path (Join-Path $trees 'linked/artifacts/link') -Target (Join-Path $trees 'linked/artifacts/real') | Out-Null
    $before = State

    # An integration branch git does not know: an error, and nothing listed or removed.
    foreach ($case in @(@('-Integ', 'b/gone', '-Apply'), 'no branch ''b/gone'''), @(@('-Integ', 'b/gone'), 'no branch ''b/gone'''), @(@('-Apply'), '-Integ <branch>'), @(@(), '-Integ <branch>')) {
        $exit = Prune $case[0]
        Check "'$($case[0] -join ' ')': an error" ($exit -ne 0 -and $output.Contains($case[1])) "exit $exit`n$output"
        Check "'$($case[0] -join ' ')': nothing listed, nothing removed" ($output -notmatch '(?m)^\s+(remove|delete)' -and (State) -eq $before) "$(State)`n$output"
    }
    # A git call that fails in one worktree: no answer is not "nothing uncommitted".
    $gitFile = Join-Path $trees 'broken/.git'; (Get-Item -LiteralPath $gitFile -Force).Attributes = 'Normal'; $was = [IO.File]::ReadAllText($gitFile); [IO.File]::WriteAllText($gitFile, 'gitdir: nowhere')
    $exit = Prune '-Integ', 'b/integ', '-Apply'
    Check 'git status fails: an error, nothing removed' ($exit -ne 0 -and $output -match 'git .*status' -and (State) -eq $before) "exit $exit`n$output"
    [IO.File]::WriteAllText($gitFile, $was)

    $exit = Prune '-Integ', 'b/integ'
    Check 'the right name lists the merged ones' ($exit -eq 0 -and (Listed 'merged') -and (Listed 'broken') -and $output -match '(?m)^\s+delete\s+b/loose ') "exit $exit`n$output"
    Check 'and keeps: unmerged work, the integration branch, uncommitted files' (-not (Listed 'open') -and -not (Listed 'integ') -and -not (Listed 'dirty') -and $output -match 'open \[b/open\]: 1 commit') $output
    Check 'a worktree with a link is kept, also with a link to its own folder' (-not (Listed 'linked') -and $output -match 'linked \[b/linked\]: holds 1 link') $output
    Check 'and how to take that link away is said' ($output -match 'cmd /c rmdir "[^"]*linked\\artifacts\\link"') $output
    Check 'without -Apply nothing changed' ((State) -eq $before) (State)
    (Get-Item -LiteralPath (Join-Path $trees 'linked/artifacts/link') -Force).Delete()
    New-Item -ItemType Junction -Path (Join-Path $trees 'linked/artifacts/link') -Target $outside | Out-Null
    $exit = Prune '-Integ', 'b/integ', '-Apply'
    $left = (Get-ChildItem -LiteralPath $trees -Directory | Sort-Object Name | ForEach-Object Name) -join ' '
    Check '-Apply removes the merged ones only' ($exit -eq 0 -and $left -eq 'dirty integ linked open') "exit $exit, left: $left`n$output"
    Check 'and their branches only' (((Invoke-Repo for-each-ref '--format=%(refname:short)' refs/heads) -join ' ') -eq 'b/dirty b/integ b/linked b/open main') ((Invoke-Repo for-each-ref '--format=%(refname:short)' refs/heads) -join ' ')
    Check 'what the link points to is untouched' (Test-Path -LiteralPath (Join-Path $outside 'keep.txt'))
} finally {
    if (Test-Path -LiteralPath $scratch) {
        Get-ChildItem -LiteralPath $scratch -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { $_.Delete() }  # the link, never its target
        Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
    }
}
"$count checks, $failed failed"
exit $(if ($failed) { 1 } else { 0 })
