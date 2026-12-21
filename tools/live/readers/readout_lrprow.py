"""readout_lrprow.py (lrp stream S7, 2026-12-10): the LEFT / RIGHT periphery row capture of gen-lrprow.ps1.

Reads every DcsQvCull.log under --run (the rig's round, or any folder; recursive), takes the research capture's
"pep C5 lr rows:" lines (native/dcsqvcull/src/per_eye_live.h, [Suite] PerEyeC5; one line per buffer per suite run):

  pep C5 lr rows: b7, first 2416 B, 120 left/right pairs (0 of different sizes): per-view rows 8:f 9:f ... (row:component mask)
  pep C5 lr rows: b10, first 512 B, 0 left/right pairs (0 of different sizes): per-view rows not captured (...)

and checks the union of the rows that differed against the pixel-shader clone's lists (native/dcsqvcull/src/lrp_ps.h):
  b7  -> lrps::kPvRowsLrPs (S3's lower bound lrp::kPvRowsLrMin + gPrevFrameTransform 32-35)
  b11 -> pep::kTcViewRowsLr
  b10 -> no list yet (lrp_ps.h refuses every PS that declares b10): the C++ initializer to add is printed.
A captured row:component outside a list = the list MUST grow (until then BuildPsB13's pair check refuses every frame in
which it differs: no wrong picture, no pairing either). Listed rows that never differed are kept (a row seen equal in
one scene is not proven shared). Verdict CAPTURED when b7 and b11 have left/right pairs in at least one run, else
NOT CAPTURED (with the reason the log gives).

  py -3 -I readout_lrprow.py --run <folder> [--out <folder>]   -> readout-lrprow.md + lrprow.json in --out (default --run)
Exit 0 CAPTURED (lists cover the capture or not: see the md), 1 NOT CAPTURED, 2 no log.
"""
import argparse
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

LINE_RX = re.compile(r'pep C5 lr rows: b(\d+), first (\d+) B, (\d+) left/right pairs \((\d+) of different sizes\): per-view rows(.*)$')
ROW_RX = re.compile(r'\b(\d+):([0-9a-f])\b')

# lrp_ps.h kPvRowsLrPs: rows 8-39 (all four components), 92-95, 98 (.xyz), 109-112.
PV_LIST = {r: 0xf for r in list(range(8, 40)) + [92, 93, 94, 95, 109, 110, 111, 112]}
PV_LIST[98] = 0x7
# per_eye_pass.h kTcViewRowsLr.
TC_LIST = {0: 0xf, 1: 0xf, 2: 0xf, 4: 0xf, 5: 0xf, 6: 0xf, 8: 0xf, 9: 0xf, 10: 0xf, 12: 0xf, 13: 0xf, 14: 0xf, 16: 0x4, 17: 0x4,
           18: 0xc, 20: 0xf, 21: 0xf, 22: 0xf, 23: 0xf, 24: 0x8, 25: 0x8, 27: 0xc, 28: 0xf, 29: 0xf, 30: 0xf, 31: 0xf, 32: 0xf,
           33: 0xf, 34: 0xe, 36: 0x8, 37: 0xf, 38: 0xf, 39: 0xf, 40: 0xf, 41: 0xf, 42: 0xf, 44: 0xc, 50: 0x8, 65: 0x8, 69: 0x8,
           70: 0x8, 121: 0x4, 125: 0x1, 126: 0x4, 127: 0x1, 129: 0xc, 130: 0xe, 131: 0x8}
