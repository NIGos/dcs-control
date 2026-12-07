"""Catalog of DCS's runtime-captured shaders, ranked by measured GPU cost (f7 `shaders` agent, 2026-12-07).

    py -3 -I tools\\shaders\\catalog.py build [--root <repo>] [--src DIR ...] [--gap-run DIR ...] [--census CSV]
                                         [--names CSV ...] [--blackbox DcsQvCull.log] [--out DIR] [--no-asm] [--top N]
    py -3 -I tools\\shaders\\catalog.py show <id-prefix> [--out DIR]

build   reads every *.dxbc under the source folders (default: the capture folders of earlier rounds that exist, plus
        .cache\\shaders\\capture from [Diag] ShaderCatalog), keeps one copy per container id under OUT\\blobs, and
        writes for each: catalog.csv (id, sha256, shex_fnv, stage, sm, bytes, STAT counters, asm counters, constant
        buffers, resources, signatures, sources, name), refl\\<id>.json (constant buffers with variable names and
        offsets, resources, input / output signatures), asm\\<id>.asm (D3DDisassemble of Windows' d3dcompiler_47).
        Then the cost join (costjoin.py): cost_rows.csv (per scene / family / mode / shader share), ranking.csv and
        ranking.md (shaders by measured ms [M], census-only ones scaled by the calibration factor [E]).
show    prints a shader's catalog row, reflection and the head of its disassembly.

OUT defaults to <repo>\\.cache\\shaders\\catalog. ED's bytecode, disassembly and names are ED's: they stay in
.cache (gitignored) and are never committed or shipped; build refuses an OUT that git does not ignore.
"""
import argparse
import csv
import json
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import costjoin  # noqa: E402
import dxbc  # noqa: E402

DEFAULT_SRC = [
    r'.cache\shaders\capture',                                  # [Diag] ShaderCatalog (this round)
    r'artifacts\gpu-review\live\shaders',                       # [Suite] ShaderDump, 2026-11-17 night flights
    r'artifacts\gpu-review\gap\shaders',                        # [GapDev] creation record, 2026-11-18
    r'artifacts\gpu-review\fixes\offline\scan_live',
    r'artifacts\perf-holistic-2026-12-03\chainfast2\cs\cur',    # asub / ChainFast 2 stock CS
    r'artifacts\motion-study\m0b-shaders',
]
DEFAULT_GAP = [r'artifacts\gpu-review\gap\runs\a_f2', r'artifacts\gpu-review\gap\runs\a2_f2',
               r'artifacts\gpu-review\gap\runs\b_towns', r'artifacts\gpu-review\gap\runs\c_f1']
DEFAULT_CENSUS = r'artifacts\gpu-review\live\shaders-by-scene.csv'
DEFAULT_NAMES = [r'artifacts\gpu-review\live\shaders.csv', r'artifacts\gpu-review\fxo-sweep\meta2_index.csv']
MODES = ('precise', 'groups', 'modes', 'ops', 'sum')


def repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        out = subprocess.run(['git', '-C', here, 'rev-parse', '--show-toplevel'], capture_output=True, text=True,
                             check=True).stdout.strip()
        # a worktree under <main>\.claude\worktrees\<x>: data folders (artifacts, .cache) are the main checkout's
        norm = os.path.normpath(out)
        marker = os.sep + os.path.join('.claude', 'worktrees') + os.sep
        if marker in norm:
            return norm.split(marker)[0]
        return norm
    except (OSError, subprocess.CalledProcessError):
        return os.path.normpath(os.path.join(here, '..', '..'))


def ignored_by_git(path):
    """path: an existing folder; true when git ignores files in it."""
    try:
        r = subprocess.run(['git', '-C', path, 'check-ignore', '-q', os.path.join(path, 'probe.dxbc')],
                           capture_output=True)
        return r.returncode == 0
    except OSError:
        return False


def outside_any_repo(path):
    p = os.path.abspath(path)
    while p and not os.path.isdir(p):
        p = os.path.dirname(p)
    r = subprocess.run(['git', '-C', p, 'rev-parse', '--show-toplevel'], capture_output=True, text=True)
    return r.returncode != 0


def iter_blobs(dirs):
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for base, _, files in os.walk(d):
            for f in sorted(files):
                if f.lower().endswith('.dxbc'):
                    yield d, os.path.join(base, f)


def load_names(paths):
    names = {}
    for p in paths:
        if not os.path.isfile(p):
            continue
        for r in costjoin.load_csv(p):
            sid = (r.get('hash') or '').lower()
            if not sid or sid in names:
                continue
            n = r.get('effect') or ' '.join(x for x in (r.get('fx'), r.get('technique'), r.get('defines')) if x)
            if n:
                names[sid] = n[:240]
    return names


def short(items, n=8):
    s = ';'.join(items[:n])
    return s + (';+%d' % (len(items) - n) if len(items) > n else '')


