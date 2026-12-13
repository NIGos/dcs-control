"""Test helper (r9c): the rig watchdog's snapshot of a synthetic arm, cut at a time, and one --early run of a reader.
  snap(arm, now, fly=True) -> <arm>\\early: marks.tsv up to now + "early-now", DcsQvCull.log lines up to now (HH:MM:SS
  stamps), dcs.log with DCS's FLY line when fly, every other file / folder copied as it is. fly (rev1 #25): True / 'wwt'
  = "WWT (Main): F-16C_50"; 'antifreeze' = only DCS's own "WORLD (Main): ModelTimeQuantizer: ANTIFREEZE ENABLED" (no WWT
  line: the export is absent, as at 17:46 on 2026-12-09); 'wwtexport' = only "WWT (Main): Wwt export installed!" (the
  export's own line at load: NOT a FLY line); False / None = none.
  early_run(main, arm, item, *extra) -> (exit code, output line)."""
import contextlib, datetime as dt, io, os, re, shutil

TS = re.compile(r'^(\d\d):(\d\d):(\d\d(?:\.\d+)?) ')
FLY_LINES = {True: 'WWT (Main): F-16C_50', 'wwt': 'WWT (Main): F-16C_50',
             'antifreeze': 'WORLD (Main): ModelTimeQuantizer: ANTIFREEZE ENABLED', 'wwtexport': 'WWT (Main): Wwt export installed!'}


def snap(arm, now, fly=True):
    d = os.path.join(arm, 'early')
    if os.path.exists(d):
        shutil.rmtree(d)
    os.makedirs(d)
    sod = now.hour * 3600 + now.minute * 60 + now.second + now.microsecond / 1e6
    for name in os.listdir(arm):
        src = os.path.join(arm, name)
        if name == 'early':
            continue
        dst = os.path.join(d, name)
        if os.path.isdir(src):
            shutil.copytree(src, dst)
        elif name == 'marks.tsv':
            rows = open(src, encoding='utf-8').read().splitlines()
            keep = [rows[0]] + [r for r in rows[1:] if r[:4].isdigit() and dt.datetime.fromisoformat(r.split('\t')[0]) <= now]
            keep.append(f'{now.isoformat()}\t0\tearly-now')
            open(dst, 'w', encoding='utf-8').write('\n'.join(keep) + '\n')
        elif name == 'DcsQvCull.log':
            out = []
            for l in open(src, encoding='utf-8').read().splitlines():
                m = TS.match(l)
                if m and int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3)) > sod:
                    continue
                out.append(l)
            open(dst, 'w', encoding='utf-8').write('\n'.join(out) + '\n')
        else:
            shutil.copy2(src, dst)
    p = os.path.join(d, 'dcs.log')
    txt = open(p, encoding='utf-8').read() if os.path.exists(p) else ''
    txt = '\n'.join(l for l in txt.splitlines() if 'Log closed' not in l) + '\n'
    if fly:
        txt += f'{now:%Y-%m-%d} {now:%H:%M:%S}.000 INFO    {FLY_LINES[fly]}\n'
    open(p, 'w', encoding='utf-8').write(txt)
    return d


def early_run(main, arm, item, *extra):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = main(['--early', '--arm', arm, '--item', item] + list(extra))
    return code, buf.getvalue().strip()
