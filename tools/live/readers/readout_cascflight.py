"""readout_cascflight.py (2026-12-22, rules written before any flight): the near cascade cache with a moving aircraft (fly-r12-cascflight.ps1).

  py -3 -I readout_cascflight.py --run <round or arm folder>     writes readout-cascflight.md / .json there; exit 0 with any verdict

Legs cs (head still) and ct (head turning), blocks off on on off, pairs by readout_levers.py. cascade = GPU ms a frame of DCS's cascade passes ("vb spread" cascade_ms).
Reuse of a leg: from the module's running totals. They are written when the cache goes on 60 s or more after the last time, so the totals at the first "on" of the next
leg close a leg (this holds for cs and ct; the texel check has a line of its own a minute after its start).
Gain, each leg:  HOLDS: reuse >= 50 % and the upper bound of the cascade time <= -0.20 ms.  LOST: reuse < 25 %, or the lower bound > -0.20 ms.  OPEN: else.
Texel check, each half: VALID with >= 50 passes compared, 0 errors, 0 skipped, some texels. It gives the share of texels that differ; 0 would be a pass, > 0 is expected
(trees in the wind) and is a number for the pilot, not a fault. It says nothing about shimmer: the redraw uses the lever's own window.
"""
import argparse
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_levers as rl  # noqa: E402
import readout_nightgains as ng  # noqa: E402

HEAD = re.compile(r'cascade cache counters \(')
CASC = re.compile(r'  CascadeShadowPass(\d): (\d+) reuse, (\d+) refresh \([^;]*; refresh reasons: ([^)]*)\)')
VER = re.compile(r'  verify: (\d+) reuse passes compared with a full redraw, (\d+) of (\d+) texels differ \(largest depth difference ([^)]+)\), (\d+) errors')
SKIP = re.compile(r'  verify skipped (\d+) times')
KEYS = {'Shadows/CascadeCache': '0', 'Shadows/CascadeCacheNear': '0'}
MIN_GAIN = 0.20


def totals(tl):
    """[(time, dict)] of the module's running totals, one per counters block."""
    out = []
    for t, l in tl:
        if HEAD.search(l):
            out.append((t, dict(ver=(0, 0, 0, 0), skip=0)))
        elif out:
            d = out[-1][1]
            m = CASC.search(l)
            if m:
                k = m.group(1)
                d[k] = (int(m.group(2)), int(m.group(3)))
                for w, n in re.findall(r'([a-z ]+?) (\d+)(?:,|$)', m.group(4)):
                    d[k, w.strip()] = int(n)
            m = VER.search(l)
            if m:
                d['ver'] = tuple(int(m.group(i)) for i in (1, 2, 3, 5))
            m = SKIP.search(l)
            if m:
                d['skip'] = int(m.group(1))
    return out


def reuse(a, b):
    """{cascade: (share, frames, reasons)} between two totals (a None: from zero)."""
    out = {}
    for k in '23':
        x, y = (a or {}).get(k, (0, 0)), b.get(k)
        if y and sum(y) > sum(x):
            why = {w[1]: n - (a or {}).get(w, 0) for w, n in b.items() if isinstance(w, tuple) and w[0] == k}
            out[k] = ((y[0] - x[0]) / (sum(y) - sum(x)), sum(y) - sum(x), {w: n for w, n in why.items() if n})
    return out


def judge(g, ru):
    if len(ru) < 2 or g['up'] is None:
        return 'OPEN', 'no totals or fewer than 2 clean pairs'
    low = min(v[0] for v in ru.values())
    said = 'reuse %s, cascades %+.2f ms (%+.2f to %+.2f)' % (' / '.join('%.0f %%' % (100 * ru[k][0]) for k in sorted(ru)), g['mean'], g['dn'], g['up'])
    if low >= 0.5 and g['up'] <= -MIN_GAIN:
        return 'HOLDS', said
    return ('LOST' if low < 0.25 or g['dn'] > -MIN_GAIN else 'OPEN'), said


def check(a, b):
    if not a or not b:
        return dict(verdict='NO DATA', why='a line of totals is missing')
    n, bad, all_, err = (y - x for x, y in zip(a['ver'], b['ver']))
    skip = b['skip'] - a['skip']
    ok = n >= 50 and not err and not skip and all_ > 0
    return dict(verdict='VALID' if ok else 'INVALID', passes=n, share=bad / all_ if all_ else None, errors=err, skipped=skip,
                why='%d passes, %s of the texels differ, %d errors, %d skipped' % (n, '%.4f %%' % (100 * bad / all_) if all_ else '?', err, skip))


