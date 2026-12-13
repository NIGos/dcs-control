"""Offline tests of readout_lrprow.py (no DCS). py -3 -I test_readout_lrprow.py"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_lrprow as r  # noqa: E402

# The exact lines per_eye_live.h's LrRowsLines writes (also checked by the C++ test lrpstest LiveLines).
GOOD = [
    '12:00:01 pep C5 lr rows: b7, first 2416 B, 60 left/right pairs (0 of different sizes): per-view rows 8:f 9:f 24:f 32:f 98:7 (row:component mask)',
    '12:00:01 pep C5 lr rows: b10, first 512 B, 60 left/right pairs (0 of different sizes): per-view rows 2:f 3:3 (row:component mask)',
    '12:00:01 pep C5 lr rows: b11, first 2176 B, 60 left/right pairs (0 of different sizes): per-view rows 0:f 20:f (row:component mask)',
    '12:02:01 pep C5 lr rows: b7, first 2416 B, 55 left/right pairs (0 of different sizes): per-view rows 9:f 97:1 (row:component mask)',
    '12:02:01 pep C5 lr rows: b10, first 512 B, 0 left/right pairs (0 of different sizes): per-view rows not captured (no buffer at the slot, or no left/right pair)',
    '12:02:01 pep C5 lr rows: b11, first 2176 B, 55 left/right pairs (0 of different sizes): per-view rows none',
]
fails = 0


def ok(c, what):
    global fails
    print(('PASS ' if c else 'FAIL ') + what)
    fails += 0 if c else 1


res = r.readout(GOOD)
b7, b10, b11 = res['buffers']['b7'], res['buffers']['b10'], res['buffers']['b11']
ok(res['verdict'] == 'CAPTURED', 'captured with b7 and b11 pairs')
ok(b7['runs'] == 2 and b7['pairs'] == 115 and b7['rows'] == {'8': 15, '9': 15, '24': 15, '32': 15, '97': 1, '98': 7}, 'b7 rows merged across runs')
ok(b7['missing'] == {'97': 1}, 'b7 row 97 (gOrigin) outside the list is flagged')
ok(not res['listsCover'], 'lists do not cover: a row is missing')
ok('36' in b7['neverDiffered'] and '24' not in b7['neverDiffered'], 'listed rows never seen differing are reported, not removed')
ok(b10['pairs'] == 60 and b10['rows'] == {'2': 15, '3': 3} and b10['missing'] == {'2': 15, '3': 3}, 'b10 rows (no list: all reported)')
ok(b11['rows'] == {'0': 15, '20': 15} and not b11['missing'], 'b11 inside kTcViewRowsLr')
ok(r.cpp_list('kB10RowsLr', {2: 15, 3: 3}) == 'constexpr pep::ViewRow kB10RowsLr[] = {\n    {2, 0xf}, {3, 0x3}\n};', 'C++ initializer for b10')
ok(r.pv_name(33) == 'gPrevFrameTransform[1]' and r.pv_name(98).startswith('gCameraPos'), 'cPerView names')
nc = r.readout(['pep C5 lr rows: b7, first 2416 B, 0 left/right pairs (0 of different sizes): per-view rows not captured (x)'])
ok(nc['verdict'] == 'NOT CAPTURED' and 'b7' in nc['why'], 'no pair: NOT CAPTURED with the buffer named')
ok(r.readout([])['verdict'] == 'NOT CAPTURED', 'no line: NOT CAPTURED')
cover = r.readout([l.replace(' 97:1', '') for l in GOOD])
ok(cover['listsCover'], 'lists cover when every differing row is listed')
with tempfile.TemporaryDirectory() as d:
    arm = os.path.join(d, 'arm', 'live-logs')
    os.makedirs(arm)
    with open(os.path.join(arm, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(GOOD + ['12:03:00 pep live: frames are not steady (a mission load?); skipped']) + '\n')
    rc = r.main(['--run', d])
    md = open(os.path.join(d, 'readout-lrprow.md'), encoding='utf-8').read()
    ok(rc == 0 and '**CAPTURED**' in md and 'kB10RowsLr' in md and 'outside kPvRowsLrPs' in md and 'not steady' in md, 'main: md written, exit 0')
    ok(r.main(['--run', os.path.join(d, 'arm', 'nothing')]) == 2 if os.makedirs(os.path.join(d, 'arm', 'nothing')) is None else False, 'no log: exit 2')
print('%d failed' % fails)
sys.exit(1 if fails else 0)
