r"""readout_memcount.py: research N, flight A (fly-r12-memcount.ps1): what DCS's large resources hold, and Far depth's second HDR copy. Counts only, no time is read.

  py -3 -I readout_memcount.py --run <round>       writes readout-memcount.md / .json; exit 0 for any verdict, 2 on bad arguments

PRE-REGISTERED (written 2026-12-23). E1, E2 and E7 were rewritten after round 20261223-0640 and before the next flight: that counter read buffers with
strides of 92, 96, 100 and 1536 as empty, did not see compute, and "never used" only means zero. Now it also counts writes. Rounds without the new
columns are INVALID here.
Two windows of tile scans (F1, then F2) and two of picture compares (F1, F2). "never used" = zero in every scan of a window (zero.csv, zero_always_mb).
INVALID (E1, E2, E7): a window without zero.csv, with fewer than 3 scans of a resource judged, or more than 100 command lists executed (their draws are not seen).
E1  arrays of block-compressed textures (DXGI format 70-99, 2 slices or more), never used in all, the smaller of the two windows:
      less than 30 MB: NO-GO for these terrain settings.
      Any tile that came to hold data without a write seen (unseen): NO-GO for a lever that gives memory at the first write.
      From creation on (key TerrainTilesWatch, columns watched and unexplained; the log's last lines "terrain tiles watch: #"): any tile that holds data while no
      write since the array's creation was seen: NO-GO as above. An array not watched, made with content, or made before the write watch was in: LOADING OPEN. Gaps of the write watch are named:
      a write lost in one would leave a tile nobody explains, so they do not void the count, but the switch then needs its own answer to them.
      No write seen at all: OPEN, nothing was tried.  All of it clean: WATCH PASSED, loading included.
E2  buffers with a stride of 32 bytes, never used, the smaller of the two windows:
      30 MB or more: SAVING YES, COST OPEN (reads were 3 to 4 % slower on the card, over the line of 2 %).  Less: NO-GO.
E7  R16 textures (format 53-57) of 10 slices: slices wholly zero in every scan of both windows (the last scan by slice stands for it, with zero_always as the check):
      and tiles written, cleared or bound for depth in a window: slices nobody can have written = 10 - tiles_written / tiles of a slice, rounded up.
      5 or more by both: SAVING YES (the slices' memory).  Fewer: OPEN, not NO-GO: a new texture need not start at zero, so "not zero" is no proof of use. No such texture: NO DATA.
K2  each window 1,000 pictures or more compared: 0 differ in both: RULE HOLDS (F1 and F2, no word on F10 and menus): GO to build.  One differs: NO-GO, or a copy for that case.
      Fewer pictures: NO DATA.
"""
import argparse, csv, glob, json, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

ITEM = 'memcount'
WINDOWS = ('mem-zero-f1', 'mem-zero-f2')
HDR = re.compile(r'hdr: (\d+) pictures compared with Far depth\'s second copy after xrEndFrame, (\d+) differ \((\d+) texels\), not compared (\d+)')
WATCH = re.compile(r'terrain tiles watch: #(\d+) .*content at creation (\d), write watch in then (\d), gaps since (\d+);')
LISTS = re.compile(r'zero: \d+ resources of .*command lists executed (\d+)')


def rows(path):
    with open(path, encoding='utf-8', errors='replace', newline='') as fh:
        return list(csv.DictReader(fh))


def never(rs, want):
    x = [r for r in rs if want(r) and int(r['scans']) >= 3]
    return dict(n=len(x), mb=sum(float(r['mb']) for r in x), never=sum(float(r['zero_always_mb']) for r in x))


def bc(r):
    return r['kind'] == 'texture' and 70 <= int(r['format']) <= 99 and int(r['slices']) >= 2


def pool(r):
    return r['kind'] == 'buffer' and int(r['stride']) == 32


def spots(r):
    return r['kind'] == 'texture' and 53 <= int(r['format']) <= 57 and int(r['slices']) == 10


