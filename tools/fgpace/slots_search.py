# slots_search: A2 with per-slot content placement (slots.py, OFXR 0210) - design search and the winner's table.
# Model only, read only (writes <out.json> and the parse cache).
#
# py -3 -I slots_search.py <out.json> @<list>|<label=log> ... [--margin=F] [--jobs=N] [--cache=DIR]
#        [--variants=a,b,...] [--span=F] [--work=F] [--throttle=N] [--grid=coarse|fine|final]
#
# Every variant runs on step 0's stretches (contract_ct.stretches) of each log. Baselines:
#   today   adaptive cadence as flown (the log's cadence per frame, fgmodel 't'), k/N display, no contention
#   free    0160 as built ('g3'), k/N display (contention applied as to the slot variants)
#   fref    the earlier design 'f0.5_1' (judder.py: band controller WITH the next pair's band - not causal for OFXR,
#           which fixes a pair's fractions at the frame's xrEndFrame, before the next frame's wait), no contention
#   g...    slots.Controller in the loop (causal: the pair's own band only), named
#           g<rate>_<margin>_e<eps>[_c<cap>][_p<pull>] (ms) [_t<pred_tail>] [_h0: no pair hold] [_o: OFXR's shape]
# Metrics per variant, pooled (same definitions as judder.py): gain_pct (real fps model vs model against today),
# late/min, repeats/min, told latency p50/p95, display latency (refresh - shown content) p50/p95, step_sd and pos_rms
# (world-motion judder per refresh), real_share (refreshes showing a real frame as is), syn_share, syn_per_real
# (synthetics per real frame: today n - 1), throttle binds (% of frames).
import bisect
import json
import os
import pickle
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fgmodel  # noqa: E402
import fgparse  # noqa: E402
import contract_ct  # noqa: E402
import judder  # noqa: E402
import slots  # noqa: E402

MS = 1_000_000


def gname(rate, margin, eps, cap=None, pull=None, nexthi=False, q=None):
    s = 'g%g_%g_e%g' % (rate, margin, eps)
    if cap is not None:
        s += '_c%g' % cap
    if pull is not None:
        s += '_p%g' % pull
    if nexthi:
        s += '_n'
    if q is not None:
        s += '_q%g' % q
    return s


def grid(kind):
    out = []
    if kind == 'main':
        for rate in (0.25, 0.5, 1.0, 2.0):
            for margin in (0.0, 1.0, 2.0):
                for eps in (0.0, 0.25, 0.5, 1.0):
                    for cap in (None, 4.0, 6.0, 8.0):
                        out.append(gname(rate, margin, eps, cap) + '_t3')
        for rate in (0.5, 1.0):
            for pull in (0.0, 1.0, 2.0, 3.0):
                for eps in (0.0, 0.5):
                    out.append(gname(rate, 1.0, eps, None, pull) + '_t3')
        return out
    if kind == 'causal':
        for rate in (0.25, 0.5, 1.0, 2.0):
            for margin in (0.0, 1.0, 2.0):
                for q in (None, 0.25, 0.5, 0.75):
                    for eps in (0.0, 0.5, 1.0):
                        out.append((rate, margin, eps, None, None, True, q))
        return out
    if kind == 'coarse':
        for rate in (0.25, 0.5, 1.0, 2.0):
            for margin in (0.0, 1.0):
                for eps in (0.0, 0.5, 1.0):
                    out.append((rate, margin, eps, None, None))
        for cap in (2.0, 4.0, 6.0, 8.0):
            for eps in (0.0, 0.5, 1.0):
                out.append((0.5, 1.0, eps, cap, None))
        for pull in (0.0, 1.0, 2.0, 4.0):
            for eps in (0.0, 0.5, 1.0):
                out.append((0.5, 1.0, eps, None, pull))
    elif kind == 'fine':
        for rate in (0.5, 1.0, 1.5):
            for eps in (0.25, 0.5, 0.75, 1.0, 1.5):
                for cap in (None, 6.0, 8.0, 10.0):
                    out.append((rate, 1.0, eps, cap, None))
    return out


def parse_variant(name):
    if not name.startswith('g'):
        return None
    parts = name[1:].split('_')
    rate, margin = float(parts[0]), float(parts[1])
    eps = float(parts[2][1:])
    cap = pull = q = None
    nexthi = False
    for p in parts[3:]:
        if p.startswith('c'):
            cap = float(p[1:])
        elif p.startswith('p'):
            pull = float(p[1:])
        elif p == 'n':
            nexthi = True
        elif p.startswith('q'):
            q = float(p[1:])
    return rate, margin, eps, cap, pull, nexthi, q


