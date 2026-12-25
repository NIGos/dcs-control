"""Checks what a compiler would find in the files nobody compiles: every script parses, every JSON file loads, every
relative link in a Markdown file leads to a file of the repository, no file holds a merge conflict marker.
    py -3 -I tools/check_text.py             the whole tree, as it is on disk
    py -3 -I tools/check_text.py --staged    the staged files, as they are staged (the commit hook); after a file was
                                             moved or removed, the links of every page too
JavaScript needs node on PATH (skipped with a note without it). Exit 0 fine, 1 the problems are listed. Standard library
and pwsh only. Tests: tools/test_check_text.py.
"""
import argparse
import ast
import json
import os
import posixpath
import re
import shutil
import subprocess
import sys
import tempfile
import warnings

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEPT = re.compile(r'(^|/)(third_party|fixtures)/|^patches/')  # never looked at: upstream code, inputs broken on purpose
UPSTREAM = re.compile(r'^native/(ofxr|quadviews|cheeky)/source/')  # whole upstream files with our changes: conflict markers only
LINK = re.compile(r'\]\(([^)#\s]+)(?:#[^)\s]*)?\)')
FENCE = re.compile(r'```.*?```|`[^`\n]*`', re.S)
MARKER = re.compile(rb'(?m)^(?:<{7} |>{7} |\|{7} )')
PARSE_PS1 = ("$ErrorActionPreference='Stop'; foreach ($f in @($input)) { $t = $e = $null; "
             "[void][Management.Automation.Language.Parser]::ParseFile($f, [ref]$t, [ref]$e); "
             "foreach ($x in $e) { \"$($f)`t$($x.Extent.StartLineNumber)`t$($x.Message)\" } }")


def git(root, *args, **kw):
    return subprocess.run(['git', '-C', root, *args], capture_output=True, check=True, **kw).stdout.decode('utf-8')


def names(root, *args):
    return sorted({f for f in git(root, *args, '-z').split('\0') if f})


def index_copies(root, files, folder):
    """The files whose staged content is not what is on disk, written to the folder: path -> copy."""
    other = sorted(set(names(root, 'diff', '--name-only')) & set(files))
    if other:
        git(root, 'checkout-index', '--prefix=' + folder.replace('\\', '/').rstrip('/') + '/', '-z', '--stdin', input='\0'.join(other).encode('utf-8'))
    return {f: os.path.join(folder, f) for f in other}


def check_python(text):
    try:
        with warnings.catch_warnings():
            warnings.simplefilter('ignore')
            ast.parse(text)
    except SyntaxError as e:
        yield e.lineno, e.msg


def check_json(text):
    try:
        json.loads(text)
    except ValueError as e:
        yield getattr(e, 'lineno', 1), str(e)


def check_links(path, text, known):
    text = FENCE.sub(lambda m: re.sub(r'[^\n]', ' ', m.group(0)), text)
    for m in LINK.finditer(text):
        target = m.group(1).replace('%20', ' ').strip('<>')
        if not re.match(r'[a-z]+:', target) and posixpath.normpath(posixpath.join(posixpath.dirname(path), target)) not in known:
            yield text.count('\n', 0, m.start()) + 1, 'link to %s: no such file in the repository' % target


def with_folders(files):
    """What a link can lead to: the files and every folder above one."""
    known = {'.'}
    for f in files:
        while f and f not in known:
            known.add(f)
            f = posixpath.dirname(f)
    return known


def problems(files, known, pages=None):
    """files: path -> where its content lies on disk; known: what a link can lead to; pages: more pages
    whose links alone are looked at, in the same form."""
    ps1, js = {}, {}
    for path, full in sorted(files.items()):
        with open(full, 'rb') as f:
            data = f.read()
        if b'\0' in data[:8000]:
            continue
        name = path.lower()
        found = [(data.count(b'\n', 0, m.start()) + 1, 'merge conflict marker') for m in MARKER.finditer(data)]
        if not UPSTREAM.search(path):
            text = data.decode('utf-8-sig', errors='replace').replace('\r\n', '\n')
            if name.endswith('.py'):
                found += check_python(text)
            elif name.endswith('.json'):
                found += check_json(text)
            elif name.endswith('.md'):
                found += check_links(path, text, known)
            elif name.endswith('.ps1'):
                ps1[full] = path
            elif name.endswith('.js'):
                js[full] = path
        for line, what in found:
            yield '%s:%s: %s' % (path, line, what)
    for path, full in sorted((pages or {}).items()):
        with open(full, encoding='utf-8-sig', errors='replace') as f:
            for line, what in check_links(path, f.read(), known):
                yield '%s:%s: %s' % (path, line, what)
    if ps1:
        run = subprocess.run(['pwsh', '-NoProfile', '-Command', PARSE_PS1], input='\n'.join(ps1), capture_output=True, text=True, encoding='utf-8')
        for full, line, what in (l.split('\t', 2) for l in run.stdout.splitlines() if l.count('\t') >= 2):
            yield '%s:%s: %s' % (ps1.get(full, full), line, what)
        if run.returncode:
            yield 'pwsh could not parse the scripts: ' + run.stderr.strip()
    node = shutil.which('node')
    for full, path in js.items():
        if not node:
            print('note: node is not here, JavaScript not checked')
            break
        run = subprocess.run([node, '--check', full], capture_output=True, text=True, encoding='utf-8')
        if run.returncode:
            line = re.match(r'.*?:(\d+)\s', run.stderr)
            what = next((l for l in run.stderr.splitlines() if 'Error' in l), 'does not parse')
            yield '%s:%s: %s' % (path, line.group(1) if line else '?', what)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--root', default=ROOT)
    p.add_argument('--staged', action='store_true')
    a = p.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    with tempfile.TemporaryDirectory() as folder:
        pages = []
        if a.staged:
            tracked = names(a.root, 'ls-files', '--cached')
            files = names(a.root, 'diff', '--cached', '--name-only', '--diff-filter=d')
            if names(a.root, 'diff', '--cached', '--name-only', '--no-renames', '--diff-filter=D'):
                pages = [f for f in tracked if f.endswith('.md') and f not in files and not KEPT.search(f) and not UPSTREAM.search(f)]
            copies = index_copies(a.root, [*files, *pages], folder)
            disk = lambda f: copies.get(f, os.path.join(a.root, f))
        else:
            disk = lambda f: os.path.join(a.root, f)
            tracked = files = [f for f in names(a.root, 'ls-files', '--cached', '--others', '--exclude-standard') if os.path.isfile(disk(f))]
        files = {f: disk(f) for f in files if not KEPT.search(f) and os.path.isfile(disk(f))}  # not a submodule's folder
        found = list(problems(files, with_folders(tracked), {f: disk(f) for f in pages}))
    for f in found:
        print('PROBLEM ' + f)
    if not found:
        print('text: %d files fine' % len(files))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
