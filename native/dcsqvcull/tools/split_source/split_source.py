"""Splits a big source file of the engine module into parts, included in the same order: a move, nothing else.

  py -3 -I -X utf8 split_source.py apply <list.json> <src folder> <file.h ...>   writes <file>/<part>.inc and the index file.h
  py -3 -I -X utf8 split_source.py check <the file before> <index file>          the index with its parts put in is the file before
  py -3 -I -X utf8 split_source.py lists <cuts.py> <src folder>                  cuts.py's line numbers -> both lists beside it

anchors.json: the cuts of ten files as they were on 2026-12-25 (commit 58dc5e5c) and before; anchors-after-removal.json: the
same after that round took the rejected experiments out. A cut is the text of the lines there, not their number, so a list
also works on an older or newer version of the file: this is how an old branch is brought over a split (docs/DEVELOPING.md,
"Old branches and split files"). A cut whose text is gone or there twice stops the file, named; nothing is written for it.
A part starts at the comment block above its first item. check-same-code.ps1 then proves that the compiler reads the same text.
"""
import json
import os
import re
import sys


def load(path):
    """The lines, and the file's line end."""
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    return text.replace('\r\n', '\n').split('\n'), '\r\n' if '\r\n' in text else '\n'


def store(path, lines, end):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(end.join(lines))


def top(lines, n):
    """The first line (0-based) of the comment block / template line above item line n (1-based)."""
    i = n - 1
    while i > 0 and re.match(r'(//|template\b)', lines[i - 1]):
        i -= 1
    return i


def anchor(lines, i):
    """The least run of lines from i that occurs once in the file."""
    for k in range(1, 12):
        want = lines[i:i + k]
        if sum(lines[j:j + k] == want for j in range(len(lines))) == 1:
            return want
    raise SystemExit(f'no unique anchor at line {i + 1}')


def find(lines, want, what, planfile):
    k = len(want)
    hits = [j for j in range(len(lines)) if lines[j:j + k] == want]
    if len(hits) != 1:
        there = 'is not there' if not hits else f'is there {len(hits)} times (lines {", ".join(str(h + 1) for h in hits)})'
        raise SystemExit(f'STOPPED, nothing written: the {what} {there}:\n' + '\n'.join(f'    {line}' for line in want) +
                         f'\nA change edited these lines. Put their new text into {planfile} ("start" of the part, and "end" of the part\n'
                         'before it where the two are the same). A part that is gone whole: delete its entry, and give the part before\n'
                         'it the "start" of the next one as its "end".')
    return hits[0]


def lists(cuts, src):
    env = {}
    with open(cuts, encoding='utf-8') as f:
        exec(f.read(), env)
    for table, out in (('CUTS', 'anchors.json'), ('AFTER_REMOVAL', 'anchors-after-removal.json')):
        plan = {}
        for name, parts in env[table].items():
            lines, _ = load(os.path.join(src, name))
            plan[name] = []
            for n, part in enumerate(parts):
                line, stem, purpose = part[:3]
                if isinstance(line, list):  # text the base does not have
                    plan[name].append(dict(part=stem, purpose=purpose, start=line, end=anchor(lines, part[3] - 1)))
                    continue
                a = top(lines, line)
                b = part[3] - 1 if len(part) > 3 else top(lines, parts[n + 1][0])
                if b <= a:
                    raise SystemExit(f'{name} {stem}: empty')
                plan[name].append(dict(part=stem, purpose=purpose, start=anchor(lines, a), end=anchor(lines, b), was=[a + 1, b]))
        with open(os.path.join(os.path.dirname(os.path.abspath(cuts)), out), 'w', encoding='utf-8', newline='\n') as f:
            json.dump(plan, f, indent=1, ensure_ascii=False)
            f.write('\n')
        print(f'{out}: {len(plan)} files, {sum(map(len, plan.values()))} parts')


def apply(planfile, src, names):
    with open(planfile, encoding='utf-8') as f:
        plan = json.load(f)
    if not names or set(names) - set(plan):
        raise SystemExit(f'Name the files to split: {" ".join(plan)}')
    for name in names:
        path = os.path.join(src, name)
        lines, line_end = load(path)
        stem = os.path.splitext(name)[0]
        if parts_of(lines, stem):
            raise SystemExit(f'STOPPED: {name} is split already')
        out, at, files = [], 0, []
        for p in plan[name]:
            a = find(lines, p['start'], f"start of part '{p['part']}' of {name}", planfile)
            b = find(lines, p['end'], f"end of part '{p['part']}' of {name}", planfile)
            if a < at or b <= a:
                raise SystemExit(f"STOPPED, nothing written: part '{p['part']}' of {name} is not where the list has it (lines {a + 1}-{b})")
            out += lines[at:a]
            body = lines[a:b]
            while body and not body[-1].strip():
                body.pop()
            files.append((os.path.join(src, stem, p['part'] + '.inc'),
                          [f"// {p['purpose']}", f'// Part of {name}, included there in its place (inside its namespace); not a header of its own.', ''] + body + ['']))
            out.append(f'#include "{stem}/{p["part"]}.inc"  // {p["purpose"]}')
            at = b
        out += lines[at:]
        for target, text in files + [(path, out)]:  # only now: a missing anchor leaves the file as it was
            store(target, text, line_end)
        compare(lines, path)
        print(f'{name}: {len(lines) - 1} -> {len(out) - 1} lines and {len(files)} parts, the same lines in the same order')


def parts_of(lines, stem):
    return [m.group(1) for m in (re.match(r'#include "(' + re.escape(stem) + r'/\w+\.inc)"', line) for line in lines) if m]


def blanks(lines, at):
    n = at
    while n < len(lines) and not lines[n].strip():
        n += 1
    return n - at


def compare(before, index):
    """Every line of the file before is in the index or its part, in order; only blank lines at a part's end may be missing."""
    stem, now, where, ends = os.path.splitext(os.path.basename(index))[0], [], [], set()
    for number, line in enumerate(load(index)[0], 1):
        part = parts_of([line], stem)
        text = load(os.path.join(os.path.dirname(index), part[0]))[0][3:-1] if part else [line]
        now += text
        where += [f'{part[0]} line {k + 4}' if part else f'{os.path.basename(index)} line {number}' for k in range(len(text))]
        if part:
            ends.add(len(now))
    at = 0
    for k, line in enumerate(now + ['']):
        if k in ends:
            at += max(blanks(before, at) - blanks(now, k), 0)
        if k == len(now):
            break
        if at >= len(before) or before[at] != line:
            raise SystemExit(f'DIFFERENT: {where[k]} is\n    {line}\nwhere the file before has, at line {at + 1},\n'
                             f'    {before[at] if at < len(before) else "(its end)"}')
        at += 1
    if at != len(before):
        raise SystemExit(f'DIFFERENT: line {at + 1} of the file before is missing:\n    {before[at]}')


def main(argv):
    if len(argv) >= 5 and argv[1] == 'apply':
        apply(argv[2], argv[3], argv[4:])
    elif len(argv) == 4 and argv[1] == 'check':
        compare(load(argv[2])[0], argv[3])
        print('the same lines in the same order')
    elif len(argv) == 4 and argv[1] == 'lists':
        lists(argv[2], argv[3])
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main(sys.argv)