def cmd_build(a):
    root = a.root or repo_root()
    rel = lambda p: p if os.path.isabs(p) else os.path.join(root, p)  # noqa: E731
    out = rel(a.out or r'.cache\shaders\catalog')
    os.makedirs(out, exist_ok=True)
    if not (ignored_by_git(out) or outside_any_repo(out)):
        sys.exit('refused: %s is not ignored by git (ED-derived output stays in .cache)' % out)
    for sub in ('blobs', 'asm', 'refl'):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
    srcs = [rel(s) for s in (a.src or DEFAULT_SRC)]
    names = load_names([rel(p) for p in (a.names or DEFAULT_NAMES)])

    seen = {}
    bad = 0
    for src, path in iter_blobs(srcs):
        try:
            blob = open(path, 'rb').read()
            info = dxbc.parse(blob)
        except (OSError, dxbc.DxbcError):
            bad += 1
            continue
        tag = os.path.relpath(src, root)
        if info['id'] in seen:
            seen[info['id']]['sources'].add(tag)
            continue
        info['sources'] = {tag}
        seen[info['id']] = info
        dst = os.path.join(out, 'blobs', info['id'] + '.dxbc')
        if not os.path.exists(dst):
            shutil.copyfile(path, dst)
        asm_path = os.path.join(out, 'asm', info['id'] + '.asm')
        info['asm'] = {}
        if not a.no_asm:
            if not os.path.exists(asm_path):
                try:
                    text = dxbc.disassemble(blob)
                except dxbc.DxbcError:
                    text = ''
                with open(asm_path, 'w', encoding='utf-8') as f:
                    f.write(text)
            with open(asm_path, encoding='utf-8') as f:
                info['asm'] = dxbc.asm_stats(f.read())
        with open(os.path.join(out, 'refl', info['id'] + '.json'), 'w', encoding='utf-8') as f:
            json.dump({k: info[k] for k in ('id', 'stage', 'sm', 'rdef', 'inputs', 'outputs', 'patch_consts')}, f,
                      indent=1)

    stat_keys = ['instr', 'temps', 'float_ops', 'int_ops', 'dyn_flow', 'tex_normal', 'tex_load', 'tex_bias',
                 'tex_grad', 'tex_cmp']
    asm_keys = ['samples', 'loads', 'discards', 'loops', 'ifs', 'transc']
    with open(os.path.join(out, 'catalog.csv'), 'w', newline='', encoding='utf-8') as f:
        w = csv.writer(f)
        w.writerow(['id', 'stage', 'sm', 'bytes', 'shex_bytes', 'shex_fnv', 'sha256'] + stat_keys + asm_keys +
                   ['cbuffers', 'resources', 'inputs', 'outputs', 'sources', 'name'])
        for sid in sorted(seen):
            i = seen[sid]
            cbs = ['%s(%d,%d vars)' % (c['name'], c['size'], len(c['variables'])) for c in i['rdef']['cbuffers']]
            res = ['%s:%s%d' % (r['name'], r['kind'][0], r['bind']) for r in i['rdef']['resources']]
            ins = ['%s%d' % (e['semantic'], e['index']) for e in i['inputs']]
            outs = ['%s%d' % (e['semantic'], e['index']) for e in i['outputs']]
            w.writerow([sid, i['stage'], i['sm'], i['bytes'], i['shex_bytes'], i['shex_fnv'], i['sha256']] +
                       [i['stat'].get(k, '') for k in stat_keys] + [i['asm'].get(k, '') for k in asm_keys] +
                       [short(cbs), short(res, 12), short(ins, 12), short(outs, 12),
                        ';'.join(sorted(i['sources'])), names.get(sid, '')])

    # cost join
    rows = []
    for run in (a.gap_run or DEFAULT_GAP):
        run = rel(run)
        scene = os.path.basename(run.rstrip('\\/'))
        enum_classes = os.path.join(run, 'enum', 'classes.csv')
        for mode in MODES:
            d = os.path.join(run, mode)
            plan, rep = os.path.join(d, 'plan.txt'), os.path.join(d, 'report.csv')
            if not (os.path.isfile(plan) and os.path.isfile(rep)):
                continue
            cls = os.path.join(d, 'classes.csv')
            cls = cls if os.path.isfile(cls) else enum_classes
            if not os.path.isfile(cls):
                continue
            rows += costjoin.attribute(costjoin.read_plan(open(plan, encoding='utf-8').read()),
                                       costjoin.read_report(costjoin.load_csv(rep)),
                                       costjoin.read_classes(costjoin.load_csv(cls)), scene + '/' + mode)
    if rows:
        with open(os.path.join(out, 'cost_rows.csv'), 'w', newline='', encoding='utf-8') as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)
    measured = costjoin.summarize(rows)
    census_path = rel(a.census or DEFAULT_CENSUS)
    census_rows = costjoin.load_csv(census_path) if os.path.isfile(census_path) else []
    census = costjoin.read_census(census_rows)
    early = {}  # census est ms of bound shaders without bytes (created before the hook), per scene
    for r in census_rows:
        if not costjoin.HEX32.match((r.get('hash') or '').lower()):
            sc = r.get('scene', '')
            early[sc] = early.get(sc, 0.0) + float(r.get('est_gpu_ms_per_frame') or 0)
    factor, nboth = costjoin.calibrate(measured, census)
    ranked = costjoin.rank(measured, census, factor, names)
    for r in ranked:
        r['have_bytes'] = 'yes' if r['id'] in seen else 'no'
        i = seen.get(r['id'])
        r['instr'] = i['stat'].get('instr', '') if i else ''
        r['samples'] = i['asm'].get('samples', '') if i else ''
        r['discards'] = i['asm'].get('discards', '') if i else ''
    if ranked:
        with open(os.path.join(out, 'ranking.csv'), 'w', newline='', encoding='utf-8') as f:
            w = csv.DictWriter(f, fieldnames=list(ranked[0].keys()))
            w.writeheader()
            w.writerows(ranked)
    bb = {}
    if a.blackbox and os.path.isfile(a.blackbox):
        bb = costjoin.read_blackbox(open(a.blackbox, encoding='utf-8', errors='replace').read().splitlines())
    unk = costjoin.unidentified_share(rows)

    by_stage = {}
    for i in seen.values():
        by_stage[i['stage']] = by_stage.get(i['stage'], 0) + 1
    with open(os.path.join(out, 'ranking.md'), 'w', encoding='utf-8') as f:
        f.write('# Shader catalog (local, ED-derived: never commit)\n\n')
        f.write('Unique containers: %d (%s); unreadable files: %d\n\n' % (
            len(seen), ', '.join('%s %d' % kv for kv in sorted(by_stage.items())), bad))
        f.write('Cost rows: %d from %d gap scene/modes; census shaders: %d; calibration census->measured: %s over %d '
                'shaders\n\n' % (len(rows), len({r['scene'] for r in rows}), len(census),
                                  '%.3f' % factor if factor else 'n/a', nboth))
        if unk:
            f.write('Measured PS-side cull ms with no captured bytes (created before the hook): %s\n\n' % ', '.join(
                '%s %.0f%%' % (s, 100 * v) for s, v in sorted(unk.items())))
        if early:
            f.write('Census est ms of bound shaders with no bytes (ptr:/null ids), per scene: %s\n\n' % ', '.join(
                '%s %.2f' % kv for kv in sorted(early.items())))
        if bb:
            f.write('Black box GPU ms per frame: %s\n\n' % ', '.join('%s %.3f' % kv for kv in sorted(bb.items())))
        f.write('| # | id | stage | ms | tag | basis | PS ceiling (nops) ms | instr | samples | discards | bytes | families / '
                'passes | name |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|\n')
        for n, r in enumerate(ranked[:a.top], 1):
            f.write('| %d | %s | %s | %.3f | %s | %s | %s | %s | %s | %s | %s | %s | %s |\n' % (
                n, r['id'][:8], r['stage'], r['ms'], r['tag'], r['basis'], r['nops_ms'], r['instr'], r['samples'], r['discards'],
                r['have_bytes'], r['families'] or r['passes'], (r['name'] or '')[:90]))
    print('catalog: %d shaders (%s), %d cost rows, %d ranked, calibration %s (n=%d) -> %s' % (
        len(seen), ', '.join('%s %d' % kv for kv in sorted(by_stage.items())), len(rows), len(ranked),
        '%.3f' % factor if factor else 'n/a', nboth, out))


