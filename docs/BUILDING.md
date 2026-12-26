# Building DCS Control

How the parts fit together, the build and the tests. The rules for branches, worktrees and releases are in [DEVELOPING.md](DEVELOPING.md).

## How it fits together

DCS (DX11) → Cheeky (DLSS 5 on the Quad Views focus views, D3D11↔D3D12 transport) → bundled Quad-Views-Foveated → OFXR frame generation → Pimax OpenXR runtime (or SteamVR with Sboys, or Virtual Desktop's VDXR). The app gives the DCS process a private OpenXR runtime and layer environment, so nothing is registered globally. The design and the alternatives that were tried are in [docs/archive/APPROACHES.md](archive/APPROACHES.md); performance measurements are in [docs/PERFORMANCE.md](PERFORMANCE.md) and frame pacing in [docs/FRAME_PACING.md](FRAME_PACING.md).

OFXR, Quad Views and Cheeky are upstream projects with our changes. The files we change in them or add are whole files in `native/ofxr/source`, `native/quadviews` and `native/cheeky/source`; the build scripts write them over a pinned upstream checkout in `external\`. How to edit one, compare it with upstream or take a new upstream version: [The three patched layers](DEVELOPING.md#the-three-patched-layers). The DCS engine optimizations (DcsQvCull, with the terrain prefetch fix) are in `native/dcsqvcull`.

The unattended flight rig that tests frame generation in a real DCS (a capture layer, scenarios and verdict scripts) is in [tools/rig](../tools/rig/README.md). Nothing of it is shipped. Branches, worktrees, the quiet lock and what a release is built from are in [docs/DEVELOPING.md](DEVELOPING.md).

## Original files and recovery

The first time the app writes a path it backs up the original (or notes that there was none) under `%LOCALAPPDATA%\DcsControl\originals`. Later launches simply overwrite. **Back to stock DCS** puts every path back: backups are written back, new files are removed, and in `options.lua` only the settings the app changed are restored. Only a running DCS blocks it.

## Build and test

```powershell
./scripts/bootstrap-sdk.ps1
./scripts/fetch-integrations.ps1
./scripts/build-upstream.ps1 -Component cheeky
./scripts/build-ofxr-djules75.ps1
./scripts/build-quadviews.ps1
./scripts/build-dcsqvcull.ps1
./.tools/dotnet/dotnet.exe run --project tests/DcsVr.Tests -c Release
./scripts/build-release.ps1
./scripts/test-release.ps1
```

The CPU optimizations use the Rust MSVC toolchain (`x86_64-pc-windows-msvc`). The release build invokes `scripts/build-dcs-cpu-opt.ps1`, which builds and tests the pinned Cargo dependencies. Set `DCSC_CPU_OPT_DCS` to a local DCS installation to include binary compatibility and real archive tests.

Build scripts pin upstream revisions. Tests use isolated DCS fixtures and never start DCS. Python scripts run with the Python launcher (`py -3 scripts/<name>.py`; `scripts/python.ps1` is the resolver for PowerShell scripts): on a PC without Python on PATH, plain `python` is only the Microsoft Store stub.

`py -3 scripts/package-sources.py` builds the corresponding-source ZIP: the tracked files of this repository and the upstream trees in `external\` with our changes. It stops when the working tree has uncommitted changes or untracked files (`--allow-dirty` packs anyway, `--include-untracked` adds the untracked files), and when Quad Views, OFXR or Cheeky in `external\` were not built from the scripts and layer sources checked out (`scripts/assert-components-current.ps1`): `external\` holds whatever was built last, on any branch.

`build-release.ps1` also makes `DcsControl-<version>-Setup.exe` (`native/setup`, built by `scripts/build-setup.ps1`, with the release ZIP appended) and signs the setup and the ZIP with `scripts/sign-release.ps1`: `<file>.sig` is the base64 of an ECDSA P-256 / SHA-256 signature in IEEE P1363 form, made with the private key in `%USERPROFILE%\.dcs-control-signing\release-signing-key.pem` (never in the repository or a release) and checked against the public key in `src/DcsVr.Core/Updates.cs`. Without the key a developer build warns and stays unsigned; `build-release.ps1 -Sign` fails instead. Before that, `-Sign` gives the setup, the uninstaller and the app's programs Windows' digital signature (`scripts/windows-signature.ps1`): the certificate's private key stays at Certum, so sign in to SimplySign Desktop first; `-NoWindowsSignature "<why>"` builds without. Publish the setup and the ZIP with their `.sha256` and `.sig` files, and the sources ZIP with its `.sha256` (it is not signed), with the release; the in-app updater needs `DcsControl-<version>-Setup.exe` and `DcsControl-<version>-Setup.exe.sig`. More: [validation of the early previews](archive/VALIDATION.md), [adapter contracts](QUAD_FOCUS_ADAPTER.md), [interface notes](INTERFACE.md), [third-party components](THIRD_PARTY.md).

## Command line

```powershell
./DcsVr.Cli.exe inventory
./DcsVr.Cli.exe validate --profile profile.json
./DcsVr.Cli.exe preview --profile profile.json
./DcsVr.Cli.exe status
./DcsVr.Cli.exe launch
./DcsVr.Cli.exe restore
```

`preview` only writes a private staging cache; `apply`, `launch` and `restore` change files. Commands that use the app's state refuse to run when Windows redirects `%LOCALAPPDATA%` into another app's package (pass `--state` to choose a folder).

## Documentation screenshots

The images in `docs/screenshots` are rendered by the app itself with a neutral demo layout, so no real user path appears. Run a release build of `DcsControl.exe` (DCS is not needed):

```powershell
$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = '--force-device-scale-factor=1'
$env:DCSVR_SMOKE_DEMO_ROOT = 'C:\DcsVrDemo\Demo'  # a folder that does not exist yet: a second run needs a new one
$env:DCSVR_SMOKE_SOFTWARE = '1'  # draws without the graphics card
$env:DCSVR_SMOKE_DOC_VIEWS = '1'
$env:DCSVR_TEST_NEURAL_PATH = 'C:\DcsVrDemo\NVIDIA\nvngx_dlssnr.dll'  # your copy of NVIDIA's runtime, never committed; its path is in a picture
./DcsControl.exe --web-smoke <output-folder>\interface
```

`overview-what-runs.png` is the `overview-changes-apply.png` view. The views are 1320×920.
