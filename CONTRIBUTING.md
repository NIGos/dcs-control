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
| `native/pupil_shift`, `native/binaural`, `native/dcs-cpu-opt`, `native/quadviews` | OpenXR layer; 3D audio; CPU fixes (Rust); our headers inside Quad Views |
| `patches/` | our changes to the upstream Quad Views, OFXR Bridge and Cheeky, applied to pinned versions in `external/` |
| `scripts/`, `tools/` | build, test and release; measuring, flight rig (`tools/live`, `tools/rig`), DCS symbol work |
| `docs/` | [index](docs/README.md): `LEVERS.md` = every ini key, `MEASUREMENTS.md` = every verdict |

A setting goes: page (`ui/`) -> `Models.cs` -> `ConfigurationWriters.cs` -> an ini file -> the component that reads it.
The components talk to each other in DCS through shared memory; those headers are listed in `scripts/contracts.json`.

## A change, step by step

1. `git config core.hooksPath .githooks` once per clone. The hook needs PowerShell 7, Python 3 and a file with your own
   personal patterns, empty if you have none: `%USERPROFILE%\.dcs-control\personal-data.txt`.
2. Make one change a branch. A move and an edit are two commits: a move is only believed when nothing else changed.
3. Write the test that fails without the change. Run what the change can break:

   | Changed | Run |
   |---|---|
   | anything | `pwsh scripts/check.ps1` (10 s; the commit hook runs the part your files need) |
   | `src/`, `tests/` | `scripts/bootstrap-sdk.ps1` once, then `.tools/dotnet/dotnet.exe run --project tests/DcsVr.Tests -c Release` |
   | `native/dcsqvcull` | `scripts/build-dcsqvcull.ps1` |
   | `patches/<component>` | its build script ([BUILDING](docs/BUILDING.md#build-and-test)) |
   | `scripts/`, `tools/` | `pwsh scripts/check.ps1 -Tests` |

4. Open the pull request against `main`. GitHub runs the checks that need no DCS, graphics card or NVIDIA file; the
   rest is run here before the merge.

## What keeps the code healthy

- **A user never loses anything**: old profiles and ini files still load, Back to stock DCS still undoes everything.
- **A new ini key** has a row in `docs/LEVERS.md` in the same commit.
- **A rejected experiment leaves the code in the same round.** Its code stays in an `archive/` tag, its verdict in
  `docs/MEASUREMENTS.md`. Keeping it takes a reason in its LEVERS row (`kept: ...`).
- **Nothing gets worse**: what is too big today may shrink, not grow (`tools/ratchet.py` says what and how to go on when
  there is a good reason).
- **No warnings.** Fix it; silence one only with the reason beside it.
- **A comment says why**, in one or two sentences. History belongs in git, numbers in MEASUREMENTS.
- **A fix to one of our own patches** goes into that patch while it is unpublished; afterwards into a new, small one.
- **DCS's files are read only**, and what `tools/symbols/protected.json` lists is never disassembled, hooked or patched.
- **No personal data, no NVIDIA or DCS file** in the repository.

A rule that makes no sense for your case: say so in the pull request and do the sensible thing.
