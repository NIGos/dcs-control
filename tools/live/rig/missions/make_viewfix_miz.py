"""make_viewfix_miz.py (2026-12-24): the two missions of fly-r12-viewfix.ps1, copies of ours (release-matrix\\missions\\qvbench_ff_land.miz, Germany, F-16C on its autopilot from Hannover, clean sky; read only).
  py -3 -I make_viewfix_miz.py       writes viewfix_night.miz and viewfix_day.miz beside this file, reads them back
Changed: date and clock, labels off, civil traffic off (moving headlights would be taken for lamps). Nothing else.
  night  19 September 1990 (new moon), 23:00: sun 29 deg under the horizon
  day    9 May 1990, 17:51: sun about 26.5 deg high in the west (checked against our Ramstein film: 5.7 deg at 20:15 computed, 2 to 6 deg seen until 20:33)"""
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = os.path.abspath(os.path.join(HERE, '..', '..', '..', 'release-matrix', 'missions', 'qvbench_ff_land.miz'))
WANT = {'viewfix_night.miz': ((19, 9, 1990), 82800), 'viewfix_day.miz': ((9, 5, 1990), 64260)}


def once(m, a, b):
    if m.count(a) != 1:
        sys.exit('not once in the base mission: %r' % a[:60])
    return m.replace(a, b)


for name, ((d, mo, y), t) in WANT.items():
    with zipfile.ZipFile(BASE) as z:
        items = [(i, z.read(i.filename)) for i in z.infolist()]
    m = dict((i.filename, b) for i, b in items)['mission'].decode('utf-8')
    m = once(m, '\n\t["start_time"] = 43200,\n', '\n\t["start_time"] = %d,\n' % t)
    m = once(m, '\t["date"] = \n\t{\n\t\t["Year"] = 1990,\n\t\t["Day"] = 9,\n\t\t["Month"] = 5,\n', '\t["date"] = \n\t{\n\t\t["Year"] = %d,\n\t\t["Day"] = %d,\n\t\t["Month"] = %d,\n' % (y, d, mo))
    m = once(m, '\t\t["civTraffic"] = "medium",\n', '\t\t["civTraffic"] = "",\n')
    m = once(m, '\t\t["labels"] = 1,\n', '\t\t["labels"] = 0,\n')
    out = os.path.join(HERE, name)
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        for i, b in items:
            z.writestr(i.filename, m.encode('utf-8') if i.filename == 'mission' else b)
    with zipfile.ZipFile(out) as z:
        assert z.testzip() is None
        b = z.read('mission').decode('utf-8')
        assert re.search(r'\n\t\["start_time"\] = %d,' % t, b) and '["theatre"] = "GermanyCW"' in b and b.count('{') == b.count('}')
    print(name, os.path.getsize(out), 'bytes')
