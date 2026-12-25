# OFXR, DCS Control's build

The frame generation layer is the djules75 fork of OFXR Bridge, tag 0.2.9.1 (commit
`8cdee48ec97afc41cff0a48c68a44566643c9943`, LGPL-3.0-or-later), with DCS Control's changes.

- `source/`: every file DCS Control changed or added, whole, at its path in the fork. They are under the fork's licence.
  The fork's other files are not here: `scripts/build-ofxr-djules75.ps1` fetches the pinned commit into
  `external/ofxr-djules75` and writes these over it (`scripts/layer-source.ps1`). To change a file of the fork that is not
  here yet, commit it first as the fork has it, then change it.
- Edit here, never in `external/`: a build stops when a file there was edited by hand.
- What DCS Control changed, against the fork (the first commit of this folder holds the fork's own files):
  `git diff "$(git log --format=%H --grep "^OFXR: the upstream files" -1)" HEAD -- native/ofxr/source`
  (add `--relative=native/ofxr/source` for a patch that applies to the fork, as for a proposal to its author).
- [HISTORY.md](HISTORY.md): the old patch numbers.
