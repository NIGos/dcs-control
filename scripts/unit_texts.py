"""What the compiler reads for the units of a CMake/Ninja build, and whether two such readings are the same.
check-same-code.ps1 runs it, inside scripts/msvc.cmd (it needs cl and ninja).

  unit_texts.py read <build folder> <source tree> <keep> <jobs> <all|linked> <target> ...
      writes <keep>/texts/<target> <source>.txt: each unit after the preprocessor, by its own command line, without the blank
      lines outside raw strings; for a unit with DCSQV_DEV_RESEARCH=0 behind the targets also a research one. "linked": the
      units behind the targets; "all": every unit of the build. <keep>/reads.txt: the files of the tree they read.
      <keep>/build.txt: the commands behind the targets (and every compile command with "all"), and the SHA-256 of what else
      goes in (a resource, what it embeds).
  unit_texts.py compare <keep> <keep>
      names what differs; exit code 0: nothing.

The texts are tens of megabytes: they are read line by line, never held whole.
"""
import concurrent.futures
import hashlib
import itertools
import json
import os
import re
import shutil
import subprocess
import sys

# A raw string's start, or a whole plain string or character that could hide one. (1'000 is a number.)
TOKEN = re.compile(rb"""(?<!\w)(?:u8|[uUL])?R"([^()\\\s"]{0,16})\(|"(?:[^"\\]|\\.)*"|(?<!\w)(?:u8|[uUL])?'(?:[^'\\]|\\.)*'""")


def without_blank_lines(lines):
    """Drops the blank lines, but not those inside a raw string: there they are part of the program."""
    end = None  # inside a raw string: what closes it
    for line in lines:
        if end is None and not line.strip():
            continue
        yield line
        if end is None and b'R"' not in line:
            continue
        at = 0
        while True:
            if end is not None:
                close = line.find(end, at)
                if close < 0:
                    break
                at, end = close + len(end), None
            token = TOKEN.search(line, at)
            if not token:
                break
            at = token.end()
            if token.group(1) is not None:
                end = b')' + token.group(1) + b'"'


def below(path, folder):
    """The path below the folder, with / and in lower case (cl lists its includes so); '' for one elsewhere."""
    p, f = (os.path.abspath(x).replace('\\', '/').lower() for x in (path, folder))
    return p[len(f) + 1:] if p.startswith(f + '/') else ''


def ninja(build, *arguments):
    said = subprocess.run(['ninja', '-C', build, '-t', *arguments], capture_output=True, text=True, encoding='utf-8', errors='replace')
    if said.returncode:
        raise SystemExit(f'ninja -t {arguments[0]} failed: {said.stderr or said.stdout}')
    return [line for line in said.stdout.splitlines() if not line.startswith('ninja: ')]


def preprocess(build, texts, name, command):
    """One unit's text; returns the files it read."""
    compiler, options = re.match(r'("[^"]+"|\S+)\s+(.*)', command, re.S).groups()
    # Without its outputs; a precompiled header is read as what it is, a header: /FI still names it.
    options = re.sub(r'\s[-/](?:F[odp]|Y[cu])(?:"[^"]*"|\S*)', '', ' ' + options)
    options = re.sub(r'\s[-/]c(?=\s)', '', options)
    text = os.path.join(texts, name + '.txt')
    raw, answers, includes = text + '.i', text + '.rsp', text + '.json'
    with open(answers, 'w', encoding='utf-8-sig') as f:
        f.write(f'{options} /P /EP "/Fi{raw}" /sourceDependencies "{includes}"')
    said = subprocess.run([compiler.strip('"'), '@' + answers], cwd=build, capture_output=True, text=True, errors='replace')
    if said.returncode or not os.path.exists(raw):
        raise SystemExit(f'The preprocessor failed on {name}:\n{(said.stdout + said.stderr)[-2000:]}')
    with open(raw, 'rb') as f, open(text, 'wb') as out:
        out.writelines(without_blank_lines(f))
    with open(includes, encoding='utf-8') as f:
        data = json.load(f)['Data']
    for p in (raw, answers, includes):
        os.remove(p)
    return [data['Source'], *data['Includes']]