def controller(spec):
    rate, margin, eps, cap, pull, nexthi, q = spec
    return slots.Controller(int(round(rate * MS)), int(round(margin * MS)), int(round(eps * MS)),
                            None if cap is None else int(round(cap * MS)),
                            None if pull is None else int(round(pull * MS)), nexthi, q)


class Pool:
    def __init__(self):
        self.frames = 0; self.elapsed = 0.0; self.late = 0; self.repeat = 0; self.real = 0; self.syn = 0
        self.refreshes = 0; self.binds = 0; self.warp = []; self.ssq = [0.0, 0]; self.psq = [0.0, 0]; self.lat = []; self.rlat = []

    def add(self, frames, elapsed, late, binds, seq, rep, real, syn, fr):
        lat_list = [f[1] - f[0] for f in fr]
        us = [f[0] for f in fr]
        # artifact exposure: each refresh's content distance to the nearest real frame's (0 for a real frame)
        for d, x in seq[::2]:
            i = bisect.bisect_left(us, x)
            w = min(abs(x - us[j]) for j in (i - 1, i) if 0 <= j < len(us))
            self.warp.append(w)
        self.frames += frames; self.elapsed += elapsed; self.late += late; self.binds += binds
        self.repeat += rep; self.real += real; self.syn += syn; self.refreshes += len(seq)
        steps, dev = contract_ct.metrics(seq)
        if len(steps) > 1:
            m = sum(steps) / len(steps)
            self.ssq[0] += sum((x - m) ** 2 for x in steps); self.ssq[1] += len(steps)
        self.psq[0] += sum(x * x for x in dev); self.psq[1] += len(dev)
        self.lat.extend(lat_list[::4]); self.rlat.extend([d - x for d, x in seq][::4])


def run_one(name, T, n, P, gpu, span, work, throttle, jit=0.0):
    if name == 'today':
        fr = []
        g = slots.sim_slots(T, P, None, gpu, today_levels=n, frames_out=fr, jit=jit)
        seq, rep, real = judder.display_told(fr, P, 'kN')
        return g, seq, rep, real, len(seq) - real - rep, fr
    if name == 'fref':
        fr = []
        r = judder.sim_plan(T, P, fgmodel.TAIL_MS, gpu, extra=1, frames_out=fr)
        seq, rep, real = judder.display_told(fr, P, 'band', 1.0, 0.5, 0.0)
        return ({'frames': r['frames'], 'elapsed': r['elapsed'], 'late': r['late'], 'binds': 0}, seq, rep, real,
                len(seq) - real - rep, fr)
    if name == 'free':
        fr = []
        g = slots.sim_slots(T, P, None, gpu, span=span, work=work, throttle=throttle, frames_out=fr, jit=jit)
        seq, rep, real = judder.display_told(fr, P, 'kN')
        return g, seq, rep, real, len(seq) - real - rep, fr
    shape = name.endswith('_o')   # OFXR's shape (slots.Controller shape): `_o` last
    if shape:
        name = name[:-2]
    hold_pair = True
    if name.endswith('_h0'):
        name, hold_pair = name[:-3], False
    late_aware = name.endswith('_L')
    pred_tail = None
    if '_t' in name:
        name, tv = name.rsplit('_t', 1)
        pred_tail = float(tv)
    spec = parse_variant(name[:-2] if late_aware else name)
    fr, pairs = [], []
    ctl = controller(spec)
    ctl.shape = shape
    g = slots.sim_slots(T, P, None, gpu, ctl=ctl, span=span, work=work, throttle=throttle,
                        frames_out=fr, pairs_out=pairs, late_aware=late_aware,
                        pred_tail=pred_tail, jit=jit, hold_pair=hold_pair)
    seq, rep, real, syn = slots.display_pairs(pairs, fr[0], P)
    return g, seq, rep, real, syn, fr


