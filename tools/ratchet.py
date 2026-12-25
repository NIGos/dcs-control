"""Keeps the code from getting worse: what is over a limit today is written down, may shrink, and may not grow.

    py -3 -I tools/ratchet.py                 check (exit 0 fine, 1 something got worse, each with the way out)
    py -3 -I tools/ratchet.py --update        write down what got better (never what got worse)
    py -3 -I tools/ratchet.py --accept <rule> <item> "<reason>"   allow one thing after all, with its reason
    py -3 -I tools/ratchet.py --start         write the first record (refused when there is one)
    py -3 -I tools/ratchet.py --list          every measured item, over a limit or not

The record is tools/ratchet.txt: rule, item, value, reason (tab separated, one item a line). A topic branch commits it
only for an --accept; whoever merges runs --update, so branches do not collide in it.

size      A source file of more than SIZE_LIMIT lines. A new one is split; an old one may grow by SIZE_SLACK over its
          record (a fix must not wait for a split), then something has to leave it.
rejected  A lever of docs/LEVERS.md with a negative verdict that is still in the build as dev-only, diagnostic or research.
          A rejected experiment leaves the code in the same round: its code stays in an archive tag, its verdict in
          MEASUREMENTS, its row goes to "Removed". A reason to keep it goes in its Status cell: "kept: <reason>".
unused    A script or tool no other file of the repository names (tests are found by their name, so they do not count).
          Name it in the README of its folder, or let it go to an archive tag.
unbuilt   A source file of the engine module that neither the payload nor the loader includes.
patches   The number of patches of an upstream component, PATCH_SLACK above its record: time to fold a round's patches
          into the themed ones.
The flight scripts (tools/live) have no size and no "unused": they are copies of the rig's working files.
Standard library only; reads the working copy, changes only tools/ratchet.txt. Tests: tools/test_ratchet.py.
"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECORD = 'tools/ratchet.txt'
SIZE_LIMIT, SIZE_SLACK, PATCH_SLACK = 1500, 100, 15
SOURCE = ('.h', '.hpp', '.inc', '.cpp', '.c', '.cs', '.js', '.css', '.py', '.ps1', '.rs', '.hlsl')
TEXT = SOURCE + ('.md', '.txt', '.json', '.cmd', '.bat', '.yml', '.csproj', '.props', '.cmake', '.lua', '.toml')
NOT_OURS = re.compile(r'(^|/)third_party/|^patches/|^native/dcsqvcull/src/resolve/manifest_gen\.h$')  # upstream or generated
TOOL_FOLDERS = ('scripts/', 'tools/', 'native/dcsqvcull/tools/')
FLIGHTS = 'tools/live/'  # one-off by nature, tidied once per release (tools/live/README.md)
TOOL = ('.py', '.ps1', '.cmd', '.bat', '.cpp', '.c')
ENGINE = 'native/dcsqvcull/src/'
ENGINE_UNITS = ('main.cpp', 'loader.cpp', 'd3d_vtbl.c')
PATCH_SETS = ('patches/ofxr-djules75/', 'patches/quadviews/')
NEGATIVE = re.compile(r'^\W*(?:\w[\w ]{0,30}?\s)?(?:NO-GO|KILL)\b|^\W*peer: [^|]{0,30}?(?:rejected|no[ -]g(?:ain|o))\b|^\W*closed\b')
TOOL_NAME = re.compile(r'\.(?:py|ps1|cmd|bat|cpp|c)\.?$')
IMPORT = re.compile(r'(?m)^\s*(?:from\s+(\w+)|import\s+([\w, ]+))')
INCLUDE = re.compile(r'(?m)^\s*#\s*include\s+"([^"]+)"')

WAY_OUT = {
    'size': 'move something out of it, or',
    'rejected': 'take the code out (archive tag), or write "kept: <reason>" in its Status cell, or',
    'unused': 'name it in a README, or remove it, or',
    'unbuilt': 'include it, move it to test/, or remove it, or',
    'patches': 'fold the newest patches into the themed ones, or',
}


def is_test(path):
    return re.match(r'test[-_]', path.rsplit('/', 1)[-1]) is not None


def tracked(root):
    """What git tracks, plus new files not ignored."""
    out = subprocess.run(['git', '-C', root, 'ls-files', '-z', '--cached', '--others', '--exclude-standard'], capture_output=True, check=True).stdout
    return sorted({f for f in out.decode('utf-8').split('\0') if f and os.path.isfile(os.path.join(root, f))})


def read(root, path):
    with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
        return f.read()


def measure_size(texts):
    return {f: t.count('\n') for f, t in texts.items() if f.endswith(SOURCE) and not f.startswith(FLIGHTS) and not NOT_OURS.search(f)}


def measure_rejected(texts):
    """Rows of LEVERS whose verdict is negative and whose code is still built without a stated reason."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'check_levers_doc.py')
    spec = importlib.util.spec_from_file_location('check_levers_doc', path)
    doc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(doc)
    out = {}
    for table in doc.tables(texts.get('docs/LEVERS.md', '')):
        if 'verdict' not in table.header or 'status' not in table.header:
            continue
        for row in table.rows:
            verdict = re.sub(r'^\W*\[', '', row.col('verdict'))
            status = row.col('status').strip().lower()
            if status.startswith(('dev-only', 'diagnostic', 'research')) and NEGATIVE.search(verdict) and not re.search(r'kept:\s*\S', status):
                out[row.name()] = 1
    return out


