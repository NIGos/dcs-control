"""GPU cost per shader from the measurements we already have (pure: csv/text in, dicts out; unit-tested).

Sources (all read only):
  gap runs     artifacts\\gpu-review\\gap\\runs\\<scene>\\<mode>\\{plan.txt, report.csv} + the run's classes.csv
               ([GapDev] class ablation, gap_ablate.h / gap_run.h): a step culls (`cull`), drops the pixel shader
               (`nops`) or keeps a position-only vertex shader (`vsonly`) for a set of draw classes; report.csv has
               the step's ON-minus-OFF ms (d_all_passes_ms, se_all) and per pass kind (d_kind_ms). classes.csv maps a
               class to its VS / PS DXBC id and its indices per frame. This is MEASURED cost [M].
  census       artifacts\\gpu-review\\live\\shaders-by-scene.csv ([Suite] ShaderCensus): per-shader timestamps in
               frames slowed 5-8x, scaled to the normal frame. Ranking only [E]; it overstated buildings ~10x
               (memory gpu-review-2026-11-17), so it is calibrated against the gap figures where both exist.
  black box    "blackbox:" lines of DcsQvCull.log ([Diag] BlackBox, diag_kit.h FormatLine): GPU ms per bucket per
               frame. Gives today's G-buffer / cascades totals to compare with the scenes the ablations ran in.

Attribution: a step's ms is split over its classes by indices per frame (G-buffer and cascades are geometry-bound:
SUMMARY.md, three quarters of the G-buffer is triangle throughput), then summed per shader id. `nops` ms of a family
is the ceiling of any pixel-shader rewrite there; `cull - nops` is roughly what the vertex / geometry side costs.
"""
import csv
import re
from collections import defaultdict

STEP_RX = re.compile(r'^step\s+(\S+)\s+(.*)$')
MODE_SUFFIX = ('~cull', '~nops', '~vsonly')


def read_plan(text):
    """{step: [(class_id, mode)]} for class steps only (k: kind steps have no class list)."""
    steps = {}
    for line in text.splitlines():
        m = STEP_RX.match(line.strip())
        if not m:
            continue
        name, spec = m.group(1), m.group(2)
        items = []
        for part in spec.split('+'):
            f = part.strip().split(':')
            if len(f) >= 2 and f[0] == 'c' and f[1].isdigit():
                items.append((int(f[1]), f[2] if len(f) > 2 else 'cull'))
        if items:
            steps[name] = items
    return steps


def read_report(rows):
    """{step: {'all': ms, 'se': se, 'kinds': {kind_name: ms}}} from report.csv rows (csv.DictReader)."""
    out = {}
    for r in rows:
        s = out.setdefault(r['step'], {'all': float(r['d_all_passes_ms']),
                                       'se': float(r.get('se_all') or r.get('se') or 0), 'kinds': {}})
        s['kinds'][r['kind_name']] = float(r['d_kind_ms'])
    return out


def read_classes(rows):
    """{class_id: {'vs': id, 'ps': id, 'indices': n, 'draws': n, 'kind': name}}."""
    out = {}
    for r in rows:
        try:
            cid = int(r['id'])
        except (KeyError, ValueError):
            continue
        out[cid] = {'vs': (r.get('vs_id') or '').lower(), 'ps': (r.get('ps_id') or '').lower(),
                    'indices': float(r.get('indices_per_frame') or 0), 'draws': float(r.get('draws_per_frame') or 0),
                    'kind': r.get('kind_name', '')}
    return out


def family_of(step):
    for suf in MODE_SUFFIX:
        if step.endswith(suf):
            return step[:-len(suf)], suf[1:]
    return step, None


def attribute(plan, report, classes, scene):
    """Rows: one per (scene, family, mode, shader id, stage) with the ms share of that shader.
    A plain family step (no ~mode) counts as `cull`; when the run also has `<family>~cull` that one wins."""
    rows = []
    fams = defaultdict(dict)
    for step, items in plan.items():
        if step not in report:
            continue
        fam, mode = family_of(step)
        modes = {m for _, m in items}
        mode = mode or (modes.pop() if len(modes) == 1 else 'mixed')
        if mode in fams[fam] and family_of(step)[1] is None:
            continue  # the explicit ~mode step was already taken
        fams[fam][mode] = (step, items)
    for fam, by_mode in fams.items():
        for mode, (step, items) in by_mode.items():
            rep = report[step]
            ids = [c for c, _ in items if c in classes]
            total = sum(classes[c]['indices'] for c in ids)
            draws = sum(classes[c]['draws'] for c in ids)
            per_shader = defaultdict(float)
            for c in ids:
                cl = classes[c]
                w = cl['indices'] / total if total > 0 else (cl['draws'] / draws if draws > 0 else 1.0 / len(ids))
                for stage in ('vs', 'ps'):
                    per_shader[(cl[stage] or 'unidentified', stage)] += w
            for (sid, stage), w in per_shader.items():
                rows.append({'scene': scene, 'family': fam, 'mode': mode, 'step': step, 'id': sid, 'stage': stage,
                             'share': round(w, 4), 'ms': round(-rep['all'] * w, 4),
                             'step_ms': round(-rep['all'], 4), 'step_se': round(rep['se'], 4)})
    return rows


HEX32 = re.compile(r'^[0-9a-f]{32}$')


