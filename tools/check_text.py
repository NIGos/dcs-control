"""Checks what a compiler would find in the files nobody compiles: every script parses, every JSON file loads, every
relative link in a Markdown file leads to a file, no file holds a merge conflict marker.
    py -3 -I tools/check_text.py [--staged]      --staged: only the staged files (the pre-commit hook)
JavaScript needs node on PATH (skipped with a note without it). Exit 0 fine, 1 the problems are listed. Standard library
and pwsh only. Tests: tools/test_check_text.py.
"""
import argparse
import ast
import json
import os
import re
import shutil
import subprocess
import sys
import warnings

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NOT_OURS = re.compile(r'(^|/)(third_party|fixtures)/|^patches/')  # upstream code, and test inputs that are broken on purpose
LINK = re.compile(r'\]\(([^)#\s]+)(?:#[^)\s]*)?\)')
FENCE = re.compile(r'```.*?```|`[^`\n]*`', re.S)
MARKER = re.compile(r'(?m)^(?:<{7} |>{7} |\|{7} )')
PARSE_PS1 = ("$ErrorActionPreference='Stop'; foreach ($f in @($input)) { $t = $e = $null; "
             "[void][Management.Automation.Language.Parser]::ParseFile($f, [ref]$t, [ref]$e); "
             "foreach ($x in $e) { \"$($f):$($x.Extent.StartLineNumber): $($x.Message)\" } }")


def git_files(root, staged):
    what = ['diff', '--cached', '--name-only', '--diff-filter=d'] if staged else ['ls-files', '--cached', '--others', '--exclude-standard']
    out = subprocess.run(['git', '-C', root, *what, '-z'], capture_output=True, check=True).stdout.decode('utf-8')
    return sorted({f for f in out.split('\0') if f and not NOT_OURS.search(f) and os.path.isfile(os.path.join(root, f))})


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


def check_links(root, path, text):
    text = FENCE.sub(lambda m: re.sub(r'[^\n]', ' ', m.group(0)), text)
    for m in LINK.finditer(text):
        target = m.group(1).replace('%20', ' ').strip('<>')
        if not re.match(r'[a-z]+:', target) and not os.path.exists(os.path.join(root, os.path.dirname(path), target)):
            yield text.count('\n', 0, m.start()) + 1, 'link to %s: no such file' % target


def problems(root, files):
    ps1, js = [], []
    for path in files:
        name = path.lower()
        full = os.path.join(root, path)
        if name.endswith(('.py', '.json', '.md', '.ps1', '.js', '.cs', '.h', '.inc', '.cpp', '.txt')):
            with open(full, encoding='utf-8-sig', errors='replace') as f:
                text = f.read()
            found = [(text.count('\n', 0, m.start()) + 1, 'merge conflict marker') for m in MARKER.finditer(text)]
            if name.endswith('.py'):
                found += check_python(text)
            elif name.endswith('.json'):
                found += check_json(text)
            elif name.endswith('.md'):
                found += check_links(root, path, text)
            for line, what in found:
                yield '%s:%s: %s' % (path, line, what)
        if name.endswith('.ps1'):
            ps1.append(full)
        if name.endswith('.js'):
            js.append(full)
    if ps1:
        run = subprocess.run(['pwsh', '-NoProfile', '-Command', PARSE_PS1], input='\n'.join(ps1), capture_output=True, text=True, encoding='utf-8')
        yield from run.stdout.splitlines()
        if run.returncode:
            yield 'pwsh could not parse the scripts: ' + run.stderr.strip()
    node = shutil.which('node')
    for full in js:
        if not node:
            print('note: node is not here, JavaScript not checked')
            break
        run = subprocess.run([node, '--check', full], capture_output=True, text=True, encoding='utf-8')
        if run.returncode:
            yield ' '.join(run.stderr.split()[:30])


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--root', default=ROOT)
    p.add_argument('--staged', action='store_true')
    a = p.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    files = git_files(a.root, a.staged)
    found = list(problems(a.root, files))
    for f in found:
        print('PROBLEM ' + f)
    if not found:
        print('text: %d files fine' % len(files))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