def measure_unused(texts):
    named = {}
    for f, text in texts.items():
        names = {n.strip('.') for n in set(re.split(r'[^\w.-]+', text)) if TOOL_NAME.search(n)}
        if f.endswith('.py'):
            for a, b in IMPORT.findall(text):
                names.update(n.strip().split(' ')[0] + '.py' for n in (a or b).split(','))
        for n in names:
            named.setdefault(n, set()).add(f)
    out = {}
    for f in texts:
        folder, name = f.rpartition('/')[::2]
        if not f.startswith(TOOL_FOLDERS) or f.startswith(FLIGHTS) or not f.endswith(TOOL) or is_test(f) or named.get(name, set()) - {f, RECORD}:
            continue
        # A program its folder's build script names without the extension.
        stem = re.compile(r'(?<![\w.-])' + re.escape(name.rpartition('.')[0]) + r'(?![\w-])')
        if not any(g.endswith(('.ps1', '.bat')) and g.rpartition('/')[0] == folder and stem.search(t) for g, t in texts.items() if g != f):
            out[f] = 1
    return out


def measure_unbuilt(texts):
    reached, todo = set(), [ENGINE + u for u in ENGINE_UNITS]
    while todo:
        f = os.path.normpath(todo.pop()).replace('\\', '/')
        if f in reached or f not in texts:
            continue
        reached.add(f)
        for name in INCLUDE.findall(texts[f]):
            todo += [os.path.dirname(f) + '/' + name, ENGINE + name]
    return {f: 1 for f in texts if f.startswith(ENGINE) and f.endswith(SOURCE) and f not in reached}


def measure_patches(files):
    return {s: sum(f.startswith(s) and f.endswith('.patch') for f in files) for s in PATCH_SETS}


def measure(root):
    files = tracked(root)
    texts = {f: read(root, f) for f in files if f.endswith(TEXT) and 'third_party/' not in f and not f.startswith('patches/')}
    return {'size': measure_size(texts), 'rejected': measure_rejected(texts), 'unused': measure_unused(texts),
            'unbuilt': measure_unbuilt(texts), 'patches': measure_patches(files)}


def over(rule, value):
    """Does an item need a line in the record?"""
    return value > SIZE_LIMIT if rule == 'size' else True


