"""Keeps the code from getting worse: what is over a limit today is written down, may shrink, and may not grow.

    py -3 -I tools/ratchet.py                 check (exit 0 fine, 1 something got worse, each with the way out)
    py -3 -I tools/ratchet.py --staged        only what the staged files make worse, as they are staged (the commit hook)
    py -3 -I tools/ratchet.py --update        write down what got better (never what got worse)
    py -3 -I tools/ratchet.py --accept <rule> <item> "<reason>"   allow one thing after all, with its reason (an item
                                              with * allows every one of that name that is over its limit now)
    py -3 -I tools/ratchet.py --start         write the first record (refused when there is one)
    py -3 -I tools/ratchet.py --list          every measured item, over a limit or not

The record is tools/ratchet.txt: rule, item, value, reason (tab separated, one item a line). A topic branch commits it
only for an --accept; whoever merges runs --update, so branches do not collide in it.

size      A source file of more than SIZE_LIMIT lines. It stops SIZE_SLACK lines later, over the limit or over its record: a
          fix never waits for a split. Then something leaves the file along a seam. A whole upstream file in
          native/<layer>/source is counted too: it cannot be split, but our part can go into a file of its own.
rejected  A lever of docs/LEVERS.md that is still in the build as dev-only, diagnostic or research although its verdict says
          no, or although nothing says why it stays. A rejected experiment leaves the code in the same round: its code
          stays in an archive tag, its verdict in MEASUREMENTS, its row says "removed". One that stays has its reason in
          its Status cell: "kept: <reason>".
unused    A script or tool no other file of the repository names (tests are found by their name, so they do not count).
          Name it in the README of its folder, or let it go to an archive tag.
unbuilt   A source file of the engine module that neither the payload nor the loader includes, or a file of its tests that
          no program includes: after a split, a test that runs nowhere.
The flight scripts (tools/live) have no size and no "unused": they are copies of the rig's working files.
Two branches may both change the record: git keeps both lines, the larger value counts until the next --update.
Standard library only; changes only tools/ratchet.txt. Tests: tools/test_ratchet.py.
"""
import argparse
import fnmatch
import importlib.util
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECORD = 'tools/ratchet.txt'
SIZE_LIMIT, SIZE_SLACK = 1500, 100
SOURCE = ('.h', '.hpp', '.inc', '.cpp', '.c', '.cs', '.js', '.css', '.py', '.ps1', '.rs', '.hlsl')
TEXT = SOURCE + ('.md', '.txt', '.json', '.cmd', '.bat', '.yml', '.csproj', '.props', '.cmake', '.lua', '.toml')
NOT_OURS = re.compile(r'(^|/)third_party/|^patches/|^native/dcsqvcull/src/resolve/manifest_gen\.h$')  # upstream or generated
UPSTREAM = re.compile(r'native/(?:ofxr|quadviews|cheeky)/source/')  # whole upstream files with our changes, and ours beside them
TOOL_FOLDERS = ('scripts/', 'tools/', 'native/dcsqvcull/tools/')
FLIGHTS = 'tools/live/'  # one-off by nature, tidied once per release (tools/live/README.md)
TOOL = ('.py', '.ps1', '.cmd', '.bat', '.cpp', '.c')
MODULE = 'native/dcsqvcull/'
ENGINE, ENGINE_TESTS = MODULE + 'src/', MODULE + 'test/'
NEGATIVE = re.compile(r'^\W*(?:\w[\w ]{0,30}?\s)?(?:NO-GO|KILL)\b|^\W*peer: [^|]{0,30}?(?:rejected|no[ -]g(?:ain|o))\b|^\W*closed\b')
GOOD_OR_OPEN = re.compile(r'^\W*(?:(?:peer: )?(?:GO|PASS|KEEP|GOOD|OPEN|NOT RESOLVED|INVALID|NO DATA|shipped|waits|queue)\b|Q\?|$)')
REASON = re.compile(r'^(?:dev-only|research)\s*:\s*\S')
TOOL_NAME = re.compile(r'\.(?:py|ps1|cmd|bat|cpp|c)\.?$')
IMPORT = re.compile(r'(?m)^\s*(?:from\s+(\w+)|import\s+([\w, ]+))')
INCLUDE = re.compile(r'(?m)^\s*#\s*include\s+"([^"]+)"')

LAYER_SIZE = 'upstream\'s file stays whole: put the new part into a file of its own beside it'
WAY_OUT = {
    'size': 'move a part of it into a file with a name of its own',
    'rejected': 'take the code out (an archive tag keeps it), or say in its Status cell why it stays, "kept: <reason>"',
    'unused': 'name it in a README, or remove it',
    'unbuilt': 'include it where it belongs, or remove it',
}


