"""scripts/package-sources.py in a small repository made here: every upstream checkout is in the archive, and without one
of them there is no archive.   py -3 -I scripts/test_package_sources.py"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

SCRIPTS = Path(__file__).resolve().parent
UPSTREAM = ['ofxr', 'ofxr-djules75', 'cheeky', 'quadviews', 'sboys', 'ofxr/external/FidelityFX-SDK-v1.1.4']
failed = 0


def check(what, ok, detail=''):
    global failed
    failed += not ok
    print(f'  {"ok  " if ok else "FAIL"} {what}{"" if ok else f": {detail}"}')


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8')


def commit(path):
    git = ['git', '-C', str(path), '-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'core.hooksPath=none']
    for arguments in (['init', '-q'], ['add', '-A'], ['commit', '-q', '-m', 'made here']):
        subprocess.run(git + arguments, check=True, capture_output=True)


def package(root):
    run = subprocess.run([sys.executable, '-X', 'utf8', str(root / 'scripts/package-sources.py')], capture_output=True, text=True, encoding='utf-8')
    return run.returncode, run.stdout + run.stderr


with tempfile.TemporaryDirectory(prefix='dcsc-sources-', ignore_cleanup_errors=True) as scratch:
    root = Path(scratch) / 'repo'
    for name in ('package-sources.py', 'product_version.py'):
        write(root / 'scripts' / name, (SCRIPTS / name).read_text(encoding='utf-8'))
    write(root / 'scripts/assert-components-current.ps1', 'exit 0\n')  # its own test: test-release-gates.ps1 and the C# suite
    write(root / 'Directory.Build.props', '<Project><PropertyGroup><VersionPrefix>9.9.9</VersionPrefix></PropertyGroup></Project>')
    write(root / '.gitignore', 'external/\nartifacts/\n__pycache__/\n')
    commit(root)
    for name in UPSTREAM:
        write(root / 'external' / name / 'source.cpp', name)
        write(root / 'external' / name / '.gitignore', 'external/\n')
        commit(root / 'external' / name)
    archive = root / 'artifacts/release/DcsControl-9.9.9-sources.zip'

    code, said = package(root)
    names = set(zipfile.ZipFile(archive).namelist()) if archive.exists() else set()
    missing = [name for name in UPSTREAM if f'upstream/{name}/source.cpp' not in names]
    check('every upstream checkout is in the archive', code == 0 and not missing, f'exit {code}, missing {missing}\n{said}')
    archive.unlink(missing_ok=True)

    for name in ('ofxr', 'ofxr/external/FidelityFX-SDK-v1.1.4', 'sboys'):
        away = Path(scratch) / 'away'
        shutil.move(root / 'external' / name / '.git', away)
        code, said = package(root)
        check(f'external/{name} without its .git: an error that names it, no archive', code != 0 and f'external/{name}' in said and not archive.exists(), f'exit {code}\n{said}')
        archive.unlink(missing_ok=True)
        shutil.move(away, root / 'external' / name / '.git')

print(f'package sources: {failed} failed')
sys.exit(1 if failed else 0)
