# Contributing

Thank you for looking at the code. This page is all you need for a change; [docs/DEVELOPING.md](docs/DEVELOPING.md) has
the long version (branches, locks, releases), [docs/BUILDING.md](docs/BUILDING.md) the full build. An idea or a problem:
open an [issue](https://github.com/NIGos/dcs-control/issues/new/choose). Your code is published under GPL-3.0-or-later.

## Map

| Folder | What it is |
|---|---|
| `src/DcsVr.Core` | everything the app does: profiles, the ini writers, install and Back to stock DCS, diagnostics |
| `src/DcsVr.App` (`ui/` = the pages), `src/DcsVr.Cli` | the window and the command line, both thin over Core |
| `tests/DcsVr.Tests` | the C# tests, a plain program: `DcsVr.Tests.exe <root> [--only "<text>"]` |
| `native/dcsqvcull` | the engine module inside DCS: `src/loader.cpp` (stable) loads the payload, `src/main.cpp`; tests in `test/` |
| `native/pupil_shift`, `native/binaural`, `native/dcs-cpu-opt` | OpenXR layer; 3D audio; CPU fixes (Rust) |
| `native/ofxr`, `native/quadviews`, `native/cheeky` | three upstream projects with our changes: the files we change or add, whole, in `source/` |
| `external/` | upstream checkouts the build makes from those. A product: an edit there is lost |
| `scripts/`, `tools/` | build, test and release; measuring, flight rig (`tools/live`, `tools/rig`), DCS symbol work |
| `docs/` | [index](docs/README.md): `LEVERS.md` = every ini key, `MEASUREMENTS.md` = every verdict |

A setting goes: page (`ui/`) -> `Models.cs` -> `ConfigurationWriters.cs` -> an ini file -> the component that reads it.
The components talk to each other in DCS through shared memory; those headers are listed in `scripts/contracts.json`.

## A change, step by step

1. `git config core.hooksPath .githooks` once per clone, not again in a worktree of it: all worktrees share the setting.
   The hook needs PowerShell 7, Python 3 and a file with your own personal patterns, empty if you have none:
   `%USERPROFILE%\.dcs-control\personal-data.txt`.
2. Make one change a branch. A move and an edit are two commits: a move is only believed when nothing else changed.
3. Write the test that fails without the change, then run what the change can break:

   | Changed | Run |
   |---|---|
   | anything | `pwsh scripts/check.ps1` (some seconds; the commit hook runs the part your files need) |
   | `src/`, `tests/` | `scripts/bootstrap-sdk.ps1` once, then `.tools/dotnet/dotnet.exe run --project tests/DcsVr.Tests -c Release`; some fail without the built layers, see below; before a merge `pwsh scripts/check.ps1 -Build` |
   | `native/<component>` | its build script, which also tests it ([BUILDING](docs/BUILDING.md#build-and-test)) |
   | `scripts/`, `tools/` | the test beside it, `pwsh scripts/test-scripts.ps1 -Only <path>`; all of them: 6 to 12 minutes |

   A fresh clone or worktree lacks what the C# tests read of the built layers (`external\quadviews`, `artifacts\native`)
   and the packages (`.cache\packages`): about 75 tests fail there, most with `Could not find a part of the path`. That is
   not your change. Compare the names in `artifacts/tests/last-failed.txt` with those of a run before it; `-- --only "<text>"`
   at the end of the command runs your area alone. The whole suite, [everything built](docs/BUILDING.md#build-and-test), is
   run here before the merge.

4. Open the pull request against `main`. What needs DCS, a graphics card or an NVIDIA file is run here before the merge.
   A branch is merged, not squashed or rebased: other branches stand on its commits.

## What keeps the code healthy

- **A user never loses anything**: old profiles and ini files still load, Back to stock DCS still undoes everything.
- **A fix brings the test that would have caught it.** Test what the code does. A check that reads source text breaks at
  every rewrite of a line: only where nothing can be run. A test waits for a state, never for a fixed time.
- **A rejected experiment leaves the code in the same round.** An `archive/` tag keeps the code, `docs/MEASUREMENTS.md` the
  verdict. One that stays says why in its LEVERS row (`kept: ...`).
- **Upstream files are changed in `native/<component>/source`**, never in `external/`, and never as a patch or a text
  replacement. A new one is committed as upstream has it, then changed ([how](docs/DEVELOPING.md)).
- **A file over 1500 lines is split along a seam**: a part with a name of its own, not the second half. What is too big
  today may shrink, not grow; `tools/ratchet.py` says what, and takes a good reason.
- **A new ini key** has a row in `docs/LEVERS.md` in the same commit.
- **No warnings.** Fix it; silence one only with the reason beside it.
- **A comment says why**, in one or two sentences. History belongs in git, numbers in MEASUREMENTS.
- **DCS's files are read only**, and what `tools/symbols/protected.json` lists is never disassembled, hooked or patched.
- **No personal data, no NVIDIA or DCS file** in the repository, in a message or in a branch name.

The rules serve the pilots, not the other way round. One that makes no sense for your case: say so in the pull request and
do the sensible thing. A check that only gets in the way is a defect: mend the check.