def per_log(args):
    label, path, cache, margin, names, span, work, throttle, jit = args
    fgmodel.MARGIN_FRAC = margin
    parsed = None
    cp = os.path.join(cache, label.replace('/', '_') + '.pkl') if cache else None
    if cp and os.path.exists(cp):
        with open(cp, 'rb') as fh:
            parsed = pickle.load(fh)
    if parsed is None:
        parsed = fgparse.parse(path)
        if cp:
            with open(cp, 'wb') as fh:
                pickle.dump(parsed, fh)
    fgmodel.SYNTH_WORK = 1.0
    res = fgmodel.analyse(*parsed)
    if not res or len(res['rows']) < 20:
        return label, None
    res_w = res
    if work != 1.0:
        fgmodel.SYNTH_WORK = work
        res_w = fgmodel.analyse(*parsed)
        fgmodel.SYNTH_WORK = 1.0
    P = res['P']
    # seconds and today's real frames inside / outside the stretches (judder.per_log's split)
    in_secs = 0; in_r0 = 0.0; prev_t = None; cur = []; groups = []
    for r in res['rows']:
        if prev_t is not None and r['t'] - prev_t > 1500:
            groups.append(cur); cur = []
        prev_t = r['t']
        if r['free_raw'] >= 1000.0 / P - 0.5:
            groups.append(cur); cur = []
            continue
        cur.append(r)
    groups.append(cur)
    for gr in groups:
        if sum(len(r['T']) for r in gr) > 40:
            in_secs += len(gr); in_r0 += sum(r['r0'] for r in gr)
    out_r0 = sum(r['r0'] for r in res['rows']) - in_r0
    st1 = contract_ct.stretches(res)
    stw = contract_ct.stretches(res_w) if res_w is not res else st1
    pools = {}
    for name in names:
        pl = Pool()
        base = name in ('today', 'fref')
        for (T, n), (Tw, nw) in zip(st1, stw):
            g, seq, rep, real, syn, lat = run_one(name, T if base else Tw, n if base else nw, P, res['s_cost'],
                                                  1.0 if base else span, 1.0 if base else work,
                                                  0 if base else throttle, jit if name != 'fref' else 0.0)
            pl.add(g['frames'], g['elapsed'], g['late'], g['binds'], seq, rep, real, syn, lat)
        pools[name] = pl
    return label, {'secs': len(res['rows']), 'in_secs': in_secs, 'out_r0': out_r0, 'pools': pools}


def summarise(results, names):
    pc = fgmodel.pctl
    secs = sum(r['secs'] for r in results)
    table = {}
    for name in names:
        fv = ft = 0.0
        tot = Pool()
        for r in results:
            pv, pt = r['pools'][name], r['pools']['today']
            if pv.elapsed <= 0 or pt.elapsed <= 0:
                continue
            fv += 1000.0 * pv.frames / pv.elapsed * r['in_secs'] + r['out_r0']
            ft += 1000.0 * pt.frames / pt.elapsed * r['in_secs'] + r['out_r0']
            for a in ('frames', 'elapsed', 'late', 'repeat', 'real', 'syn', 'refreshes', 'binds'):
                setattr(tot, a, getattr(tot, a) + getattr(pv, a))
            for a, b in ((tot.ssq, pv.ssq), (tot.psq, pv.psq)):
                a[0] += b[0]; a[1] += b[1]
            tot.lat.extend(pv.lat); tot.rlat.extend(pv.rlat); tot.warp.extend(pv.warp)
        table[name] = {
            'gain_pct': 100.0 * (fv / ft - 1.0) if ft else None,
            'late_per_min': 60.0 * tot.late / secs, 'repeat_per_min': 60.0 * tot.repeat / secs,
            'lat_p50': pc(tot.lat, 0.5), 'lat_p95': pc(tot.lat, 0.95),
            'rlat_p50': pc(tot.rlat, 0.5), 'rlat_p95': pc(tot.rlat, 0.95),
            'step_sd': (tot.ssq[0] / tot.ssq[1]) ** 0.5 if tot.ssq[1] else None,
            'pos_rms': (tot.psq[0] / tot.psq[1]) ** 0.5 if tot.psq[1] else None,
            'real_share': tot.real / tot.refreshes if tot.refreshes else None,
            'syn_share': tot.syn / tot.refreshes if tot.refreshes else None,
            'syn_per_real': tot.syn / tot.frames if tot.frames else None,
            'binds_pct': 100.0 * tot.binds / tot.frames if tot.frames else None,
            'warp_mean': sum(tot.warp) / len(tot.warp) if tot.warp else None, 'warp_p95': pc(tot.warp, 0.95),
        }
    return table


