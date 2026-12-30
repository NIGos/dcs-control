# Developing DCS Control

How work is organised in this repository: branches, worktrees, who may build where, the quiet lock, and what a
release is built from. Building and testing themselves are in the [README](BUILDING.md#build-and-test).

## Branches

- `main` is what is published. Every release is a commit on it, tagged `v<version>-preview`.
- Work runs in rounds, each on one integration branch: `integ/<round>` or `r<N>/integ` (`r10/integ` to
  `r12/integ`, then `integ/levers-079` after 0.7.8 `integ/0.8` from it `feat/view-angles` after 0.8.1 and `integ/refactor-1225` for 0.8.2 and 0.8.3, `feat/glare-scale` for 0.8.4; the current one is in the State line of [LEVERS](LEVERS.md); a
  closed round's branch is deleted or archived once merged, see PARKED). A round's integration branch starts from the previous one (or from `main` after a release), so it
  holds everything not yet published.
- Topic branches are cut from the current integration branch and merged back into it by a merge commit that names
  the topic and its head (`Merge fix/dcs-2933-rest (9eda0252) into r10/integ: ...`). Prefixes say what a topic is:
  `feat/`, `fix/`, `perf/`, `robust/`, `cons/` (consolidation), `diag/` (measurement only), `exp/` (an experiment),
  `docs/`. A group of related topics can have its own integration branch (`robust/integ`) that is merged as one.
- Trial builds come from the integration branch (`build-release.ps1 -LocalOnly`, labelled `trial-r<N>`) and are what
  the round's flights fly. A lever that is not ready stays off by default, or stays on its topic branch.
- A release candidate is consolidated on an `rc/<name>` branch (0.7.5: `rc/post-074`) from the integration work that
  passed its flights, plus the closing audits' fixes. The published commit becomes `main` (fast-forward) and is
  tagged; the next round's integration branch starts from it. `release/<version>` branches (up to `release/0.7.4`)
  were the earlier form and are no longer cut.
- A branch that holds unmerged lever work and is not being worked on is parked: it gets a row in
  [PARKED.md](PARKED.md) (head, what it holds, last verdict, what it needs) until it is merged or deleted.
- Never port commits by hand between two lines. Merge or cherry-pick, so git knows the commits are the same; a line
  that was copied by hand can no longer be fast-forwarded and its merge conflicts in every file both sides touched.

## Maintenance lines

A maintenance line (a 0.7.0.x next to 0.7.1, say) gets its own permanent worktree in its own folder:

```powershell
git worktree add -b release/0.6.6.1 ..\DcsControl-0.6.6 v0.6.6-preview
```

`external\`, `artifacts\native\` and the build stamps then belong to that line. Switching branches in one folder
instead leaves `external\` as the other line's sources, and the next build starts with a long OFXR rebuild.

## The three patched layers

OFXR, Quad Views and Cheeky are upstream projects with our changes. Every file of theirs we change, and every file we
add, is kept whole at its upstream path in `native\ofxr\source`, `native\quadviews\source` and `native\cheeky\source`
(Quad Views' `dcsvr_*` files lie beside its `source`). The build scripts write them over a checkout of the pinned upstream
commit in `external\` (`scripts/layer-source.ps1`; the pins are at its top).

- **Edit** in `native\<layer>`, never in `external\`: that is a product. The build, the release preflight and the sources
  ZIP stop at a file edited there by hand and name it.
- **An upstream file that is not in `source` yet**: commit it first as upstream has it, then change it. So the change can
  be read, and `git blame` tells upstream's lines from ours.
- **Say why** in the commit message, and in a comment where the code needs it. There are no patch files and no patch
  numbers any more (`scripts/test-no-patch-folders.ps1` fails when a patch folder comes back). An old number ("OFXR 0258",
  "Quad Views 0049") is found with [native/ofxr/HISTORY.md](../native/ofxr/HISTORY.md) and
  [native/quadviews/HISTORY.md](../native/quadviews/HISTORY.md).
- **Build** with the layer's own script ([BUILDING](BUILDING.md#build-and-test)). Only files that differ are written to
  `external\`, so only what you changed is compiled.
- **See the difference against upstream** after a build: `git -C external\ofxr-djules75 diff HEAD` (or `quadviews`,
  `cheeky`), and `git -C external\ofxr-djules75 status --short` for the files we added.
- **Take a new upstream version**: let git merge it. Fetch it into the checkout in `external\`, then, on a topic branch with
  a clean tree (OFXR here; run it at the repository root, in PowerShell):

  ```powershell
  git switch -c upstream-files
  foreach ($commit in '<pinned commit>', '<new commit>') {
      git -C external\ofxr-djules75 archive -o "$PWD\artifacts\upstream.tar" $commit
      tar -xf artifacts\upstream.tar -C native\ofxr\source
      git add --update native/ofxr/source   # only the files we keep there
      git commit -m "OFXR: upstream's files at $commit"
  }
  git clean -fdq native/ofxr/source         # upstream's other files
  git switch -
  git cherry-pick upstream-files            # what upstream changed between the two, merged into our files
  ```

  Solve the conflicts, look whether upstream dropped a file we keep, move the pin (`git grep` its first seven characters),
  build and run the layer's tests, delete the branch `upstream-files`.

## Old branches and split files

A big file of the engine module is split into parts in the order they had: `src/<name>.h` stays as the index, the parts are
`src/<name>/*.inc` and compile only in their place there. A split is a commit of its own that moves lines and edits none;
`scripts/check-same-code.ps1` proves it. Git does not follow the lines into the parts, so a branch from before the split
conflicts in the whole file. Split the commit it started from and the branch itself in the same way first; git then merges
part by part. `-s ours` takes nothing over, it only tells git which split is the common start:

```powershell
$split = '<this checkout>\native\dcsqvcull\tools\split_source'
# in a worktree of the old branch, for the split files it changed
git switch -c split-base (git merge-base <integration branch> <old branch>)
py -3 -I -X utf8 "$split\split_source.py" apply "$split\anchors.json" native/dcsqvcull/src <name>.h ...
git add native/dcsqvcull/src; git commit -m "<name>.h split as on the integration branch"
git switch <old branch>; git merge -s ours split-base     # then the same split and commit here
# in the integration branch's worktree
git merge -s ours split-base; git merge <old branch>
```

`anchors.json` fits a branch from before 2026-12-25, `anchors-after-removal.json` a later one. The tool stops at a cut whose
text the branch changed and names it: put the new text into a copy of the list.

## Working in parallel (people, agents, scripts)

- Build only in your own worktree. Never build, test or run git in someone else's checkout.
- Let the build scripts clone `external\*` in a new worktree. If you copy it to save time, copy the sources only:
  never together with `obj`, `bin` or the CMake build folders. Those hold absolute paths to the folder they were
  made in, and MSBuild's Clean follows them: a Clean in the copy once deleted the build outputs of the checkout it
  was copied from.
- No git command and no build command inside another checkout's `external\`. The build scripts reset and write those
  trees; a second hand in them changes what the first one builds.
- Never lend untracked inputs (`.tools`, `.cache`, `external`, `artifacts\native`, a built release) to a worktree with
  directory junctions: on 2026-12-05 removing worktrees deleted through such links and emptied the main checkout's
  `.cache` and `.tools`. Each worktree has its own copies: `scripts/seed-toolchain.ps1 -From <another checkout>`
  copies `.tools` and `.cache` (and checks them), the build scripts clone `external\*` and build `artifacts\native`.
- Before removing a worktree or deleting a folder recursively, list its links
  (`Get-ChildItem -Recurse -Force -Attributes ReparsePoint`) and remove each with `cmd /c rmdir <link>` (the link
  only), then check none is left.
  `scripts/prune-worktrees.ps1 -Integ <branch>` lists every worktree whose branch that integration branch holds,
  `-Apply` removes them; it leaves worktrees with uncommitted files or with any link in them, and says the command that
  takes the link away.
- **Retest queue numbers are given at merge.** A branch adds its queue row as `Q?` (anchor `q-new-<branch>`); whoever
  merges it into the integration branch gives it the next free number and fixes the links. Two agents working in
  parallel otherwise take the same number.
- Nothing a test run or a tool writes belongs in the tree: rig output goes to `artifacts\rig`, runtime-probe output
  to `artifacts\runtime-probe`. `artifacts\` and `external\` are ignored by git.
- The rig and its readers are worked on in `artifacts\` (the flight scripts, `readout_*.py`, the fg-diag runner), so
  they have no history there. After an amendment written before a flight, run `tools\live\sync-from-artifacts.ps1` and
  commit `tools\live` (it checks the copies for personal data): the commit dates the rule. A new reader or flight script
  comes in with `-Add <names>`; `-Check` only says what differs, and the preflight warns of it
  ([README](../tools/live/README.md#refreshing-the-copy)). Closed work becomes an archive tag (`archive/<date>/<branch>`), not a parked branch;
  `scripts/prune-worktrees.ps1` removes what the integration branch holds. `artifacts\INDEX.md` (local) lists which
  artifact folders the docs cite as evidence; regenerate it when a cleanup touches them. `scripts/prune-artifacts.ps1`
  (run by hand; lists by default, `-Apply` acts) trims old releases, vendoring snapshots and interface renders under
  `artifacts\` and keeps the release checks' fixtures.

## The quiet lock

Timing work needs a quiet machine; builds and functional tests only need not to swamp each other. The lane folder
`artifacts\.lane` has two levels (`scripts/quiet-lock.ps1`, tests in `scripts/test-quiet-lock.ps1`):

- **Exclusive**, `quiet.lock`: timing suites (OFXR pacing, a ctest run that starts a test labelled `bench`, `alone` or
  `pacing`, a `*_PERF` / `*_BENCH` switch, the GPU benches) and measurement flights. While it exists nothing else builds
  or tests. Its first line says who, what, started HH:MM and the expected minutes; the rig reads that line.
- **Shared**, `shared\<token>.lock`, one file per holder: compiles and functional tests, WARP and GPU-correctness
  ctests included. Up to 3 run at once (`DCSC_SHARED_MAX`).

Take them with the functions, never by writing the file: `Enter-QuietLock` / `Exit-QuietLock` (exclusive),
`Enter-QuietShared` / `Exit-QuietShared` (shared). The build scripts do it for you:

- `build-jobs.ps1` takes a shared hold for every build (the exclusive lock when a `*_PERF` / `*_BENCH` switch is set).
  `msvc.cmd ctest` takes one for the run: exclusive for a timing run, else shared; `Test-TimingAllowed` (OFXR's pacing
  phase, BinauralCore's A12 re-runs) takes the exclusive lock. `DCSC_QUIET_MODE=Shared|Exclusive`, or `-Mode` on
  `Get-BuildJobs`, overrides the choice.
- An exclusive request comes first: it leaves `quiet.lock.pending`, so no new shared hold starts, waits for the running
  ones to end, then takes the lock. A build that was already waiting goes before a later exclusive request.
- Inside your own exclusive lock your builds and tests take nothing more: the token reaches child processes
  (`DCSC_QUIET_LOCK_TOKEN`), and a lock written by hand is yours with `DCSC_LOCK_OWNER=<name>` (or `-LockOwner` on
  `build-ofxr-djules75.ps1` and `build-binaural.ps1`). A build that asks for the exclusive lock gives up its own
  shared hold first.
- A hold ends with its process: a hold whose process is gone, or a waiting file no longer touched, counts for nobody
  and is cleared by the next taker. A lock written by hand (no holder line) never expires: remove it yourself.
- Every wait prints a line per poll and stops after `DCSC_QUIET_WAIT_SEC` (default 3600 s).
- Timing suites are refused while `artifacts\.lane\pilot-busy.flag` exists (`DCSC_PILOT_BUSY` names another file).
  OFXR's build then ends unstamped or local-only, as with `DCSC_SKIP_TIMING_TESTS=1`.
- A test whose verdict is a wall-clock time (a p99 in microseconds, a deadline in milliseconds, frames per second,
  real-time load) carries the ctest label `alone`. `msvc.cmd ctest` reads the labels from the build folder's
  `CTestTestfile.cmake`, so a plain `ctest` (no `-L`) that would start one takes the exclusive lock. The DcsQvCull,
  pupil shift, BinauralCore and Cheeky builds run `-LE alone` first (shared), then `-L alone` (exclusive); while the
  pilot uses the PC (or with `DCSC_SKIP_TIMING_TESTS=1`) they leave the second run out, print
  `TIMING TESTS NOT VERIFIED` and record no test pass or stamp, so the next build runs everything again.
  `build-release.ps1` refuses to sign on that line and warns otherwise. A new timing check goes in a test with the
  label (OFXR: `XRFG_DCS_ALONE_ONLY_TESTS`, Cheeky: its `CMakeLists.txt` and `cmake/Standalone.cmake`), never in an unlabelled one.
- A flight also needs DCS and the headset: one flight at a time on a machine, and no test suite while `DCS.exe` runs.

A machine has one lane, whatever the number of checkouts: the scripts find the main checkout's, and
`DCSC_QUIET_LOCK` names another lock file (its folder holds `shared\` and the pending file). Scripts outside the repo
that dot-source `quiet-lock.ps1` find it with `DCSC_QUIET_LOCK_SCRIPT`.

## Which tests, when

- **While you work:** the tests of what you change, no more. One C# test: `--only <part of its name>`. One native group: its
  test program, or `ctest -R <name>` in the build folder. One script: its own `test-*.ps1`.
- **Before a trial setup:** the build script of each component that changed (it runs that suite, and nothing when nothing
  changed), then the whole C# suite once, then `build-release.ps1` without `-Sign`, which runs the interface check.
- **Before a release:** `scripts/release.ps1`. It adds the script tests and the package test. The timing tests
  need a quiet PC: the build leaves them out while someone uses it, and a signed one refuses that.
- A new test says which fault it would catch. A check that only looks for words in a source file is not one, unless the
  words are the contract itself (an installer switch, a key's name).

## Build speed

- Native builds run as many compile jobs as the PC has logical processors less two (`scripts/build-jobs.ps1`). While
  several shared holds run, that number is divided by them, at least 4. `DCSC_BUILD_JOBS=<n>` sets the number. Start
  builds that share the PC with someone at BelowNormal priority (lower your shell first:
  `(Get-Process -Id $PID).PriorityClass = 'BelowNormal'`): compilers and tests inherit it and yield to the user's
  programs however many jobs there are. The timing tests (label `alone`) are the exception: each build script raises
  itself to Normal for that run and goes back after it (`Enter-TimingPriority`, `scripts/quiet-lock.ps1`), because a
  microsecond limit measured at BelowNormal fails on any busy moment. The job count never changes what is built.
- Quad Views is built again only when its sources (`native/quadviews`), the folder, the compiler or the MSBuild options
  changed, or its outputs are not the ones the last build left (a record in `obj`); that build is always a full one (`obj` and `bin\x64\Release` deleted first). An
  incremental MSBuild run would relink every time (the project's pre-build step rewrites `version.h`) and a relink
  does not give the same bytes as a full link.
- Every native test suite is skipped when nothing it reads changed since it last passed (`scripts/test-cache.ps1`:
  the built programs and libraries, the tests' sources, the scripts, the environment the tests read, DCS's files; for
  DcsQvCull, pupil shift and BinauralCore also Windows' build and the graphics driver).
  The DcsQvCull tests read the Quad Views DLL, so a new Quad Views build runs them again.
  OFXR also keeps the outcome of its last run: with `-LocalOnly`, a run that failed (the known environmental
  `xrfg_layer_two_layers_deep_hold_arming_single`) is reused and stamped local-only again; without it the tests run.
  `DCSC_FORCE_TESTS=1` runs every suite.
- OFXR's tests are recorded one by one as well (`scripts/ctest-record.ps1`, `tests-passed.jsonl` in the build folder):
  each pass with a hash over the test's command, its program, the layer, its script and ini, the scripts that run it,
  Windows' build and the graphics driver. After a failure, or a run that was stopped, start
  `build-ofxr-djules75.ps1` again: only the tests without a pass for exactly these files run. A test that fails and then
  passes with the same files is named as a retry in the stamp.
- `build-release.ps1` builds and runs the functional tests of DcsQvCull and pupil shift, and builds and tests
  dcs-cpu-opt, side by side, in processes of their own, while it publishes the app; once they have all ended, DcsQvCull's
  timing tests, then pupil shift's timing tests, then BinauralCore, each alone. Their output goes to
  `artifacts\native\<name>-release.log` (`dcsqvcull-functional` and `dcsqvcull`, `pupil-shift-functional` and
  `pupil-shift`) and is printed when they end (`scripts/native-builds.ps1`).
- A signed release skips an unchanged suite too: only the tests a change needs are run, and an unchanged component keeps
  its recorded pass. `build-release.ps1 -ForceTests` runs them all. What counts for a release is a full pass, functional
  and timing tests, of exactly these inputs. These never count: a run without the timing tests (the pilot-busy flag,
  `DCSC_SKIP_TIMING_TESTS=1`), a pass of a `-LocalOnly` build, and a BinauralCore pass whose real-time test was skipped
  on a busy PC. The functional tests of DcsQvCull and pupil shift are recorded on their own, so when a timing test fails
  only the timing tests run again. The records lie in the build folders: a new worktree starts without them.
  `scripts/test-native-suites.ps1` tests all of this.
- Run the component builds (Cheeky, OFXR, Quad Views) one after another, not side by side: OFXR's second test phase
  needs the machine to itself, Cheeky's build resets `external\cheeky`, whose OpenXR headers the pupil shift build
  reads, and the Cheeky and Quad Views tests both use the GPU.
- Cheeky's tests run up to six at a time. Those of the routes DCS does not use (label `other-games`: RealVR, UEVR,
  OptiScaler, OpenVR, LibOVR, ray reconstruction) keep a pass of their own: they run again when the Cheeky release,
  `src/hooks.cpp`, `src/graphics_observer.cpp` or their own programs change, or with `DCSC_FORCE_TESTS=1`.
- The long native suites are split over processes that ctest runs side by side (up to 8). What a process runs is on its
  command line, never in the environment, and a variable that runs only a part (`QV_*_ONLY`, `QV_*_PERF`,
  `PUPIL_HARNESS_*_ONLY`) fails a ctest entry; by hand its run ends with `PARTIAL RUN`.
  - DcsQvCull: one program per part of the suite, `DcsQvCullTests_<part>` from `native/dcsqvcull/test/part_<part>.cpp`, all on
    one precompiled header (`test/qv_test.h`: the whole module and the harness). Each block of a part's `Groups()` is a group
    (`test/qv_shard.h`). `QvGroup` goes to a shard (no hardware device, no wall-clock verdict), `QvGpuGroup` to the process on
    the real GPU, `QvSourcesGroup` to the one with the long shader compiles, `QvTimingGroup` to the timing run under the
    exclusive lock. Split a group that mixes a wall-clock check with functional ones, and keep only the clock part in a timing
    group; split one that takes minutes, or it bounds the whole run.
    - A new group: one line in its part and one in `test/groups.txt` (`DcsQvCullTests_groups` compares them), its time in the
      part's cost table when it is long. A new test header belongs to the part whose rigs it uses.
    - While you work, build the part you change: `cmake --build artifacts/native/dcsqvcull --target DcsQvCullTests_<part>`.
      A changed test header compiles in seconds, a changed module needs the header and that part, not all eleven.
    - A switch (`QV_*_ONLY` and the like) belongs to the part that reads it in its `Switches()`; any other part refuses it.
    - `-DDCSQV_FAST_TESTS=ON` compiles the parts without optimisation, for work on the tests only: use a build folder of its
      own. `scripts/build-dcsqvcull.ps1` always turns it off.
  - The pupil shift harness: `--part <k>/<n>` (the scenarios on the scripted clock, side by side) and `--part clock` (those
    judged by the real clock, alone). `PUPIL_HARNESS_CHECK_LIST=<file>` writes the checks a process evaluated, to compare
    a split with the whole run.
- The app's tests (`tests/DcsVr.Tests`) run in several processes (`--jobs <n>`, default half the cores, 8 at most;
  `--jobs 1`: one process). Each test runs in the process that claims it first; the run fails unless every test ran
  exactly once. A test that shares something across processes (a named mutex, a fixed registry key) is registered with
  `TestAlone`. `--only`, `--rerun-failed` and `--shard` are partial runs, which an upload refuses.
  A test goes into the file of its area (`ProfileTests.cs`, `LiveTests.cs`, ...), in its `Register()`; a new file is
  added to the list in `Program.cs` (a run fails when one is not). A helper of one file stays in it; one that two files use
  goes into `SuiteFixtures.cs`.
  Source and page text is read with `SourceOf()` and `PageScript()`, so that a class or script can be split.
  A run lasts at least as long as its longest test (the `Slowest:` line at its end): cut a long one into parts that need
  nothing of each other, as `SettingsMatrixTests.cs` does. The slowest tests of the last whole run in this checkout and
  the new ones start first (`artifacts/tests/times.json`).
- OFXR's labelled `alone` / `pacing` tests run one at a time, its other tests six at a time (on 16 threads, fewer on a
  smaller processor): each scenario has a folder, a copy of the layer and names of its own, and the long ones on the
  graphics card share two lanes (`xrfg_gpu_lane_*` at the end of the fork's `CMakeLists.txt`). A new test there writes
  only into a folder of its own, or below a temporary folder with its process id in the name. Cheeky's tests run two at a
  time (GPU and WARP tests, never checked with more neighbours). A release builds pupil shift and BinauralCore each
  alone, after DcsQvCull and dcs-cpu-opt.

## Releases

One command makes a release, `pwsh -NoProfile -File scripts\release.ps1`: see the runbook below. `-Status` says at any time
where it stands and what to do next.

The app carries the user manual (`src/DcsVr.App/ui/manual`). Before a release with a new manual, run
`python scripts/set-manual.py <User-Manual.pdf>`: it copies the PDF and lists the page of each section, which the **?**
next to a page's title opens. `UI.manual` in `catalog.js` names the section of each page.

- **Freeze.** Once the integration branch has what a release will carry, it is frozen: the freeze commit is named in
  `docs/MEASUREMENTS.md` (Retest queue, "Release" part) and the final package is built from it. After the freeze only
  fixes for something a release-blocking check found go in; every other change, however ready, waits for the next
  release, because any change to the package voids the final-package reads (verify, stock vs all). Lifting the freeze
  is the pilot's call.
- **Preflight.** `pwsh -NoProfile -File scripts/release-preflight.ps1` checks in a few seconds everything a release
  needs that does not take a build, and reads only: the version in every file that carries it, a clean tree, the
  signing key, the prebuilt components and the files the package copies, the upgrade fixtures, DCS and DCS Control
  closed, the pilot-busy flag, the tag, the GitHub release, `tools/check_levers_doc.py` (its failure fails a release
  to publish), `scripts/check.ps1`, the Retest queue's open release blockers (fail at `-Stage Upload`, warn before),
  whether `KnownComponents.txt` will gain lines, and the tests no build runs (`scripts/test-scripts.ps1 -Cached`: the
  release scripts, the flight matrix, the flight readers, the rig; some minutes). Each of those is left out when it
  passed with the files as they are now: the key is the content of the whole tree but the few files
  `scripts/script-tests-key.ps1` names, so a new line in `KnownComponents.txt` or in the release notes repeats none.
  The tests of the flight tools (`tools/live`) run in a copy that holds only `tools/` and the scripts they start, and are
  remembered by those files: a change to the app or an engine source repeats none of them.
  `-NoScriptTests` leaves them out. One
  line per check (`PASS` / `WARN` / `FAIL`, with what to do); exit 1 on any `FAIL`. `-Stage Build|Test|Upload` runs
  one phase's checks, `-Offline` leaves GitHub out. `build-release.ps1` runs the Build stage itself before anything
  long starts or is deleted (a build without `-Sign` gets the release-only checks as warnings).
- **Runbook.** `scripts/release.ps1` runs the scripts below in their order, stops where a person is needed and says what
  to type. Run again, it goes on at the open step. `-WhatIf` shows what it would run.
  1. Set the version (see below), write the release notes and the "New in" texts, and after the previous release was
     published change the one line in `scripts/release-fixtures.ps1` (its version and ZIP digest) and put its
     published ZIP in `artifacts/release/published-<version>`. When this version has a one-time profile update, its
     release time in `ProfileMigrations.cs` (`ReleasedAfter<last version>`) is the hour of the build; the preflight stops
     a signed build while it is not, and prints the line to write. Commit. Close DCS and DCS Control.
  2. `pwsh -NoProfile -File scripts\release.ps1`: preflight, known components (commit their new lines), script tests.
  3. The same with `-Sign`: signed build, sources ZIP, release test (`-Priority BelowNormal` while the PC is in use; the
     timing tests still measure at Normal). The switch is the word for one signature: a build made again needs it again.
  4. Write the text of the GitHub release to `artifacts/release/<number>-release-body.md`, then `-Draft`: tag, draft,
     files and manual, each file compared with the one here. A waived gate takes the switch of its script
     (`-MatrixWaiver`, ...), in each run that needs it.
  5. Check the draft, publish it on GitHub, submit the setup and the ZIP to Microsoft (below), merge to `main`. No script
     does these.
- The command has no check of its own; what passed is in `artifacts/release/release-state.json`, for one commit and with
  the hash of each file. By hand the order is `release-preflight.ps1 -NoScriptTests`, `known-components.ps1` (exit code 3:
  new lines to commit), `build-release.ps1 -Sign`, `package-sources.py`, `release-preflight.ps1 -Stage Test`,
  `test-release.ps1 -Publish`, tag and draft, `release-preflight.ps1 -Stage Upload`, `upload-release.ps1 -Tag v<version>`.
  The rest of this section is their reference.
- `build-release.ps1` says how it ended in three ways, so a wrapper cannot lose it: the exit code (0 or 1, run it with
  `pwsh -File`), the last line (`RELEASE BUILD: PASS` or `RELEASE BUILD: FAIL (<step>)`), and
  `artifacts/release/build-status.json` (`result` is `RUNNING`, `PASS` or `FAIL`, with the step and the message). A
  native build that fails is printed at once, the others go on, and the release fails with all failures in one message;
  while they run, a line every 30 s shows where each one is.
- The interface check of `build-release.ps1` is the whole one. The release test opens every page and the manual in the
  installed copy, whose files are the package's by their hashes, and runs the setup twice: where nothing is installed, and
  over the latest published release.
- The release test updates from 0.3.0 and from the latest published release. Both packages are fixtures, never
  downloaded by a script: `scripts/release-fixtures.ps1` names them and looks in `DCSC_RELEASE_FIXTURES`, in this
  checkout's `artifacts/release`, then in the main checkout's, so a worktree needs no copy of its own.
  `test-release.ps1` checks them, and that DCS Control is closed, before the C# suite.
- A release to publish is built with `scripts/build-release.ps1 -Sign` from a clean tree, at the commit that is then
  tagged. The script refuses a tree with uncommitted or untracked files (`-AllowDirty` overrides it, for a build that
  is not published) and writes the commit into `release-manifest.json`.
- New component hashes go into `src/DcsVr.Core/KnownComponents.txt` before the signed build, in this order: (1)
  `scripts/known-components.ps1` compiles the engine and dcs-cpu-opt, runs no test, and writes the new lines; (2) commit
  the file; (3) build with `-Sign`, and tag that commit. When the file would gain lines,
  `build-release.ps1 -Sign` stops before packaging (no ZIP, setup or signature) after writing them, so a signed package
  is never built from a commit that lacks them; it asks before any test runs and before the last build is deleted, and
  once more on the packaged files. A
  build without `-Sign` writes them and goes on. Only the step and a `-Sign` build label lines with the version; any
  other build, and the step on a changed tree, label them `(dev <commit>)`: an integration build is not that release, and
  Back to stock DCS recognises it all the same.
- `-NoRestore` does nothing: the ReadyToRun publish restores its own runtime packs (`--no-restore` gave NETSDK1094).
  With every package in `.cache\nuget` that restore needs no network.
- The components (Quad Views, OFXR, Cheeky) are not rebuilt by a release: it takes them as built and refuses one
  that is older than its inputs (`scripts/build-stamp.ps1` lists the inputs of each). An edit to one of those files,
  a comment included, means a rebuild of that component and its tests. An edit made while the component builds gives no
  valid stamp either.
- **Release gates (2026-12-13).** Hard with `-Sign`, warnings in any other build. Every override takes a reason, is
  written into `DcsControl-<version>-build.json` (`waivers`: kind, reason, what it lifted, who, when) and is printed
  again by the upload, to be said in the release text:
  - Every component stamp (Quad Views, OFXR, Cheeky, and DcsQvCull, written when its tests pass with the timing run)
    records its DLL's SHA-256. The release compares the copy it packages with the stamp and refuses a mismatch. A stamp
    from before 2026-12-13 has no hash, so it means "rebuild needed": run the component's build script. It re-stamps
    without running anything else when nothing changed since its last test pass. Cheeky's and Quad Views' tests take the
    old pass and stamp away when they start, so a run that fails leaves neither.
  - The OFXR stamp lists the tests that passed only on a retry, in the same run or a later one with the same files
    (`retries none` or `<test>=<retries>`). Any retry,
    or a pass from before the list existed (`retries unknown`), stops the build. The fix is to run
    `scripts/build-ofxr-djules75.ps1` with `DCSC_FORCE_TESTS=1` on a quiet PC. `-AcceptOfxrRetries "<why>"` builds
    anyway.
  - Every native check must have run. These stop the build: `NO DCS INSTALL FOUND`, a stock kernel missing from
    `fxo.edcz`, and any `SKIP` of any component. DcsQvCull, dcs-cpu-opt, pupil shift and BinauralCore write theirs to
    `artifacts/native/<component>/test-skips.txt` (empty when nothing skipped; a missing list counts as "not known"),
    OFXR, Quad Views and Cheeky to the `skipped` line of their stamps. A skip listed in `scripts/release-skip-allow.txt` (one
    regex per line, with its reason) is allowed. `-AcceptDcsSkips "<why>"` builds anyway.
  - A native build script refuses to start while a variable that leaves part of its tests out is set (`QV_*_ONLY`,
    `QV_SHARD`, `QV_SF_STRESS`, `PUPIL_*_ONLY`, ...); a release also refuses `*_PERF` and `*_BENCH`. One group is run
    by starting the test program itself. Every `ctest` call has `--no-tests=error`.
  - `upload-release.ps1 -Tag` refuses while a Retest queue row has "Blocks release" yes and its State is not done,
    closed or PASS. `-AcceptOpenBlockers "Q48, Q49"` accepts exactly those rows; any other open row still stops it. A row
    with a wrong number of cells stops it too, by its number: its State would be read from another column.
    `-MatrixWaiver "<why>"` is recorded the same way, with the matrix failure it lifted.
  - Their tests are `scripts/test-release-gates.ps1`, `test-known-components.ps1`, `test-native-suites.ps1` and
    `test-release-command.ps1`, part of `scripts/test-scripts.ps1`. They build and upload nothing.
- A new version is set in `Directory.Build.props` (`VersionPrefix`), in `native/dcs-cpu-opt/Cargo.toml` and
  `Cargo.lock` (the same number: `scripts/build-dcs-cpu-opt.ps1` refuses a different one), in the first heading of
  `docs/RELEASE_NOTES.md` ("# 0.7.2 preview"), and in the pilots' texts: the version line, a "New in" section with
  its contents link and the two download names in `docs/USER_GUIDE.md`, the first "New in" paragraph and the two
  download names in `README.md`. The preflight checks every one of them.
- A build without `-Sign` (or with `-LocalOnly`) is never signed, also when the signing key is here; it writes
  `DcsControl-<version>-build.json` next to the files, and `upload-release.ps1` uploads only the files of a `-Sign`
  build.
- `-Sign` also needs the code signing certificate (Windows' digital signature, `scripts/windows-signature.ps1`): sign in to
  SimplySign Desktop with the phone app's code just before; it stays signed in for about two hours. The programs in the ZIP
  are signed first, then the uninstaller and the setup, and last the release key signs the finished files. The preflight
  says at once when the certificate is missing. `-NoWindowsSignature "<why>"` (recorded) builds without: then the README
  and the guide must not say that the setup is signed.
- Make the sources ZIP after the signed build and before the release test: `py -3 scripts/package-sources.py`. The
  release test with `-Publish` fails without it, and the upload refuses a release without it.
- Test a release to publish with `scripts/test-release.ps1 -Publish`: it fails on an unsigned setup or ZIP, and it
  always runs the C# suite (a failed test fails the run; skips are listed; with `-NeuralRuntime` also
  `--require-all`) and the DLSS 5 deployment cases, with `-NeuralRuntime`'s file or the copy DCS Control saved on this
  PC. Without `-Publish` (a local or `-LocalOnly` package) an unsigned package only warns.
- Upload with `scripts/upload-release.ps1 -Tag v<version>`. It refuses unless `test-release.ps1 -Publish` passed for
  exactly these files: that run records their hashes, the commit and the C# suite's result in
  `DcsControl-<version>-release-test.json`, and a file rebuilt, re-signed or changed since then (or a missing
  signature), a dirty or different commit, a failed test, a C# test skipped outside `scripts/release-skip-allow.txt`,
  or a test run or an interface check without the DLSS 5 file (`-TestWaiver "<why>"`, recorded) stops the upload. It also refuses a tag other than
  `v<version>`, a tag missing both here and on origin or pointing elsewhere in either place, release notes of another
  version, a version not newer than the latest published release, a release that already has files (`-Replace`
  replaces them and deletes the ones not published here; on a release already published it also needs
  `-ReplacePublished`), and a version whose newest complete release flight matrix run did not pass, missed a
  scene of `matrix.json`, flew another `DcsVr.Core.dll` or engine payload than those inside the ZIP, or was compared
  with no baseline or an incomplete one
  (`-MatrixResults` names a run or a folder of runs; `-MatrixWaiver "<why>"` uploads anyway and records it), and open
  release blockers of the Retest queue (`-AcceptOpenBlockers "<Q ids>"`, recorded). Versions
  follow the updater's rules (`ReleaseVersion`). `-CheckOnly` runs only the checks.
- Create the GitHub release as a draft, upload into it, check it, then publish it on GitHub: the script never publishes.
- After the upload, submit the setup and the ZIP to Microsoft's false-positive portal
  (<https://www.microsoft.com/en-us/wdsi/filesubmission>, "Software developer", "Incorrectly detected as malware"), so
  Defender stops flagging the new version (GitHub #42). Do it for every release.
- Before a release is published, the release flight matrix must pass: `tools/release-matrix/run-matrix.ps1` with the
  package's CLI and `-Baseline` set to the previous release's `results.json` (see [its README](../tools/release-matrix/README.md)).
- `scripts/check.ps1` is every check that needs no build. The hooks in `.githooks` run the part the staged files need, at a
  commit and at a merge; a fast-forward and a cherry-pick run none: run it by hand after one. Whoever merges a branch also
  runs `py -3 -I tools/ratchet.py --update`.
- One of them is `scripts/check-personal-data.ps1`. No user path, e-mail
  address or key belongs in the repository, in a release or in the sources ZIP. The repository holds only generic
  patterns; the values that identify you (user name, PC name, device serials) go in a local file outside it,
  `%USERPROFILE%\.dcs-control\personal-data.txt` (or `DCSC_PERSONAL_PATTERNS`), as `pattern <name> <regex>` lines.
  Create it on every PC you commit from: without it the check fails. It also checks the staged file names, text in
  UTF-16, and (the `commit-msg` hook) the commit message; its tests: `pwsh -File scripts/test-check-personal-data.ps1`.

## Keeping track of levers

- Every new lever or ini key gets a row in [LEVERS.md](LEVERS.md) in the same commit: key, default, what it does.
  `tools/check_levers_doc.py` fails when a key the code reads has no row.
- Every live verdict gets a row in [MEASUREMENTS.md](MEASUREMENTS.md): lever, key, verdict, date, DCS version,
  effect with its CI, scene and the readout it comes from. INVALID and NO DATA runs get a row too.
- PARKED's "Branches with unmerged work" rows come from git: `py -3 -I tools/check_levers_doc.py --write-branches`
  rewrites Branch, Head and Unique, keeps the hand-written columns, removes merged or deleted branches (move them to
  "Merged into" by hand) and adds new ones as `TODO: describe`, which E10 warns about until someone describes them.

## Notices

The app reads `docs/notices/notices.json` and its signature `notices.json.sig` from the `main` branch on
raw.githubusercontent.com, at start and every 6 hours (30 minutes after a failure), with a plain GET: no user agent,
version or cookie (`src/DcsVr.Core/Notices.cs`). A feed whose signature does not verify with the release key is
dropped and logged once; the last verified copy stays in `%LOCALAPPDATA%\DcsControl\notices`. Hosting it on `main`
rather than as a release asset means a notice needs no release, every change is in git history, and older versions
read the same address (GitHub's `releases/latest` skips pre-releases, and every release is one).

To publish a notice:

1. Edit `docs/notices/notices.json` on `main` (UTF-8, no BOM). Each notice: `id` (lower case, never reused),
   `severity` (`info`, `warning` or `important`; an important one cannot be closed while it matches), `title`, `body`
   (plain text), optional `link` (only `https://github.com/NIGos/dcs-control/...`), optional `start` / `end` (ISO
   dates, UTC) and `filters`: `app` and `dcs` as `{"min": ..., "max": ...}` (inclusive; a DCS bound with fewer parts
   covers its builds, `"2.9.33"` takes in `2.9.33.31054`), `routes` (`pimax`, `steamvr`, `virtualdesktop`,
   `desktop`) and `features` (`engine`, `cpuOpt`, `frameGeneration`, `dlss5`, `quadViews`, `depthBoost`,
   `pupilShift`, `audio`, `cpuBoost`; any of them). `verifiedDcsBuilds` lists, per app version range, the DCS builds
   checked with it: Home's "has not been checked yet" line stays away for them.
2. `pwsh -File scripts/sign-notices.ps1` checks the file with the app's rules, writes the issue time into it
   (`"issued"`, UTC, always later than the one it had) and writes `notices.json.sig` (the release key, as
   `sign-release.ps1`); `-CheckOnly` checks without signing. Never type `issued` by hand: the app drops a feed older
   than the newest one it has kept (and one without `issued` once it has kept one with it), so an earlier signed pair
   from git history cannot be served again. The app shows its saved copy for 30 days after the last feed GitHub gave.
3. Commit both files together and push `main`. `.gitattributes` keeps them byte for byte; a feed edited after signing
   is dropped by every app until it is signed again. To withdraw a notice, remove it (or set `end`) and sign again.

## Parked features

- **Three views** (`native/quadviews/dcsvr_threeviews.h`, Quad Views patch 0020): parked after the headset test on
  2026-11-21 (too many artefacts in the right eye). DcsQvCull's half (`[Views] ThreeViews`, the culling and the engine
  fill) was removed on 2026-12-25; the Quad Views half stays in place and has no engine that asks for it. The old state is
  the tag `archive/2026-12-25/before-cleanup` (58dc5e5c). The app has no control for it and never writes the key.
  Rule from its fill (any compute pass that reads a copy of a depth or colour target): bind the copy only for the
  dispatch that reads it. Bound for an earlier dispatch that does not read it, the RTX 5090's driver serves the next
  one an older content (`tests/threeviews` check 6).
- **Removed research code** of DcsQvCull: the periphery LOD prototype (`[Model] PeripheralLodScale`), the focus twin
  (`[Model] FocusTwin`), the per-eye pass (`[Suite] PerEye*`; its design is in
  [archive/PER_EYE_PASS_DESIGN.md](archive/PER_EYE_PASS_DESIGN.md)) and the VRS probe (`[Suite] VrsProbe`) went on
  2026-12-25 with the build flag that held them (`-Research`). The old state is the tag above; their switches are retired
  keys, logged once when an ini still turns one on. The flag of the setShaderResources tail trim (`-SrvTrim`) went too:
  the trim has been in every build since 2026-12-13.
