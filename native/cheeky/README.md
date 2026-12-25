# Cheeky, DCS Control's build

DLSS 5 and foveated DLSS are [CheekyFoveatedDLSS](https://github.com/ClarkCheekyKent/CheekyFoveatedDLSS) 0.5.4 (commit
`d6c18b23d31f7339735114c621bc3f9066e1a32d`, GPL-3.0, its authors' work) with DCS Control's changes.

- `source/`: every file DCS Control changed or added, whole, at its path in Cheeky, under Cheeky's licence. Added files are
  named `dcs_*`; the one exception, `bootstrap/dxgi_proxy.cpp`, takes the place of upstream's. Cheeky's other files are not here:
  `scripts/fetch-integrations.ps1` clones the pinned commit into `external/cheeky` and `scripts/cheeky-source.ps1`, the first
  step of the build (`scripts/build-upstream.ps1 -Component cheeky`), writes these over it (`scripts/layer-source.ps1`).
- To change something, edit it here, never in `external/`: a build stops when a file there was edited by hand. To change a file
  of Cheeky that is not here yet, commit it first as Cheeky has it, then change it. The reason goes into the commit message, and
  into a comment where the code needs it.
- `src/d3d_shaders.hpp` is not here: the shaders' bytecode is compiled from the sources by the same script, with the Windows
  SDK's fxc.
- What differs from upstream: after a build `git -C external/cheeky diff HEAD` and the untracked files there. From here, for the
  files that are upstream's: `git diff "$(git log --format=%H --grep "^Cheeky: the upstream files" -1)" HEAD -- native/cheeky/source`
  (`--relative=native/cheeky/source` makes it a patch that applies to Cheeky).
- Why a line is as it is: `git blame`. Each theme is one commit with its reasons; [CHANGES.md](CHANGES.md) has the short form.
- A new version of Cheeky: [docs/DEVELOPING.md](../../docs/DEVELOPING.md#the-three-patched-layers), "Take a new upstream version".
