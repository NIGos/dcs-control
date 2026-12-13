"""rev10 (review 9): every scenario JSON a gen-*.ps1 wrote in this folder that has live 'cheekyini' steps also has a cheekyIni
(the rig applies cheekyini steps only to the flown Cheeky ini cheekyIni sets up: block5 cum_ramp / cum_move had 14 such steps
and none, so the worker never switched), and every scenario with 'engineini' steps has an engineDevIni. Records of earlier
runs (filled-*, backlog-*, audit-rerun*, *.bak*) are not sources and are skipped. Also: gen-block5.ps1 gives an arm a cheekyIni
exactly when one of its keys is a Cheeky key (static check of the regenerated block5\\*.json against plan5.json "keys").
  py -3 -I test_gen_cheekyini.py"""
import json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SKIP = ('filled-', 'backlog-', 'audit-rerun')
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-3000:] if detail else ''))


def scenarios(root):
    for d, dirs, files in os.walk(root):
        rel = os.path.relpath(d, root)
        top = rel.split(os.sep)[0]
        if rel != '.' and (top.startswith(SKIP) or '.bak' in top or '__pycache__' in top):
            dirs[:] = []
            continue
        for f in files:
            if not f.endswith('.json') or '.bak' in f:
                continue
            p = os.path.join(d, f)
            try:
                s = json.load(open(p, encoding='utf-8-sig'))
            except (ValueError, OSError):
                continue
            if isinstance(s, dict) and isinstance(s.get('arms'), list):
                yield p, s


def problems(p, s):
    out = []
    top = [x for x in (s.get('schedule') or []) if isinstance(x, dict)]
    for a in s['arms']:
        if not isinstance(a, dict):
            continue
        sch = [x for x in (a.get('schedule') or []) if isinstance(x, dict)] + top
        ck = [x for x in sch if x.get('do') == 'cheekyini']
        en = [x for x in sch if x.get('do') == 'engineini']
        if ck and not (a.get('cheekyIni') or s.get('cheekyIni')):
            out.append(f'{p} arm {a.get("name")}: {len(ck)} cheekyini step(s), no cheekyIni')
        if en and not s.get('engineDevIni'):
            out.append(f'{p} arm {a.get("name")}: {len(en)} engineini step(s), no engineDevIni')
    return out


# ---- the fixture rule itself (so a scan that finds nothing is not vacuous)
check(problems('x', {'arms': [{'name': 'a', 'schedule': [{'do': 'cheekyini', 'set': {'DcsTransportWorker': '1'}}]}]}) != [],
      'rule: cheekyini steps without cheekyIni are flagged')
check(problems('x', {'arms': [{'name': 'a', 'cheekyIni': {'DcsTransportWorker': '0'}, 'schedule': [{'do': 'cheekyini', 'set': {'DcsTransportWorker': '1'}}]}]}) == [],
      'rule: cheekyini steps with cheekyIni pass')
check(problems('x', {'arms': [{'name': 'a', 'schedule': [{'do': 'engineini', 'section': 'D3D', 'set': {'X': '1'}}]}]}) != [],
      'rule: engineini steps without engineDevIni are flagged')

# ---- every source scenario in the live folder
all_s = list(scenarios(HERE))
bad = [b for p, s in all_s for b in problems(os.path.relpath(p, HERE), s)]
check(len(all_s) > 20 and not bad, f'{len(all_s)} source scenario(s): every cheekyini / engineini step has its cheekyIni / engineDevIni', '\n'.join(bad))

# ---- block5: cheekyIni exactly for the items with a Cheeky key, DcsTransportWorker at its off value
plan = json.load(open(os.path.join(HERE, 'plan5.json'), encoding='utf-8-sig'))
keys = plan['keys']
for it in plan['blocks']['block5']['items']:
    s = json.load(open(os.path.join(HERE, it['file']), encoding='utf-8-sig'))
    a = s['arms'][0]
    want = {keys[k]['key']: str(keys[k]['off']) for k in it['keys'] if keys[k]['kind'] == 'cheeky'}
    n = sum(1 for x in a['schedule'] if x.get('do') == 'cheekyini')
    got = dict(a.get('cheekyIni') or {})
    check(got == want and (n > 0) == bool(want), f'block5 {it["name"]}: cheekyIni {got or "none"} for {n} cheekyini step(s) (want {want or "none"})')
for name in ('cum_ramp', 'cum_move'):
    s = json.load(open(os.path.join(HERE, 'block5', f'{name}.json'), encoding='utf-8-sig'))
    a = s['arms'][0]
    vals = ''.join(x['set']['DcsTransportWorker'] for x in a['schedule'] if x.get('do') == 'cheekyini')
    # 2026-12-13: cum v2 (gen-block5 2026-12-10, 24 blocks) writes 20 worker steps; the count of v1 (14) is not the point:
    # the starting value 0 and live steps that switch it both ways are.
    check((a.get('cheekyIni') or {}).get('DcsTransportWorker') == '0' and len(vals) >= 2 and set(vals) == {'0', '1'},
          f'block5 {name}: cheekyIni DcsTransportWorker=0 and {len(vals)} live cheekyini steps switching 0/1 ({vals})')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
