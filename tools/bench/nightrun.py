"""G8a: the report of a night run planned by rigplan.py night (night-plan.json). Read only.

Usage:
  py -3 -I nightrun.py report <night-plan.json> <run folder> [--frame-ab FILE] [--ab-verdict FILE]

<run folder>: the rig round's folder (its arm folders are named <scenario>_<arm>_<stamp>_off). Per flight of the plan:
  frame-block levers (kind frameab): frame_ab.py on the arm folder, metric rt (the render thread's cycles: primary,
    REVIEW-2 addition 5), every run line (the A/A runs first and last, then each lever's A/B run, matched by on=<mask>);
  minute-block levers (kind ini): ab_verdict.py --metric rt --group <name> --key <section.key> on the arm folder,
    then --metric gpup90 / over2x when the flight had FG (the OFXR flight log is there).
Summary table: lever, verdict, mean, CI, MDE, and the decision rule of PLAN.md "Decisions": an exact lever that is GO
(or NOT RESOLVED with an MDE <= 0.1 ms and no regression in the other metrics) goes to the cumulative A/B; NO-GO stays off.
Exit 0 when every lever has a verdict line, 3 when one is missing (arm folder not found, tool failed).
"""
import argparse, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME_AB = os.path.normpath(os.path.join(HERE, '..', '..', 'native', 'dcsqvcull', 'tools', 'frame_ab.py'))
AB_VERDICT = os.path.normpath(os.path.join(HERE, '..', 'abtest', 'ab_verdict.py'))
VRX = re.compile(r'= ([+-][\d.]+) (ms|% of s|fps)? ?\[CI 95 % ([+-][\d.]+)\.\.([+-][\d.]+)\].*?MDE ([\d.]+).*?-> (GO|NO-GO|NOT RESOLVED|INVALID|A/A PASS|A/A FAIL)')


def run(tool, args):
    p = subprocess.run([sys.executable, '-I', tool] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def find_arm(root, name):
    c = [d for d in os.listdir(root) if os.path.isdir(os.path.join(root, d)) and re.match(rf'^.*?_{re.escape(name)}_\d{{4}}-\d{{4}}_(on|off)$', d)]
    if not c:
        c = [d for d in os.listdir(root) if os.path.isdir(os.path.join(root, d)) and d.startswith(name)]
    return os.path.join(root, sorted(c)[-1]) if c else None


def parse(line):
    m = VRX.search(line)
    if not m:
        v = re.search(r'-> (GO|NO-GO|NOT RESOLVED|INVALID|A/A PASS|A/A FAIL)', line)
        return {'verdict': v.group(1) if v else 'INVALID', 'line': line.strip()}
    return {'mean': float(m.group(1)), 'lo': float(m.group(3)), 'hi': float(m.group(4)), 'mde': float(m.group(5)),
            'verdict': m.group(6), 'line': line.strip()}


def decide(r):
    v = r.get('verdict')
    if v == 'GO':
        return 'ship ON (exact lever, live GO; judge in the cumulative A/B)'
    if v == 'NO-GO':
        return 'stays OFF'
    if v == 'NOT RESOLVED' and r.get('mde') is not None and r['mde'] <= 0.1:
        return 'under the noise floor: ship ON only if provably exact and risk-free, judged in the cumulative A/B'
    if v == 'NOT RESOLVED':
        return f'not decided: MDE {r.get("mde")} > 0.1 ms, fly longer'
    return 'no verdict: ' + v


def report(o):
    plan = json.load(open(o.plan, encoding='utf-8'))
    rows, missing = [], 0
    for fl in plan['flights']:
        arm = find_arm(o.run, fl['arm'])
        print(f'== flight {fl["arm"]} ({fl["minutes"]} min): {arm or "ARM FOLDER NOT FOUND"}')
        if not arm:
            missing += len(fl['levers']); continue
        fa = [l for l in fl['levers'] if l['kind'] == 'frameab']
        if fa:
            c, out = run(o.frame_ab, [arm, '--metric', 'rt'])
            lines = [l for l in out.splitlines() if l.startswith('run ')]
            for l in lines:
                print('  ' + l)
            aa = [parse(l) for l in lines if ' A/A ' in l]
            print(f'  A/A control: {", ".join(a["verdict"] for a in aa) or "none"}')
            for lv in fa:
                ls = [l for l in lines if ' A/B ' in l and re.search(rf'\bon={lv["mask"]}\b', l)]
                r = parse(ls[-1]) if ls else {'verdict': 'INVALID', 'line': 'no A/B run line for this mask'}
                if not ls:
                    missing += 1
                rows.append((lv['name'], 'frame-block rt', r))
        for lv in [l for l in fl['levers'] if l['kind'] == 'ini']:
            c, out = run(o.ab_verdict, [arm, '--a', 'off', '--b', 'on', '--metric', lv.get('metric', 'rt'), '--group', lv['group'],
                                        '--key', lv['key'], '--settle', str(lv.get('settle', 6)), '--cockpit'])
            last = out.strip().splitlines()[-1] if out.strip() else 'INVALID: no output'
            print(f'  {lv["name"]} ({lv["key"]}) {lv.get("metric", "rt")}: {last}')
            r = parse(last)
            if r['verdict'] == 'INVALID':
                missing += 1
            rows.append((lv['name'], f'minute-block {lv.get("metric", "rt")}', r))
            if any(n.startswith('ofxr-bridge-flight-') for n in os.listdir(arm)):
                for m in ('gpup90', 'over2x'):
                    c, out = run(o.ab_verdict, [arm, '--a', 'off', '--b', 'on', '--metric', m, '--group', lv['group'], '--key', lv['key'], '--quiet'])
                    print(f'    {m}: {out.strip().splitlines()[-1] if out.strip() else "no output"}')
    print('\n== summary (PLAN.md Decisions: each lever\'s pass criterion decides its default)')
    print(f'  {"lever":16s} {"design":22s} {"verdict":13s} {"mean":>8s} {"CI 95 %":>18s} {"MDE":>7s}  default')
    for name, design, r in rows:
        ci = f'{r["lo"]:+.3f}..{r["hi"]:+.3f}' if 'lo' in r else '-'
        print(f'  {name:16s} {design:22s} {r["verdict"]:13s} {r.get("mean", float("nan")):+8.3f} {ci:>18s} '
              f'{r.get("mde", float("nan")):7.3f}  {decide(r)}')
    return 3 if missing else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=['report'])
    ap.add_argument('plan')
    ap.add_argument('run')
    ap.add_argument('--frame-ab', default=FRAME_AB)
    ap.add_argument('--ab-verdict', default=AB_VERDICT)
    o = ap.parse_args(argv)
    return report(o)


if __name__ == '__main__':
    sys.exit(main())