def is_test(path):
    return re.match(r'test[-_]', path.rsplit('/', 1)[-1]) is not None


def load_tool(name):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name + '.py')
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def git(root, *args):
    out = subprocess.run(['git', '-C', root, *args, '-z'], capture_output=True, check=True).stdout.decode('utf-8')
    return sorted({f for f in out.split('\0') if f})


def read(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()


def read_texts(root, staged):
    """Path -> text of what git tracks and what is new and not ignored; staged: of what the commit will hold."""
    wanted = lambda f: f.endswith(TEXT) and 'third_party/' not in f and not f.startswith('patches/')
    if not staged:
        return {f: read(os.path.join(root, f)) for f in git(root, 'ls-files', '--cached', '--others', '--exclude-standard')
                if wanted(f) and os.path.isfile(os.path.join(root, f))}
    files = [f for f in git(root, 'ls-files', '--cached') if wanted(f)]
    with tempfile.TemporaryDirectory() as folder:
        copies = load_tool('check_text').index_copies(root, files, folder)
        return {f: read(copies.get(f, os.path.join(root, f))) for f in files}


def measure_size(texts):
    return {f: t.count('\n') for f, t in texts.items() if f.endswith(SOURCE) and not f.startswith(FLIGHTS) and not NOT_OURS.search(f)}


def measure_rejected(texts):
    """Rows of LEVERS whose code is still built without a stated reason, although the verdict says no or, for a lever (not
    an instrument), says nothing this script reads as good or open: a new way to write "no" is asked about, not missed."""
    doc, out = load_tool('check_levers_doc'), {}
    for table in doc.tables(texts.get('docs/LEVERS.md', '')):
        if 'verdict' not in table.header or 'status' not in table.header:
            continue
        for row in table.rows:
            verdict = re.sub(r'^\W*\[', '', row.col('verdict'))
            status = row.col('status').strip().lower()
            if not status.startswith(('dev-only', 'diagnostic', 'research')) or re.search(r'kept:\s*\S', status):
                continue
            unclear = not status.startswith('diagnostic') and not GOOD_OR_OPEN.search(verdict) and not REASON.search(status)
            if NEGATIVE.search(verdict) or unclear:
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
    """Follows the includes from the programs CMakeLists.txt or a script names (a "*" or "${...}" in a name stands for
    anything): src/ from the module's own two, test/ from every one."""
    cmake = re.sub(r'(?m)#.*$', '', texts.get(MODULE + 'CMakeLists.txt', ''))
    named = re.findall(r'(?<![\w/.}-])((?:src|test|tools)/[\w./${}*-]+\.c(?:pp)?)\b', cmake)
    for f, text in texts.items():
        if f.endswith(('.ps1', '.bat', '.cmd')):
            named += re.findall(MODULE + r'((?:src|test|tools)/[\w./-]+\.c(?:pp)?)\b', text.replace('\\', '/'))
    named = [MODULE + re.sub(r'\$\{[^}]*\}', '*', n) for n in named]
    units = {f for f in texts if f.startswith(MODULE) and f.endswith(('.cpp', '.c')) and any(fnmatch.fnmatchcase(f, n) for n in named)}

    def reach(todo, seen=()):
        reached, todo = set(seen), list(todo)
        while todo:
            f = os.path.normpath(todo.pop()).replace('\\', '/')
            if f in reached or f not in texts:
                continue
            reached.add(f)
            for name in INCLUDE.findall(texts[f]):
                todo += [os.path.dirname(f) + '/' + name, ENGINE + name, ENGINE_TESTS + name]
        return reached
    own = reach(f for f in units if f.startswith(ENGINE))
    every = reach(units, own)
    return {f: 1 for f in texts if f.endswith(SOURCE) and (f.startswith(ENGINE) and f not in own or
                                                          f.startswith(ENGINE_TESTS) and f.endswith(('.h', '.inc', '.cpp', '.c')) and f not in every)}


def measure(root, staged=False):
    texts = read_texts(root, staged)
    return {'size': measure_size(texts), 'rejected': measure_rejected(texts), 'unused': measure_unused(texts), 'unbuilt': measure_unbuilt(texts)}


def over(rule, value):
    """Does an item need a line in the record?"""
    return value > SIZE_LIMIT if rule == 'size' else True


def load(root):
    out = {}
    path = os.path.join(root, RECORD)
    if os.path.isfile(path):
        for n, line in enumerate(read(path).splitlines(), 1):
            if not line.strip() or line.startswith('#'):
                continue
            part = line.split('\t')
            if len(part) < 3 or part[0] not in WAY_OUT or not part[2].isdigit():
                raise ValueError('%s line %d is not "rule<TAB>item<TAB>value[<TAB>reason]"' % (RECORD, n))
            value, why = out.get((part[0], part[1]), (0, ''))
            out[(part[0], part[1])] = (max(value, int(part[2])), (part[3] if len(part) > 3 else '') or why)
    return out


def save(root, record):
    head = ('# What is over a limit of tools/ratchet.py today: it may shrink, not grow. Written by --update and --accept.\n'
            '# With a reason: accepted. Without: from the start (2026-12-25), to be paid off.\n'
            '# rule\titem\tvalue\treason\n')
    body = ''.join('%s\t%s\t%d%s\n' % (r, i, v, '\t' + why if why else '') for (r, i), (v, why) in sorted(record.items()))
    os.makedirs(os.path.dirname(os.path.join(root, RECORD)), exist_ok=True)
    with open(os.path.join(root, RECORD), 'w', encoding='utf-8', newline='\n') as f:
        f.write(head + body)


def compare(measured, record):
    """(worse, better): lines to print for what got worse, and the record with what got better."""
    worse, better = [], {}
    for rule, items in measured.items():
        for item, value in sorted(items.items()):
            if not over(rule, value):
                continue
            known = record.get((rule, item))
            if known:
                better[(rule, item)] = (min(value, known[0]), known[1])
            if value > (max(known[0] if known else 0, SIZE_LIMIT) + SIZE_SLACK if rule == 'size' else known[0] if known else 0):
                worse.append((rule, item, value, known[0] if known else None))
    return worse, better


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--root', default=ROOT)
    p.add_argument('--staged', action='store_true')
    p.add_argument('--update', action='store_true')
    p.add_argument('--start', action='store_true')
    p.add_argument('--accept', nargs=3, metavar=('RULE', 'ITEM', 'REASON'))
    p.add_argument('--list', action='store_true')
    a = p.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    measured, record = measure(a.root, a.staged), load(a.root)
    if a.list:
        for rule, items in measured.items():
            for item, value in sorted(items.items(), key=lambda x: (-x[1], x[0])):
                print('%s\t%s\t%d' % (rule, item, value))
        return 0
    if a.accept:
        rule, item, why = a.accept
        found = {i: v for i, v in measured.get(rule, {}).items() if i == item or '*' in item and over(rule, v) and fnmatch.fnmatchcase(i, item)}
        if not found or not why.strip():
            print('ratchet: %s has no item "%s" now, or the reason is empty' % (rule, item))
            return 2
        for i, value in sorted(found.items()):
            record[(rule, i)] = (value, ' '.join(why.split()))
            print('ratchet: %s %s accepted at %d' % (rule, i, value))
        save(a.root, record)
        print('Commit %s with your change (git add %s).' % (RECORD, RECORD))
        return 0
    worse, better = compare(measured, record)
    if a.staged:  # only what this commit touches: something that was so before it is the business of the full check
        touched = git(a.root, 'diff', '--cached', '--name-only', '--no-renames')
        worse = [w for w in worse if ('docs/LEVERS.md' if w[0] == 'rejected' else w[1]) in touched]
    if a.start:
        if os.path.isfile(os.path.join(a.root, RECORD)):
            print('ratchet: there is a record already (%d lines); --update or --accept' % len(record))
            return 2
        better.update({(rule, item): (value, '') for rule, item, value, _ in worse})
        save(a.root, better)
        print('ratchet: %d lines recorded' % len(better))
        return 0
    if a.update and better != record:
        save(a.root, better)
        print('ratchet: record tightened (%d lines before, %d now)' % (len(record), len(better)))
    for rule in dict.fromkeys(w[0] for w in worse):
        items = [w for w in worse if w[0] == rule]
        for _, item, value, known in items:
            print('WORSE %-8s %s (%s)' % (rule, item, '%d' % value if known is None else '%d, was %d' % (value, known)))
        way = LAYER_SIZE if rule == 'size' and all(UPSTREAM.match(w[1]) for w in items) else WAY_OUT[rule]
        print('      %s, or allow it:\n      py -3 -I tools/ratchet.py --accept %s "%s" "<reason>"'
              % (way, rule, items[0][1] if len(items) == 1 else '<name, or several with a *>'))
    if not worse:
        gone = len(record) - len(better) + sum(better[k][0] < record[k][0] for k in better)
        note = '; %d could be tightened (--update)' % gone if gone and not a.update else ''
        print('ratchet: nothing got worse (%s)%s' % (', '.join('%s %d' % (r, sum(over(r, v) for v in measured[r].values())) for r in measured), note))
    return 1 if worse else 0


if __name__ == '__main__':
    sys.exit(main())