LISTS = {7: ('lrps::kPvRowsLrPs', PV_LIST), 11: ('pep::kTcViewRowsLr', TC_LIST), 10: ('(none: b10 refused)', None)}
# cPerView row names (reflection of the model effects, rows of 16 B) for the report.
PV_NAMES = [(0, 4, 'gLocal'), (4, 4, 'gLocalInv'), (8, 4, 'gView'), (12, 4, 'gViewInv'), (16, 4, 'gProj'), (20, 4, 'gProjInv'),
            (24, 4, 'gViewProj'), (28, 4, 'gViewProjInv'), (32, 4, 'gPrevFrameTransform'), (36, 4, 'gPrevFrameViewProj'),
            (40, 4, 'gCloudShadowsProj'), (44, 4, 'gTerrainShadowMatrix'), (48, 4, 'gTerrainMaskMatrix'),
            (52, 40, 'gSecondaryShadowmapMatrix'), (92, 4, 'gClipCockpit'), (96, 1, 'gSunDirV / gModelClipLevel'),
            (97, 1, 'gOrigin / gCameraHeightAbs'), (98, 1, 'gCameraPos / gFogCameraHeightNorm'), (99, 1, 'gMoonDirV'),
            (100, 1, 'gNearFarFovZoom'), (101, 1, 'gSurfaceNormal'), (102, 1, 'gEarthCenter'), (106, 1, 'gTargetDims'),
            (109, 4, 'gLightTilesMatrix'), (113, 1, 'gLightTilesDims'), (114, 1, 'ShadowDistance'), (116, 16, 'ShadowMatrix'),
            (132, 16, 'ShadowMatrixInv'), (150, 1, 'ShadowCascadeFadeDepth')]


def pv_name(row):
    for base, n, name in PV_NAMES:
        if base <= row < base + n:
            return name if n == 1 else '%s[%d]' % (name, row - base)
    return '?'


def parse_lines(lines):
    """{slot: {'runs': n, 'pairs': n, 'bytes': max, 'sizeMismatch': n, 'rows': {row: mask}, 'notCaptured': n}}"""
    out = {}
    for ln in lines:
        m = LINE_RX.search(ln)
        if not m:
            continue
        slot, nbytes, pairs, mism, rest = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), m.group(5)
        b = out.setdefault(slot, {'runs': 0, 'pairs': 0, 'bytes': 0, 'sizeMismatch': 0, 'rows': {}, 'notCaptured': 0})
        b['runs'] += 1
        b['pairs'] += pairs
        b['bytes'] = max(b['bytes'], nbytes)
        b['sizeMismatch'] += mism
        if 'not captured' in rest or pairs == 0:
            b['notCaptured'] += 1
            continue
        for r, mk in ROW_RX.findall(rest.split('(row:')[0]):
            b['rows'][int(r)] = b['rows'].get(int(r), 0) | int(mk, 16)
    return out


def check(slot, rows):
    """(missing {row: comps outside the list}, never {row: listed comps never seen differing}) against the slot's list."""
    name, lst = LISTS.get(slot, ('?', None))
    if lst is None:
        return dict(rows), {}
    missing = {r: m & ~lst.get(r, 0) for r, m in rows.items() if m & ~lst.get(r, 0)}
    never = {r: c & ~rows.get(r, 0) for r, c in lst.items() if c & ~rows.get(r, 0)}
    return missing, never


def cpp_list(name, rows):
    items = ['{%d, 0x%x}' % (r, rows[r]) for r in sorted(rows)]
    body = ''
    for i in range(0, len(items), 10):
        body += '    ' + ', '.join(items[i:i + 10]) + (',\n' if i + 10 < len(items) else '\n')
    return 'constexpr pep::ViewRow %s[] = {\n%s};' % (name, body or '    \n')


def logs_under(run):
    found = []
    for root, _dirs, files in os.walk(run):
        for fn in files:
            if fn == 'DcsQvCull.log':
                found.append(os.path.join(root, fn))
    return sorted(found)