def main(argv):
    out_path = argv[0]
    margin = fgmodel.MARGIN_FRAC
    jobs = 1; cache = None; names = None; span = 1.0; work = 1.0; throttle = 0; gk = 'coarse'; jit = 0.0
    items = []
    for a in argv[1:]:
        if a.startswith('--margin='):
            margin = float(a.split('=', 1)[1])
        elif a.startswith('--jobs='):
            jobs = int(a.split('=', 1)[1])
        elif a.startswith('--cache='):
            cache = a.split('=', 1)[1]
        elif a.startswith('--variants='):
            names = [x for x in a.split('=', 1)[1].split(',') if x]
        elif a.startswith('--span='):
            span = float(a.split('=', 1)[1])
        elif a.startswith('--work='):
            work = float(a.split('=', 1)[1])
        elif a.startswith('--jit='):
            jit = float(a.split('=', 1)[1])
        elif a.startswith('--throttle='):
            throttle = int(a.split('=', 1)[1])
        elif a.startswith('--grid='):
            gk = a.split('=', 1)[1]
        elif a.startswith('@'):
            with open(a[1:], encoding='utf-8') as fh:
                items += [ln.strip().split('=', 1) for ln in fh if '=' in ln and not ln.startswith('#')]
        elif a != '--selftest':
            items.append(a.split('=', 1))
    if '--selftest' in argv:
        bad = total = 0
        for lab, p in items:
            parsed = None
            cp = os.path.join(cache, lab.replace('/', '_') + '.pkl') if cache else None
            if cp and os.path.exists(cp):
                with open(cp, 'rb') as fh:
                    parsed = pickle.load(fh)
            res = fgmodel.analyse(*(parsed or fgparse.parse(p)))
            if not res:
                continue
            for T, n in contract_ct.stretches(res):
                b, t = slots.selftest_plain(T, res['P'], res['s_cost'])
                bad += b; total += t
        print(f'selftest: {total} frames, {bad} differ between slots.sim_slots (no controller) and fgmodel g3')
        return 0 if bad == 0 else 1
    if names is None:
        names = ['free', 'fref'] + [s if isinstance(s, str) else gname(*s) for s in grid(gk)]
    names = ['today'] + [x for x in names if x != 'today']
    if cache:
        os.makedirs(cache, exist_ok=True)
    work_items = [(lab, p, cache, margin, names, span, work, throttle, jit) for lab, p in items]
    if jobs > 1:
        import multiprocessing as mp
        with mp.Pool(jobs) as pool:
            outs = pool.map(per_log, work_items, chunksize=1)
    else:
        outs = [per_log(w) for w in work_items]
    results = [r for _, r in outs if r]
    table = summarise(results, names)
    t0 = table['today']
    print(f"{len(results)} logs, {sum(r['secs'] for r in results)} s, margin {margin}, span {span}, work {work}, "
          f"throttle {throttle}, jit {jit}")
    hdr = ('variant', 'gain%', 'late/m', 'rep/m', 'lat50', 'lat95', 'rlat50', 'rlat95', 'stepSD', 'posRMS', 'real',
           'syn', 'syn/f', 'thr%', 'warp', 'warp95')
    print('%-22s' % hdr[0] + ''.join('%7s' % h for h in hdr[1:]))
    f = lambda v, p=1: ('%7.*f' % (p, v)) if v is not None else '      -'
    for name, t in table.items():
        ok = (t['step_sd'] <= t0['step_sd'] + 1e-9 and t['pos_rms'] <= t0['pos_rms'] + 1e-9)
        print('%-22s' % name + f(t['gain_pct']) + f(t['late_per_min']) + f(t['repeat_per_min']) + f(t['lat_p50']) +
              f(t['lat_p95']) + f(t['rlat_p50']) + f(t['rlat_p95']) + f(t['step_sd'], 2) + f(t['pos_rms'], 2) +
              f(t['real_share'], 3) + f(t['syn_share'], 3) + f(t['syn_per_real'], 2) + f(t['binds_pct'], 2) + f(t['warp_mean'], 2) + f(t['warp_p95'], 2) +
              ('  <=today' if ok else ''))
    with open(out_path, 'w', encoding='utf-8') as fh:
        json.dump({'margin': margin, 'span': span, 'work': work, 'throttle': throttle, 'jit': jit,
                   'logs': [lab for lab, r in outs if r], 'table': table}, fh, indent=1)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