def empty_slices(r):
    """Slices that were zero in every scan: whole in the first and in the last one, and no more than zero_always allows."""
    per = int(r['tiles']) // 10
    if not per:
        return 0
    a, b = ([int(v) for v in r[k].split()] for k in ('zero_first_by_slice', 'zero_last_by_slice'))
    return min(sum(1 for x, y in zip(a, b) if x == per and y == per), int(r['zero_always']) // per)


def unwritten_slices(r):
    per = int(r['tiles']) // 10
    return 10 - -(-int(r['tiles_written']) // per) if per else 0


def saving(win, want, yes, no):
    x = [never(w, want) for w in win]
    if not all(v['n'] for v in x):
        return 'NO DATA', 'no such resource with 3 scans in ' + ' and '.join(n for n, v in zip(('F1', 'F2'), x) if not v['n'])
    say = '; '.join('%s: %d resources, %.0f MB, never used %.0f MB' % (n, v['n'], v['mb'], v['never']) for n, v in zip(('F1', 'F2'), x))
    return (yes if min(v['never'] for v in x) >= 30 else no), say


def judge(win, lists, hdr, watch=()):
    """win: the two windows' csv rows or None; lists: command lists per window; hdr: [(compared, differ, texels, left out)]."""
    out = {}
    why = ''
    if any(w is None for w in win):
        why = 'a window without zero.csv'
    elif any('unseen' not in r for w in win for r in w):
        why = 'counted by the old counter (no writes, buffers misread)'
    elif len(lists) < 2:
        why = '%d of 2 summary lines in the module log' % len(lists)
    elif max(lists) > 100:
        why = '%d command lists executed: a recorder was on' % max(lists)
    if why:
        for k in ('E1', 'E2', 'E7'):
            out[k] = ('INVALID', why)
    else:
        out['E1'] = saving(win, bc, 'WATCH PASSED', 'NO-GO (these terrain settings)')
        if out['E1'][0] == 'WATCH PASSED':
            t = [r for w in win for r in w if bc(r) and int(r['scans']) >= 3]
            un, wr = (sum(int(r[k]) for r in t) for k in ('unseen', 'writes'))
            lost, blind = sum(int(r['unexplained']) for r in t), sum(1 for r in t if r['watched'] != '1')
            bad = [w for w in watch if w[1] != '0' or w[2] != '1']
            gaps = sum(int(w[3]) for w in watch)
            load = not blind and bool(watch) and not bad
            say = '; writes seen %d, tiles filled without one %d, most tiles a frame %d in %d calls, by %s' % (
                wr, un, max(int(r['most_tiles_a_frame']) for r in t), max(int(r['most_calls_a_frame']) for r in t), ' '.join(sorted({x for r in t for x in r['written_by'].split()})) or 'nobody')
            say += '; tiles nobody explains %d, arrays not watched %d, watched with content or a late start %d of %d, gaps %d' % (lost, blind, len(bad), len(watch), gaps)
            out['E1'] = ('NO-GO: writes past the hooks' if un or (lost and load) else 'OPEN: no write seen' if not wr else 'WATCH PASSED, loading included%s' % (', WITH GAPS' if gaps else '') if load else 'WATCH PASSED in flight, LOADING OPEN', out['E1'][1] + say)
        out['E2'] = saving(win, pool, 'SAVING YES, COST OPEN', 'NO-GO')
        s = [[r for r in w if spots(r) and int(r['scans']) >= 3] for w in win]
        if not all(s):
            out['E7'] = ('NO DATA', 'no R16 texture of 10 slices with 3 scans in both windows')
        else:
            n = min(max(min(empty_slices(r), unwritten_slices(r)) for r in w) for w in s)
            out['E7'] = ('SAVING YES' if n >= 5 else 'OPEN', '%d of 10 slices zero and not written, %.0f MB each; zero alone: %d' % (n, float(s[0][0]['mb']) / 10, min(max(empty_slices(r) for r in w) for w in s)))
    if len(hdr) < 2 or min(h[0] for h in hdr[:2]) < 1000:
        out['K2'] = ('NO DATA', 'compared: %s (1,000 wanted in F1 and in F2)' % (', '.join(str(h[0]) for h in hdr) or 'nothing'))
    else:
        d = sum(h[1] for h in hdr)
        out['K2'] = ('RULE HOLDS: GO to build' if not d else 'NO-GO, or a copy for that case', '%s pictures compared, %d differ' % (' + '.join(str(h[0]) for h in hdr), d))
    return out


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    if not os.path.isdir(a.run):
        print('--run <round> is needed')
        return 2
    d = (sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_mem_*'))) or [''])[-1]
    win = []
    for w in WINDOWS:
        p = os.path.join(d, w, 'zero.csv')
        win.append(rows(p) if d and os.path.isfile(p) else None)
    lists, hdr, watch = [], [], {}
    log = os.path.join(d, 'DcsQvCull.log')
    if d and os.path.isfile(log):
        with open(log, encoding='utf-8', errors='replace') as fh:
            for l in fh:
                m = HDR.search(l)
                if m:
                    hdr.append(tuple(int(v) for v in m.groups()))
                m = WATCH.search(l)
                if m:
                    watch[m.group(1)] = m.groups()
                m = LISTS.search(l)
                if m:
                    lists.append(int(m.group(1)))
    v = judge(win, lists, hdr, list(watch.values()))
    text = '; '.join(f'{k} {x[0]}' for k, x in v.items())
    md = [f'# readout {ITEM}', '', 'Counts only. The arrays are those of the terrain settings installed in this start.', ''] + [f'- **{k}: {x[0]}** {x[1]}' for k, x in v.items()]
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=text, leads={k: dict(verdict=x[0], why=x[1]) for k, x in v.items()}), fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {text}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
