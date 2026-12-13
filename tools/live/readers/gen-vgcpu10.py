"""gen-vgcpu10.py (2026-12-11): the vg_cpu refly with 10 pairs (coordinator, pilot: close the open levers). From
vbgate/vbgate.json (not changed): only the vg_cpu arm, its 16 ABBA/BAAB blocks plus blocks 17-20 (off on on off), so 20
blocks = 10 pairs; reader and rule unchanged (readout_vbgate.py, MIN_PAIRS 6). Writes vbgate/vbgate_cpu10.json and
planVBGATE_cpu10.json."""
import copy, json, os
L = os.path.dirname(os.path.abspath(__file__))
s = json.load(open(os.path.join(L, 'vbgate', 'vbgate.json'), encoding='utf-8-sig'))
a = copy.deepcopy([x for x in s['arms'] if x['name'] == 'vg_cpu'][0])
sch = a['schedule']
end = next(i for i, st in enumerate(sch) if st['do'] == 'mark' and st.get('label') == 'end')
ini = lambda v: {'do': 'engineini', 'section': 'D3D', 'set': {'TreesByLimit': v}}
extra = []
for k, state in ((17, 'off'), (18, 'on'), (19, 'on'), (20, 'off')):
    prev = 'on' if k == 17 else ('off', 'on', 'on', 'off')[k - 18]
    if state != prev:
        extra.append(ini('1' if state == 'on' else '0'))
    extra += [{'do': 'mark', 'label': f'block {k} {state}'}, {'do': 'wait', 'seconds': 60}]
# the arm's last step before 'end' is engineini 0 (after block 16 on); block 17 off then needs no own step
assert sch[end - 1]['do'] == 'engineini' and sch[end - 1]['set']['TreesByLimit'] == '0'
extra = extra[1:] if extra[0]['do'] == 'engineini' else extra
new = sch[:end] + extra + [ini('0')] + sch[end:]
for i, st in enumerate(new):
    st['at'] = round(15 + 0.01 * (i + 1), 2)
a['schedule'] = new
a['seconds'] += 240; a['estSeconds'] = a.get('estSeconds', a['seconds']) + 240
s['arms'] = [a]; s['flyOrder'] = ['vg_cpu']; s['seconds'] = a['seconds']
s['name'] = 'vbgate'
s['measures'] = 'vg_cpu refly (10 pairs): ' + str(s.get('measures', ''))
json.dump(s, open(os.path.join(L, 'vbgate', 'vbgate_cpu10.json'), 'w', encoding='utf-8'), indent=1)
p = json.load(open(os.path.join(L, 'planVBGATE.json'), encoding='utf-8-sig'))
it = p['blocks']['vbgate']['items'][0]
arm = [x for x in it['arms'] if x['name'] == 'vg_cpu'][0]
arm['seconds'] += 240; arm['flightSeconds'] += 240; arm['regime'] = arm['regime'].replace('8 pairs', '10 pairs')
it['arms'] = [arm]; it['file'] = os.path.join('vbgate', 'vbgate_cpu10.json'); it['starts'] = 1
it['minutes'] = round((arm['flightSeconds'] + 270) / 60 + 4, 1); it['maxStartMinutes'] = round((arm['flightSeconds'] + 270) / 60, 1)
p['blocks']['vbgate']['minutes'] = it['minutes']
json.dump(p, open(os.path.join(L, 'planVBGATE_cpu10.json'), 'w', encoding='utf-8'), indent=1)
print([st.get('label') or st['set']['TreesByLimit'] for st in new if st['do'] in ('mark', 'engineini')][-16:], a['seconds'], it['minutes'])