def readout(lines):
    bufs = parse_lines(lines)
    res = {'buffers': {}, 'verdict': 'NOT CAPTURED', 'why': ''}
    for slot in sorted(set(bufs) | {7, 10, 11}):
        b = bufs.get(slot, {'runs': 0, 'pairs': 0, 'bytes': 0, 'sizeMismatch': 0, 'rows': {}, 'notCaptured': 0})
        missing, never = check(slot, b['rows'])
        res['buffers']['b%d' % slot] = {'list': LISTS.get(slot, ('?', None))[0], 'runs': b['runs'], 'pairs': b['pairs'], 'bytes': b['bytes'],
                                        'sizeMismatch': b['sizeMismatch'], 'rows': {str(k): v for k, v in sorted(b['rows'].items())},
                                        'missing': {str(k): v for k, v in sorted(missing.items())}, 'neverDiffered': {str(k): v for k, v in sorted(never.items())}}
    have = [s for s in (7, 11) if bufs.get(s, {}).get('pairs', 0) > 0]
    if len(have) == 2:
        res['verdict'] = 'CAPTURED'
    elif not bufs:
        res['why'] = 'no "pep C5 lr rows:" line (not the research payload of lrp/s7-ps, PerEyeC5 off, or the suite never ran / was skipped: see "pep live:" lines)'
    else:
        res['why'] = 'no left/right pair for %s (no main G-buffer pass pair resolved, or the buffer was not bound at the pass end)' % ', '.join('b%d' % s for s in (7, 11) if s not in have)
    lists_ok = all(not res['buffers'][k]['missing'] for k in ('b7', 'b11'))
    res['listsCover'] = lists_ok
    return res


def markdown(res, logs, skipped):
    md = ['# lrprow read-out (lrp S7: left / right periphery rows)', '', 'logs: ' + (', '.join(logs) or 'none'), '']
    if skipped:
        md += ['capture notes from the log:', ''] + ['    ' + s for s in skipped[:8]] + ['']
    md += ['**%s**%s' % (res['verdict'], (': ' + res['why']) if res['why'] else ''), '']
    md += ['| buffer | list | suite runs | L/R pairs | rows that differed | outside the list | listed, never differed |', '|---|---|---|---|---|---|---|']
    for k, b in res['buffers'].items():
        fmt = lambda d: ' '.join('%s:%x' % (r, m) for r, m in d.items()) or '-'
        md.append('| %s | %s | %d | %d | %s | %s | %s |' % (k, b['list'], b['runs'], b['pairs'], fmt(b['rows']), fmt(b['missing']), fmt(b['neverDiffered'])))
    md.append('')
    b7 = res['buffers'].get('b7', {})
    if b7.get('rows'):
        md += ['b7 rows by name (cPerView):', '']
        md += ['- %s %s: .%s%s' % (r, pv_name(int(r)), ''.join(c for i, c in enumerate('xyzw') if m >> i & 1),
                                   '  **outside kPvRowsLrPs**' if r in b7['missing'] else '') for r, m in b7['rows'].items()]
        md.append('')
    if res['verdict'] == 'CAPTURED':
        if res['listsCover']:
            md += ['The b7 and b11 lists cover every row that differed: lrp_ps.h keeps them (S3 lower bound + 32-35 for b7).', '']
        else:
            md += ['A list MISSES rows (above): add them to lrp_ps.h / per_eye_pass.h before pairing; until then BuildPsB13 refuses every frame where they differ.', '']
        b10 = res['buffers'].get('b10', {})
        if b10.get('pairs'):
            rows = {int(r): m for r, m in b10['rows'].items()}
            md += ['b10: %d pairs, %d rows differ. The list for lrp_ps.h (then PsLayout.Add(PsBuf{10, ...}) and drop b10 from unknownCbs):' % (b10['pairs'], len(rows)), '',
                   '```cpp', cpp_list('kB10RowsLr', rows), '```', '']
        else:
            md += ['b10: no left/right pair (no pass had b10 bound at its end): b10 stays refused; capture it in a scene that binds it.', '']
    return '\n'.join(md) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--out')
    a = ap.parse_args(argv)
    out = a.out or a.run
    logs = logs_under(a.run)
    if not logs:
        print('no DcsQvCull.log under %s' % a.run)
        return 2
    lines = []
    for p in logs:
        with open(p, encoding='utf-8', errors='replace') as fh:
            lines += fh.read().splitlines()
    skipped = [ln.strip() for ln in lines if 'pep live:' in ln]
    res = readout(lines)
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'lrprow.json'), 'w', encoding='utf-8') as fh:
        json.dump(res, fh, indent=1)
    md = markdown(res, logs, skipped)
    with open(os.path.join(out, 'readout-lrprow.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    print(md)
    return 0 if res['verdict'] == 'CAPTURED' else 1


if __name__ == '__main__':
    sys.exit(main())
