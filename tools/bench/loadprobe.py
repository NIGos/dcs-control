"""REVIEW-2 addition 6: can our code be in DCS's process before DCS's shader loadCache? Read only, from a flight folder.

Usage:  py -3 -I loadprobe.py <flight folder with dcs.log> [--utc-offset auto|+1]

Reads dcs.log (UTC times, "=== Log opened UTC ...") and the local-time logs next to it: PupilShift.log's first line
(our OpenXR API layer, loaded by DCS's xrCreateInstance), the OFXR flight log's file time (its ms=0), DcsQvCull.log's
"DcsQvCull loader started" line (the Lua hook path), and prints them on one UTC time line with:
  OpenXR instance (dcs.log "OpenXR: Available Extensions"), D3D11 device ("Driver Concurrent Creates"),
  every "DX11ShaderBinaries::loadCache <folder>" and its "done. Loaded n/m".
Verdict lines: which of our components were in the process before the first loadCache, and by how much.
Exit 0, 3 when dcs.log or its loadCache lines are missing.
"""
import argparse, datetime as dt, os, re, sys

UTC_LINE = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) (\w+)\s+(\S+) \(([^)]*)\): (.*)$')


def parse_dcs(path):
    ev = []
    for l in open(path, encoding='utf-8', errors='replace'):
        m = UTC_LINE.match(l)
        if not m:
            continue
        t = dt.datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S.%f')
        msg = m.group(5)
        if 'OpenXR: Available Extensions' in msg:
            ev.append((t, 'DCS: OpenXR instance (extensions listed)'))
        elif 'Driver Concurrent Creates' in msg:
            ev.append((t, 'DCS: D3D11 device made (driver caps logged)'))
        elif 'DX11ShaderBinaries::loadCache' in msg:
            ev.append((t, 'DCS: ' + msg.split('DX11ShaderBinaries::')[1].strip()[:70]))
    return ev


def local_first(path, rx, label, day, off):
    if not os.path.exists(path):
        return None
    for l in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^(\d\d):(\d\d):(\d\d\.\d+) ' + rx, l)
        if m:
            t = dt.datetime.combine(day, dt.time(0)) + dt.timedelta(hours=int(m.group(1)), minutes=int(m.group(2)), seconds=float(m.group(3)))
            return (t - off, label)
    return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('folder')
    ap.add_argument('--utc-offset', default='auto', help='local - UTC in hours (auto: this PC\'s offset on the flight\'s day)')
    o = ap.parse_args(argv)
    dl = os.path.join(o.folder, 'dcs.log')
    if not os.path.exists(dl):
        print(f'INVALID: no dcs.log in {o.folder}'); return 3
    ev = parse_dcs(dl)
    lc = [e for e in ev if 'loadCache' in e[1] and 'done' not in e[1]]
    if not lc:
        print('INVALID: no DX11ShaderBinaries::loadCache line in dcs.log'); return 3
    day = lc[0][0].date()
    if o.utc_offset == 'auto':
        noon = dt.datetime.combine(day, dt.time(12))
        off = noon.astimezone().utcoffset() or dt.timedelta(0)
    else:
        off = dt.timedelta(hours=float(o.utc_offset))
    ours = []
    x = local_first(os.path.join(o.folder, 'PupilShift.log'), r'.*loaded', 'OURS: Pupil shift OpenXR API layer loaded', day, off)
    if x: ours.append(x)
    for n in sorted(os.listdir(o.folder)):
        m = re.match(r'ofxr-bridge-flight-(\d{8})-(\d{6})-pid\d+\.log$', n)
        if m:
            ours.append((dt.datetime.strptime(m.group(1) + m.group(2), '%Y%m%d%H%M%S') - off, 'OURS: OFXR layer flight log opened (to the second)'))
            break
    x = local_first(os.path.join(o.folder, 'DcsQvCull.log'), r'DcsQvCull loader started', 'OURS: DcsQvCull loader started (Lua hook path)', day, off)
    if x: ours.append(x)
    allev = sorted(ev + ours)
    t0 = lc[0][0]
    print(f'== {o.folder}: UTC; local offset {off}; 0 = the first loadCache')
    for t, lab in allev:
        print(f'  {t.strftime("%H:%M:%S.%f")[:-3]}  {(t - t0).total_seconds():+8.3f} s  {lab}')
    for t, lab in ours:
        d = (t - t0).total_seconds()
        print(f'  -> {lab.replace("OURS: ", "")}: {"BEFORE" if d < 0 else "after"} the first loadCache by {abs(d):.3f} s')
    return 0


if __name__ == '__main__':
    sys.exit(main())