def load(root):
    out = {}
    path = os.path.join(root, RECORD)
    if os.path.isfile(path):
        for n, line in enumerate(read(root, RECORD).splitlines(), 1):
            if not line.strip() or line.startswith('#'):
                continue
            part = line.split('\t')
            if len(part) < 3 or part[0] not in WAY_OUT or not part[2].isdigit():
                raise ValueError('%s line %d is not "rule<TAB>item<TAB>value[<TAB>reason]"' % (RECORD, n))
            out[(part[0], part[1])] = (int(part[2]), part[3] if len(part) > 3 else '')
    return out


def save(root, record):
    head = ('# What is over a limit of tools/ratchet.py today: it may shrink, not grow. Written by --update and --accept.\n'
            '# rule\titem\tvalue\treason\n')
    body = ''.join('%s\t%s\t%d%s\n' % (r, i, v, '\t' + why if why else '') for (r, i), (v, why) in sorted(record.items()))
    os.makedirs(os.path.dirname(os.path.join(root, RECORD)), exist_ok=True)
    with open(os.path.join(root, RECORD), 'w', encoding='utf-8', newline='\n') as f:
        f.write(head + body)


def compare(measured, record):
    """(worse, better): lines to print for what got worse, and the record with what got better."""
    worse, better = [], {}
    slack = {'size': SIZE_SLACK, 'patches': PATCH_SLACK}
    for rule, items in measured.items():
        for item, value in sorted(items.items()):
            if not over(rule, value):
                continue
            known = record.get((rule, item))
            if known is None:
                worse.append((rule, item, value, None))
                continue
            better[(rule, item)] = (min(value, known[0]), known[1])
            if value > known[0] + slack.get(rule, 0):
                worse.append((rule, item, value, known[0]))
    return worse, better


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--root', default=ROOT)
    p.add_argument('--update', action='store_true')
    p.add_argument('--start', action='store_true')
    p.add_argument('--accept', nargs=3, metavar=('RULE', 'ITEM', 'REASON'))
    p.add_argument('--list', action='store_true')
    a = p.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    measured, record = measure(a.root), load(a.root)
    if a.list:
        for rule, items in measured.items():
            for item, value in sorted(items.items(), key=lambda x: (-x[1], x[0])):
                print('%s\t%s\t%d' % (rule, item, value))
        return 0
    if a.accept:
        rule, item, why = a.accept
        value = measured.get(rule, {}).get(item)
        if value is None or not why.strip() or '\t' in why:
            print('ratchet: %s has no item "%s" now, or the reason is empty' % (rule, item))
            return 2
        record[(rule, item)] = (value, ' '.join(why.split()))
        save(a.root, record)
        print('ratchet: %s %s accepted at %d' % (rule, item, value))
        return 0
    worse, better = compare(measured, record)
    if a.start:
        if record:
            print('ratchet: there is a record already (%d lines); --update or --accept' % len(record))
            return 2
        better.update({(rule, item): (value, '') for rule, item, value, _ in worse})
        save(a.root, better)
        print('ratchet: %d lines recorded' % len(better))
        return 0
    if a.update and better != record:
        save(a.root, better)
        print('ratchet: record tightened (%d lines before, %d now)' % (len(record), len(better)))
    for rule, item, value, known in worse:
        what = '%d' % value if known is None else '%d, was %d' % (value, known)
        print('WORSE %-8s %s (%s): %s\n      py -3 -I tools/ratchet.py --accept %s "%s" "<reason>"' % (rule, item, what, WAY_OUT[rule], rule, item))
    if not worse:
        gone = len(record) - len(better) + sum(better[k][0] < record[k][0] for k in better)
        note = '; %d could be tightened (--update)' % gone if gone and not a.update else ''
        print('ratchet: nothing got worse (%s)%s' % (', '.join('%s %d' % (r, sum(over(r, v) for v in measured[r].values())) for r in measured), note))
    return 1 if worse else 0


if __name__ == '__main__':
    sys.exit(main())
