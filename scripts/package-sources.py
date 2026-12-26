"""Package the corresponding source: this repository as committed, and the patched upstream trees it was built from.

Run with the Python launcher:  py -3 scripts/package-sources.py

It refuses a working tree with uncommitted changes or untracked files (the archive would not be what the commit says),
and upstream trees in external/ that were not built from the scripts and sources checked out here (external/ holds
whatever was built last, on any branch). Only tracked files of this repository are packed.

  --allow-dirty         pack the tracked files as they are on disk, uncommitted edits included
  --include-untracked   also pack untracked files that are not ignored (implies --allow-dirty)
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import zipfile

from product_version import product_version

parser = argparse.ArgumentParser(description='Package the corresponding source ZIP.')
parser.add_argument('--allow-dirty', action='store_true', help='pack although the working tree has uncommitted changes or untracked files')
parser.add_argument('--include-untracked', action='store_true', help='also pack untracked, non-ignored files (implies --allow-dirty)')
options = parser.parse_args()

root = Path(__file__).resolve().parent.parent


def git(path, *arguments):
    return subprocess.check_output(['git', '-C', str(path), *arguments]).decode()


dirty = [line for line in git(root, 'status', '--porcelain').splitlines() if line.strip()]
if dirty and not (options.allow_dirty or options.include_untracked):
    shown = '\n  '.join(dirty[:20]) + ('\n  ...' if len(dirty) > 20 else '')
    sys.exit('The working tree is not clean, so the archive would not be the committed source:\n  ' + shown
             + '\nCommit or remove these, or pass --allow-dirty (tracked files as they are on disk; --include-untracked adds the untracked ones).')

# The upstream trees must be the ones this checkout's scripts and sources produce (build stamps, scripts/layer-source.ps1).
check = subprocess.run(['pwsh', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(root / 'scripts/assert-components-current.ps1')])
if check.returncode != 0:
    sys.exit('The upstream sources in external/ do not match this checkout: nothing was packed.')

# Every upstream tree must be a checkout of its own: in a plain folder git answers for this repository, which ignores
# external/, so the tree would be missing from the archive without a word.
upstream = ['ofxr', 'ofxr-djules75', 'cheeky', 'quadviews', 'sboys', 'ofxr/external/FidelityFX-SDK-v1.1.4']
absent = [f'external/{name}' for name in upstream if not (root / 'external' / name / '.git').exists()]
if absent:
    sys.exit(f'No git checkout in {", ".join(absent)}: the sources archive would lack it, so nothing was packed.')

destination = root / f'artifacts/release/DcsControl-{product_version()}-sources.zip'
destination.parent.mkdir(parents=True, exist_ok=True)
revisions = {}
added = set()

with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
    def add(path, name):
        # General-purpose SDK/build executables have their own vendor distribution.
        # Obtain them from the pinned official checkouts; keep all modified source here.
        if name.startswith('upstream/') and path.suffix.lower() in {'.exe','.dll','.lib','.pdb'}:
            return
        if path.is_file() and name not in added:
            archive.write(path, name)
            added.add(name)

    def repository(path, prefix):
        # An upstream tree as it was built: our sources change tracked files and add new ones, so untracked files count.
        revision = git(path, 'rev-parse', 'HEAD').strip()
        revisions[prefix] = revision
        files = git(path, 'ls-files', '-z', '--cached', '--others', '--exclude-standard').split('\0')
        for relative in filter(None, files):
            full = path / relative
            if full.is_dir() and (full / '.git').exists():
                repository(full, prefix + '/' + relative)
            else:
                add(full, prefix + '/' + relative)

    listing = ['ls-files', '-z', '--cached'] + (['--others', '--exclude-standard'] if options.include_untracked else [])
    for relative in filter(None, git(root, *listing).split('\0')):
        add(root / relative, 'manager/' + relative)
    revisions['manager'] = git(root, 'rev-parse', 'HEAD').strip() + (' (with uncommitted changes)' if dirty else '')
    # The last one, OFXR's build dependency, is a separate checkout, not an upstream gitlink: packed at the end.
    for name in upstream[:-1]:
        repository(root / 'external' / name, 'upstream/' + name)
    # The host and runtime of the profiles without Quad Views are built from the pinned source as it is; the runtime's one
    # corrected shader is made by manager/scripts/cheeky-stereo-runtime.py.
    pinned = subprocess.run(['git', '-C', str(root / 'external/cheeky'), 'archive', '--format=zip', 'HEAD'], check=True, capture_output=True).stdout
    with zipfile.ZipFile(io.BytesIO(pinned)) as tree:
        for entry in tree.infolist():
            if not entry.is_dir() and Path(entry.filename).suffix.lower() not in {'.exe', '.dll', '.lib', '.pdb'}:
                archive.writestr('upstream/cheeky-0.5.4/' + entry.filename, tree.read(entry))
    revisions['upstream/cheeky-0.5.4'] = revisions['upstream/cheeky']
    repository(root / 'external' / upstream[-1], 'upstream/' + upstream[-1])
    archive.writestr('UPSTREAM_REVISIONS.json', json.dumps(revisions, indent=2))
    archive.writestr('SOURCE_README.txt', 'Corresponding source. Build instructions: manager/README.md and manager/docs/THIRD_PARTY.md.\nThe Cheeky focus adapter, the Quad Views changes and the FidelityFX build fixes are included. The shipped OFXR layer is upstream/ofxr-djules75: tag 0.2.9.1 with DCS Control\'s changes.\nThe files DCS Control changed in OFXR, Quad Views and Cheeky, or added to them, are in manager/native/ofxr/source, manager/native/quadviews and manager/native/cheeky/source; the build scripts write them over the pinned upstream commit.\nUPSTREAM_REVISIONS.json lists base commits; snapshots include local modifications.\nGeneral-purpose SDK executables, binary libraries and debug symbols are excluded. Obtain MSVC, Windows SDK and the FidelityFX SDK build tools from the pinned official distributions before overlaying these source snapshots.\nSboys private functionality is not included. Vendor packages retain their own terms.\n')

digest = hashlib.sha256(destination.read_bytes()).hexdigest()
destination.with_suffix('.zip.sha256').write_text(digest + '\n', encoding='ascii')
print(f'{destination}: {len(added)} source files, {destination.stat().st_size:,} bytes')

# Release order: build-release.ps1 -Sign, then this script, then test-release.ps1 -Publish (it records the hashes of
# every published file, this archive included, for upload-release.ps1, which refuses a release without it). The check
# of the published files runs here too, with this archive in it: no private key, no user profile path, no personal
# data, and every tracked file as it is in this checkout.
version = product_version()
if all((destination.parent / name).exists() for name in (f'DcsControl-{version}-win-x64.zip', f'DcsControl-{version}-Setup.exe')):
    verified = subprocess.run(['pwsh', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(root / 'scripts/verify-release-archives.ps1')])
    if verified.returncode != 0:
        sys.exit(f'{destination.name} was written but did not pass scripts/verify-release-archives.ps1: do not publish it.')
else:
    print('Not checked: there is no release ZIP and setup of this version next to it (scripts/verify-release-archives.ps1 checks the three together).')