def is_group(family):
    """Steps over many families at once (S_big6, S_rest1, WATER): their index split favours cheap triangles, so
    they count for a shader only when no family step of its own measured it."""
    return family.startswith('S_') or family.isupper()


def summarize(rows):
    """Per shader id (real DXBC ids only): max over scenes of cull ms, nops ms (PS ceiling), vsonly ms, taken from
    family steps when the shader has any, else from group steps; families and scenes seen."""
    by = {}
    for r in rows:
        if not HEX32.match(r['id']):
            continue
        s = by.setdefault(r['id'], {'id': r['id'], 'stage': r['stage'], 'families': set(), 'scenes': set(),
                                    'fam': {}, 'grp': {}})
        s['families'].add(r['family'])
        s['scenes'].add(r['scene'])
        if r['mode'] in ('cull', 'nops', 'vsonly'):
            d = s['grp' if is_group(r['family']) else 'fam']
            d[r['mode']] = max(d.get(r['mode'], 0.0), r['ms'])
    for s in by.values():
        src = s['fam'] if s['fam'].get('cull') else s['grp']
        s['basis'] = 'family' if src is s['fam'] else 'group'
        s['cull_ms'] = src.get('cull', 0.0)
        s['nops_ms'] = src.get('nops')  # None: no nops step measured this shader's family
        s['vsonly_ms'] = src.get('vsonly', 0.0)
    return by


def unidentified_share(rows):
    """Fraction of the measured cull ms per scene whose classes have no captured bytes (shader created early)."""
    tot, unk = defaultdict(float), defaultdict(float)
    for r in rows:
        if r['mode'] != 'cull' or r['stage'] != 'ps':  # one stage, so every class counts once
            continue
        tot[r['scene']] += r['ms']
        if r['id'] == 'unidentified':
            unk[r['scene']] += r['ms']
    return {s: (unk[s] / tot[s] if tot[s] else 0.0) for s in tot}


def read_census(rows):
    """{id: {'stage', 'est_ms' (max over scenes), 'passes', 'effect', 'scenes'}} from shaders-by-scene.csv rows."""
    out = {}
    for r in rows:
        sid = (r.get('hash') or '').lower()
        if not HEX32.match(sid):  # 'ptr:...' = bound but created before the hook (no bytes); 'null'
            continue
        try:
            ms = float(r.get('est_gpu_ms_per_frame') or 0)
        except ValueError:
            ms = 0.0
        s = out.setdefault(sid, {'stage': (r.get('stage') or '').lower(), 'est_ms': 0.0, 'passes': set(),
                                 'effect': r.get('effect', ''), 'scenes': set()})
        s['est_ms'] = max(s['est_ms'], ms)
        s['passes'].update(p for p in (r.get('passes') or '').split(';') if p)
        s['scenes'].add(r.get('scene', ''))
    return out


def calibrate(measured, census):
    """Census-to-measured factor over shaders that have both (sum of cull ms / sum of census est ms)."""
    m = c = 0.0
    n = 0
    for sid, s in measured.items():
        if sid in census and census[sid]['est_ms'] > 0 and s['cull_ms'] > 0:
            m += s['cull_ms']
            c += census[sid]['est_ms']
            n += 1
    return (m / c if c > 0 else None), n


KV = re.compile(r'([A-Za-z_][\w\-]*)=([-\d.]+)')


def read_blackbox(lines):
    """Frame-weighted GPU ms per bucket over every "blackbox:" line; {} when none."""
    acc, frames = defaultdict(float), 0
    for ln in lines:
        i = ln.find('blackbox: sec=')
        if i < 0:
            continue
        parts = ln[i:].split('|')
        head = dict(KV.findall(parts[0]))
        gpu = next((p for p in parts if p.strip().startswith('gpu ')), None)
        if gpu is None:
            continue
        g = dict(KV.findall(gpu))
        n = int(float(g.get('n', 0)))
        if n <= 0:
            continue
        f = int(float(head.get('frames', 0))) or 1
        for k, v in g.items():
            if k != 'n':
                acc[k] += float(v) * f
        frames += f
    return {k: v / frames for k, v in acc.items()} if frames else {}


def rank(measured, census, factor, names, top=None):
    """Ranked rows: measured cull ms where the gap runs saw the shader, else census est x factor (tag E)."""
    ids = set(measured) | set(census)
    out = []
    for sid in ids:
        m = measured.get(sid)
        c = census.get(sid)
        if m and m['cull_ms'] > 0:
            ms, tag = m['cull_ms'], 'M'
        elif c and factor:
            ms, tag = c['est_ms'] * factor, 'E'
        else:
            continue
        out.append({'id': sid, 'stage': (m or c)['stage'], 'ms': round(ms, 4), 'tag': tag,
                    'nops_ms': round(m['nops_ms'], 4) if m and m['nops_ms'] is not None else '', 'basis': m['basis'] if m else 'census',
                    'families': ';'.join(sorted(m['families'])) if m else '',
                    'passes': ';'.join(sorted(c['passes'])) if c else '',
                    'census_est_ms': round(c['est_ms'], 4) if c else '',
                    'name': names.get(sid, (c or {}).get('effect', ''))})
    out.sort(key=lambda r: -r['ms'])
    return out[:top] if top else out


def load_csv(path):
    with open(path, newline='', encoding='utf-8', errors='replace') as f:
        return list(csv.DictReader(f))