def read(build, tree, keep, jobs, which, targets):
    texts = os.path.join(keep, 'texts')
    shutil.rmtree(texts, ignore_errors=True)
    os.makedirs(texts)
    with open(os.path.join(build, 'compile_commands.json'), encoding='utf-8') as f:
        commands = [c for c in json.load(f) if not c['file'].lower().endswith('.rc')]
    linked = ninja(build, 'commands', *targets)
    if any(re.search(r'@\S+\.rsp', line) for line in linked):
        raise SystemExit('A command stands in a response file, which this script does not read.')
    inputs = [os.path.join(build, line.strip('"')) for line in ninja(build, 'inputs', *targets)]
    objects = {below(p, build) for p in inputs if p.endswith('.obj')}
    units = {}
    for c in commands:
        behind = below(c['output'], build) in objects
        if not behind and which != 'all':
            continue
        name = f"{re.search(r'CMakeFiles/([^/]+)[.]dir/', c['output'])[1]} {os.path.basename(c['file'])}"
        for name, command in ((name, c['command']), (name + ' (research)', c['command'].replace('DCSQV_DEV_RESEARCH=0', 'DCSQV_DEV_RESEARCH=1'))):
            if name.endswith(')') and (not behind or command == c['command']):
                continue
            if name in units:
                raise SystemExit(f'Two units have the name {name}.')
            units[name] = command
    with concurrent.futures.ThreadPoolExecutor(int(jobs)) as pool:
        files = set(itertools.chain.from_iterable(pool.map(lambda u: preprocess(build, texts, *u), units.items())))
    with open(os.path.join(keep, 'reads.txt'), 'w', encoding='utf-8') as f:
        f.writelines(p + '\n' for p in sorted({below(p, tree) for p in files} - {''}))
    sources = {os.path.abspath(c['file']).lower() for c in commands}
    with open(os.path.join(keep, 'build.txt'), 'w', encoding='utf-8') as f:
        f.writelines(line + '\n' for line in linked + ([c['command'] for c in commands] if which == 'all' else []))
        for p in inputs:
            if os.path.abspath(p).lower() not in sources and os.path.isfile(p):
                with open(p, 'rb') as g:
                    f.write(f'{os.path.abspath(p)}  {hashlib.file_digest(g, "sha256").hexdigest()}\n')
    print(f'{len(units)} units read')


def compare(before, after):
    different = 0
    was, now = (set(os.listdir(os.path.join(k, 'texts'))) for k in (before, after))
    for name in sorted(was ^ now):
        different += 1
        print(f'OTHER UNITS  {name[:-4]} {"is gone" if name in was else "is new"}')
    for name in sorted(was & now):
        count = 0
        with open(os.path.join(before, 'texts', name), 'rb') as a, open(os.path.join(after, 'texts', name), 'rb') as b:
            for x, y in itertools.zip_longest(a, b):
                count += 1
                if x != y:
                    different += 1
                    print(f'OTHER TEXT   {name[:-4]}, first in line {count}:')
                    for word, line in (('was', x), ('is ', y)):
                        print(f'  {word}: ' + ('(the end)' if line is None else line.decode('utf-8', 'replace').rstrip()[:300]))
                    break
            else:
                print(f'same text    {name[:-4]}  ({count} lines)')
    a, b = (open(os.path.join(k, 'build.txt'), encoding='utf-8').read().splitlines() for k in (before, after))
    was, now = set(a), set(b)
    gone, new = [x for x in a if x not in now], [x for x in b if x not in was]
    if len(gone) == len(new):  # the same steps: only the words that differ
        for x, y in zip(gone, new):
            x, y = (re.findall(r'(?:"[^"]*"|[^\s"])+', line) for line in (x, y))
            made = next((w for w in y if re.match(r'/(?:Fo|out:)', w)), y[0])
            print(f'OTHER BUILD  {made}\n  was: {" ".join(w for w in x if w not in y)}\n  is : {" ".join(w for w in y if w not in x)}')
    else:
        for word, line in [('is gone', x) for x in gone] + [('is new', x) for x in new]:
            print(f'OTHER BUILD  {word}: {line}')
    if not gone and not new and a != b:
        gone = ['order']
        print('OTHER BUILD  the same commands in another order')
    if not gone and not new:
        print('same build   the commands behind the DLLs, the files they embed')
    return 1 if different or gone or new else 0


def main(argv):
    if len(argv) >= 8 and argv[1] == 'read' and argv[6] in ('all', 'linked'):
        read(*argv[2:7], argv[7:])
    elif len(argv) == 4 and argv[1] == 'compare':
        return compare(*argv[2:])
    else:
        raise SystemExit(__doc__)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