def read(arm):
    tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
    tm = [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l]
    at = {}
    for t, lab in mk:
        at.setdefault(lab, t)
    tot, r = totals(tl), dict(legs={}, error=rb.run_json(arm).get('error'))

    def last(lo, hi):
        x = [d for t, d in tot if lo is not None and hi is not None and lo <= t < hi]
        return x[-1] if x else None

    # what closes a leg: the first totals behind its last block, written as the cache goes on again
    def first(lo, hi):
        x = [d for t, d in tot if lo is not None and hi is not None and lo <= t < hi]
        return x[0] if x else None
    after_cs = first(at.get('ct 1 off'), at.get('ct 2 on'))
    before_v = first(at.get('cv start'), at.get('cv still') and at['cv still'] + ng.S(30))
    for leg, a, b in (('cs', None, after_cs), ('ct', after_cs, before_v)):
        lv = dict(name=leg, off=KEYS, on={k: '1' for k in KEYS})
        g = rl.read_lever(arm, tl, tm, mk, lv)
        bl = rb2.vb_blocks(tl, [(w, s, e) for _, w, s, e, _ in rb.block_windows(mk, r'^%s \d+ (?P<w>on|off)$' % leg, ng.SETTLE)])
        d = []
        for i, p in enumerate(g['pairs']):
            x = bl[2 * i:2 * i + 2]
            if p['clean'] and len(x) == 2 and all('cascade' in y[1] and y[1]['cascade'][1] > 0 for y in x):
                d.append(sum((1 if w == 'on' else -1) * y['cascade'][0] for w, y in x))
        g['cascade'], g['reuse'] = ng.stats(d), reuse(a, b) if b and (a or leg == 'cs') else {}
        g['verdict'], g['why'] = ('FAULT', g['faults'][0]) if g['faults'] else judge(g['cascade'], g['reuse'])
        r['legs'][leg] = g
    mid = last(at.get('cv still') and at['cv still'] + ng.S(30), at.get('cv turning') and at['cv turning'] + ng.S(6))
    end = last(at.get('cv turning') and at['cv turning'] + ng.S(30), at.get('end') and at['end'] + ng.S(20))
    r['check'] = {'still': check(before_v, mid), 'turning': check(mid, end)}
    r['verdict'] = 'still %s, turning %s; texel check %s / %s' % (r['legs']['cs']['verdict'], r['legs']['ct']['verdict'], r['check']['still']['verdict'], r['check']['turning']['verdict'])
    if r['error']:
        r['verdict'] += '; the rig says: %s' % r['error']
    return r


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else \
        [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'cascflight_*', 'marks.tsv'))]
    r, o = dict(verdict='NO DATA'), ['# Near cascade cache in flight', '']
    if arms:
        r = read(max(arms, key=os.path.getmtime))
        q = lambda s: '%s (%s, %s)' % (ng.f(s['mean']), ng.f(s['dn']), ng.f(s['up']))  # noqa: E731
        o += ['**%s**' % r['verdict'], '', '| leg | verdict | cascades GPU | interval | loop | refusals |', '|---|---|---|---|---|---|']
        o += ['| %s | %s: %s | %s | %s | %s | %s |' % (n, g['verdict'], g['why'], q(g['cascade']), q(g['ft']), q(g['rt']),
              '; '.join('c%s %s' % (k, ', '.join('%s %d' % x for x in v[2].items())) for k, v in sorted(g['reuse'].items()))) for n, g in r['legs'].items()]
        o += [''] + ['- texel check, head %s: %s, %s' % (n, c['verdict'], c['why']) for n, c in r['check'].items()]
        o += ['- not judged: shimmer and the look of the shadows'] + ['- %s pair %d not clean: %s' % (n, p['pair'], p['why']) for n, g in r['legs'].items() for p in g['pairs'] if p['why']]
    else:
        o.append('NO DATA: no cascflight arm with marks.tsv')
    with open(os.path.join(a.run, 'readout-cascflight.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    with open(os.path.join(a.run, 'readout-cascflight.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