def cmd_show(a):
    root = a.root or repo_root()
    out = a.out or os.path.join(root, r'.cache\shaders\catalog')
    cat = costjoin.load_csv(os.path.join(out, 'catalog.csv'))
    hits = [r for r in cat if r['id'].startswith(a.id.lower())]
    if not hits:
        sys.exit('no shader %s' % a.id)
    for r in hits[:3]:
        print(json.dumps(r, indent=1))
        refl = os.path.join(out, 'refl', r['id'] + '.json')
        if os.path.isfile(refl):
            print(open(refl, encoding='utf-8').read()[:4000])
        asm = os.path.join(out, 'asm', r['id'] + '.asm')
        if os.path.isfile(asm):
            print('\n'.join(open(asm, encoding='utf-8').read().splitlines()[:a.lines]))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('--root')
    b.add_argument('--src', action='append')
    b.add_argument('--gap-run', action='append')
    b.add_argument('--census')
    b.add_argument('--names', action='append')
    b.add_argument('--blackbox')
    b.add_argument('--out')
    b.add_argument('--no-asm', action='store_true')
    b.add_argument('--top', type=int, default=40)
    s = sub.add_parser('show')
    s.add_argument('id')
    s.add_argument('--root')
    s.add_argument('--out')
    s.add_argument('--lines', type=int, default=60)
    a = p.parse_args(argv)
    (cmd_build if a.cmd == 'build' else cmd_show)(a)


if __name__ == '__main__':
    main()
