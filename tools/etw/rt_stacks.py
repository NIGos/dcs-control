r"""One thread's CPU samples with stacks, taken once out of a large xperf dumper text (20+ GB) into a small file, so the
analysis after it (payload_by_pass.py) is repeatable in seconds. Standard library only; the dump is streamed.

  py -3 -I tools\etw\rt_stacks.py --dump <etw-wpr-mainstacks\dump.txt> --tid <render thread> --out <stacks.json.gz>

The output (gzip JSON): {"tid", "images": [[base, end, name, TimeDateStamp or null], ...], "frames": ["<addr hex>|<text>",
...], "samples": [[us, qpc, [frame index, innermost first]], ...], "cswitch": [[us, "in" | "out"], ...]}. Frame text is
the dump's own "module!function"; the address stays, so names can be given later from any map.
"""
import argparse
import csv
import gzip
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import etwlib  # noqa: E402

RAW = re.compile(rb'^#\s*(\d+)\s*#\s*0x([0-9a-fA-F]+)\s*#')
IMAGE = (b'I-DCStart', b'I-Start', b'I-DCEnd')


def extract(lines, tid):
    """lines: an iterable of bytes. The thread's SampledProfile events and the Stack lines that follow each of them."""
    tid_b = str(tid).encode()
    frames, fidx, samples, images, cswitch, seen = [], {}, [], [], [], set()
    raw, cur, pid, header = None, None, None, False
    for line in lines:
        if line[:1] == b'#':
            raw = line
            continue
        s = line.lstrip()
        if header:
            if s.startswith(b'EndHeader'):
                header = False
            continue
        if s.startswith(b'Stack,'):
            if cur is None or tid_b not in line:
                continue
            p = line.split(b',', 5)
            if len(p) < 6 or int(p[2]) != tid or int(p[1]) != cur[0]:
                continue
            key = p[4].strip() + b'|' + p[5].strip()
            i = fidx.get(key)
            if i is None:
                i = fidx[key] = len(frames)
                a, _, t = key.decode('utf-8', 'replace').partition('|')
                frames.append(f'{int(a, 16):x}|{t}')
            if int(p[3]) == 1:
                cur[2] = [i]
            else:
                cur[2].append(i)
            continue
        if s.startswith(b'SampledProfile,'):
            cur = None
            if tid_b not in line:
                continue
            p = [x.strip() for x in line.split(b',')]
            if int(p[3]) != tid:
                continue
            m = RAW.match(raw) if raw else None
            key = p[4] + b'|' + (p[7] if len(p) > 7 else b'?')
            i = fidx.get(key)
            if i is None:
                i = fidx[key] = len(frames)
                a, _, t = key.decode('utf-8', 'replace').partition('|')
                frames.append(f'{int(a, 16):x}|{t}')
            cur = [int(p[1]), int(m.group(2), 16) if m else None, [i]]
            samples.append(cur)
            if pid is None:
                pid = etwlib.split_proc(p[2].decode('utf-8', 'replace'))[1]
            continue
        if s.startswith(b'CSwitch,') and tid_b in line:
            p = [x.strip() for x in line.split(b',')]
            if len(p) > 10:
                if p[3] == tid_b:
                    cswitch.append([int(p[1]), 'in'])
                elif p[9] == tid_b:
                    cswitch.append([int(p[1]), 'out'])
            continue
        if s.startswith(IMAGE):
            p = next(csv.reader([s.decode('utf-8', 'replace').strip()], skipinitialspace=True))
            p = [x.strip() for x in p]
            q = etwlib.split_proc(p[2])[1]
            b, e = etwlib.num(p[3]), etwlib.num(p[4])
            if b is None or e is None:
                continue
            k = (q, b, e)
            if k not in seen:
                seen.add(k)
                images.append([q, b, e, os.path.basename(p[8].strip('"')).lower() if len(p) > 8 else '?', etwlib.num(p[6], None)])
            continue
        if s.startswith(b'BeginHeader'):
            header = True
    return {'tid': tid, 'pid': pid, 'images': [i[1:] for i in images if i[0] in (pid, 0, 4)], 'frames': frames,
            'samples': samples, 'cswitch': cswitch}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--dump', required=True)
    ap.add_argument('--tid', type=int, required=True)
    ap.add_argument('--out', required=True)
    o = ap.parse_args(argv)
    with open(o.dump, 'rb', buffering=1 << 22) as fh:
        d = extract(fh, o.tid)
    with gzip.open(o.out + '.tmp', 'wt', encoding='utf-8') as fh:
        json.dump(d, fh, separators=(',', ':'))
    os.replace(o.out + '.tmp', o.out)
    print(f'tid {o.tid}: {len(d["samples"])} samples, {len(d["frames"])} distinct frames, {len(d["images"])} images, {len(d["cswitch"])} switches -> {o.out}')
    return 0 if d['samples'] else 3


if __name__ == '__main__':
    sys.exit(main())
