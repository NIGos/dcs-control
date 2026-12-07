"""Reproduce the adapter from pristine pinned files, without changing the live checkout."""
from pathlib import Path
import shutil
import subprocess
import sys
import uuid

root = Path(__file__).resolve().parent.parent
upstream = root / 'external/cheeky'
expected = 'd6c18b23d31f7339735114c621bc3f9066e1a32d'
revision = subprocess.check_output(['git', '-C', str(upstream), 'rev-parse', 'HEAD'], text=True).strip()
if revision != expected:
    raise RuntimeError('The reproduction check requires the pinned Cheeky revision.')

fixture = root / 'artifacts/patch-reproduction' / uuid.uuid4().hex
fixture.mkdir(parents=True)
# Every pinned file the patch changes, and every file it adds, from the live checkout: a hand-kept list fell behind.
inputs = [p for p in subprocess.check_output(['git', '-C', str(upstream), 'diff', '--name-only', '-z', expected], text=True).split('\0') if p]
added = [p for p in subprocess.check_output(['git', '-C', str(upstream), 'ls-files', '--others', '--exclude-standard', '-z'], text=True).split('\0') if p]
# The copy is a git checkout of the pinned revision (a local clone sharing the live checkout's objects, nothing
# fetched), so patch-cheeky.py's own guard (external/cheeky at the pinned revision) runs here as in a normal build.
# A copy without .git made that guard read the enclosing DCS Control repository's HEAD and always fail.
pristine = fixture / 'external/cheeky'
subprocess.run(['git', 'clone', '--quiet', '--no-checkout', '--shared', str(upstream), str(pristine)], check=True)
subprocess.run(['git', '-C', str(pristine), '-c', 'advice.detachedHead=false', 'checkout', '--quiet', expected], check=True)

(fixture / 'scripts').mkdir()
shutil.copyfile(root / 'scripts/patch-cheeky.py', fixture / 'scripts/patch-cheeky.py')
shutil.copytree(root / 'patches/cheeky', fixture / 'patches/cheeky')
script = fixture / 'scripts/patch-cheeky.py'
subprocess.run([sys.executable, str(script)], check=True)
outputs = inputs + added
first = {relative: (fixture / 'external/cheeky' / relative).read_text(encoding='utf-8') for relative in outputs}
for relative, value in first.items():
    if value != (upstream / relative).read_text(encoding='utf-8'):
        raise RuntimeError(f'Pristine-source reproduction differs from the built checkout: {relative}')

subprocess.run([sys.executable, str(script)], check=True)
for relative, value in first.items():
    if value != (fixture / 'external/cheeky' / relative).read_text(encoding='utf-8'):
        raise RuntimeError(f'Second patch changed the source: {relative}')
print(f'PASS pristine pinned-source reproduction and idempotence: {len(outputs)} files')
# Kept only when the check fails, to look at. Git writes its objects read-only: clear the flag before removing.
def _writable_then_retry(function, path, _):
    import os, stat
    os.chmod(path, stat.S_IWRITE)
    function(path)
shutil.rmtree(fixture, onerror=_writable_then_retry)
