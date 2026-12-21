#!/usr/bin/env python
r"""fg_flow_input.py: OFXR 0260/0261 on real captures: the generated frame with and without `[ofxr] flow_input_fill` or
`flow_input_srgb`, against the true middle frame.

A capture of what reached the headset holds real frames R0 R1 R2 at even steps. The bench composes R0 and R2 halfway and
compares with R1, turned by the two poses into R2's camera (as the layer composes). Its step is twice the flight's.

  py -3 -I fg_flow_input.py prepare <work folder> [--backend nvidia|fidelityfx-gpu] [--keys 0,64] [--dim 1,16,64]
                                    [--per 2] [--size 2118x1906] <capture folder> ...
  artifacts\native\ofxr-djules75\xrfg_flow_input_tests.exe <work folder>\list.txt      (runs on the card: not while the
                                    pilot is at the PC. On WARP the FidelityFX flow is zero, even for a plain shift of
                                    8 pixels: --backend fidelityfx composes a blend and measures nothing.)
  py -3 -I fg_flow_input.py score <work folder>
  py -3 -I fg_flow_input.py contrast <work folder>       (no GPU: the 8x8 blocks with content that reach the engine flat)

--keys: fg_quality bits per run (64 flow_input_fill, NVIDIA; 128 flow_input_srgb, FidelityFX). --dim n: the frames at 1/n of
their light (dusk, night; a stand-in where no dark capture exists). Errors: mean absolute RGB difference in 8-bit codes.
  image: where R1 covers R2's view.  edge: the 96 pixels inside the border of what R0 covers.  uncovered: beyond it.
  detail: image, over the pixels whose truth differs from the plain blend's by more than 2 codes (what the flow must solve)."""
import argparse, glob, json, math, os, re, sys
import numpy as np


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def matrix(q):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w)
    x, y, z, w = x / n, y / n, z / n, w / n
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def angle(a, b):
    return math.degrees(2 * math.acos(min(1.0, abs(sum(i * j for i, j in zip(a, b))))))


def source_map(target_q, source_q, tangents, w, h):
    """The source pixel coordinates (texel centres at whole numbers) under each target pixel, and where they are inside."""
    left, right, up, down = tangents
    x = left + (np.arange(w) + 0.5) / w * (right - left)
    y = up + (np.arange(h) + 0.5) / h * (down - up)
    inverse = (-source_q[0], -source_q[1], -source_q[2], source_q[3])
    m = matrix(quat_mul(inverse, target_q))
    gx, gy = np.meshgrid(x, y)
    rx, ry, rz = (m[i, 0] * gx + m[i, 1] * gy - m[i, 2] for i in range(3))
    sx = (rx / -rz - left) / (right - left) * w - 0.5
    sy = (ry / -rz - up) / (down - up) * h - 0.5
    return sx, sy, (sx >= 0) & (sy >= 0) & (sx <= w - 1) & (sy <= h - 1)


def sample(image, sx, sy):
    h, w = image.shape[:2]
    x0 = np.clip(np.floor(sx).astype(int), 0, w - 2)
    y0 = np.clip(np.floor(sy).astype(int), 0, h - 2)
    fx, fy = np.clip(sx - x0, 0, 1)[..., None], np.clip(sy - y0, 0, 1)[..., None]
    p = image.astype(np.float32)
    return ((p[y0, x0] * (1 - fx) + p[y0, x0 + 1] * fx) * (1 - fy) + (p[y0 + 1, x0] * (1 - fx) + p[y0 + 1, x0 + 1] * fx) * fy)


def inside_distance(sx, sy, w, h):
    return np.minimum(np.minimum(sx, sy), np.minimum(w - 1 - sx, h - 1 - sy))


def load(path, w, h):
    return np.fromfile(path, np.uint8).reshape(h, w, 4)


def dimmed(image, n):
    if n == 1:
        return image
    c = np.arange(256) / 255.0
    light = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4) / n
    code = np.where(light <= 0.0031308, light * 12.92, 1.055 * np.maximum(light, 1e-9) ** (1 / 2.4) - 0.055)
    out = np.round(code * 255).astype(np.uint8)[image]
    out[..., 3] = image[..., 3]
    return out


def real_frames(folder):
    """The capture's real frames in order: (displayTime, the projection view with the largest image)."""
    subs = [json.loads(line) for line in open(os.path.join(folder, 'capture.jsonl'), encoding='utf-8') if line.strip()]
    subs = [s for s in subs if 'layers' in s]
    kinds = {}
    logs = glob.glob(os.path.join(os.path.dirname(os.path.dirname(folder)), 'ofxr-bridge-flight-*.log'))
    if len(logs) == 1:
        rx = re.compile(r' op=presenter_submission result=-?\d+ .* b=(\d+) c=(\d+)')
        for line in open(logs[0], errors='replace'):
            m = rx.search(line) if ' op=presenter_submission ' in line else None
            if m:
                kinds[int(m.group(1))] = int(m.group(2))
    out = []
    for s in subs:
        views = [v for l in s['layers'] if l['type'] == 'projection' for v in l['views'] if v.get('file')]
        if views and kinds.get(s['displayTime']) == 1:
            v = max(views, key=lambda v: v['w'] * v['h'])
            path = os.path.join(folder, v['file'])
            if os.path.exists(path) and os.path.getsize(path) == v['w'] * v['h'] * 4:
                out.append((s['displayTime'], v, path))
    return out


def tangents_of(v, cut):
    t = [math.tan(a) for a in v['fov']]
    rx, ry, rw, rh = v['rect']
    x0, y0 = v['cropOffset'][0] - rx + cut[0], v['cropOffset'][1] - ry + cut[1]
    return (t[0] + x0 / rw * (t[1] - t[0]), t[0] + (x0 + cut[2]) / rw * (t[1] - t[0]),
            t[2] + y0 / rh * (t[3] - t[2]), t[2] + (y0 + cut[3]) / rh * (t[3] - t[2]))


def prepare(a):
    os.makedirs(a.work, exist_ok=True)
    lines, plan = [], []
    for folder in (f for g in a.captures for f in sorted(glob.glob(g))):
        frames, found = real_frames(folder), []
        for i in range(len(frames) - 2):
            (t0, v0, _), (t1, v1, _), (t2, v2, _) = frames[i:i + 3]
            s1, s2 = angle(v0['pose'][3:], v1['pose'][3:]), angle(v1['pose'][3:], v2['pose'][3:])
            same = all(v['w'] == v0['w'] and v['h'] == v0['h'] and v['cropOffset'] == v0['cropOffset'] for v in (v1, v2))
            if same and abs((t1 - t0) - (t2 - t1)) < 0.03 * (t1 - t0) and abs(s1 - s2) <= 0.12 * max(s1, s2) + 0.01:
                found.append((i, s1))
        found.sort(key=lambda f: -f[1])  # the fastest turns first (a still head: any)
        picks = found[:a.per] if found and found[0][1] > 0.2 else found[::max(1, len(found) // a.per)][:a.per]
        print('%s: %d real frames, %d triplets, taken %s' % (folder, len(frames), len(found), ['%d (%.2f deg)' % p for p in picks]))
        for i, step in picks:
            views, paths = [f[1] for f in frames[i:i + 3]], [f[2] for f in frames[i:i + 3]]
            w0, h0 = views[0]['w'], views[0]['h']
            w, h = (min(w0, int(a.size.split('x')[0])) & ~1, min(h0, int(a.size.split('x')[1])) & ~1) if a.size else (w0 & ~1, h0 & ~1)
            cut = ((w0 - w) // 2, (h0 - h) // 2, w, h)
            images = [load(p, w0, h0)[cut[1]:cut[1] + h, cut[0]:cut[0] + w] for p in paths]
            tangents = tangents_of(views[2], cut)
            for dim in a.dim:
                name = 't%03d' % len(plan)
                files = [os.path.abspath(os.path.join(a.work, name + s + '.rgba')).replace('\\', '/') for s in ('_r0', '_r1', '_r2')]
                for image, path in zip(images, files):
                    dimmed(image, dim).tofile(path)
                q = [v['pose'][3:] for v in views]
                outs = {}
                for key in a.keys:
                    outs[key] = os.path.abspath(os.path.join(a.work, '%s_k%d.rgba' % (name, key))).replace('\\', '/')
                    camera = lambda k: ' '.join('%.9g' % x for x in list(tangents) + list(q[k]))
                    lines.append('%s %d %d %d srgb %s %s "%s" "%s" "%s"' % (a.backend, key, w, h, camera(2), camera(0), files[0], files[2], outs[key]))
                plan.append({'capture': folder, 'at': i, 'step': step, 'dim': dim, 'w': w, 'h': h, 'tangents': tangents, 'q': q, 'files': files, 'outs': outs})
    open(os.path.join(a.work, 'list.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')
    json.dump(plan, open(os.path.join(a.work, 'plan.json'), 'w'), indent=1)
    print('%d triplets, %d compositions: %s' % (len(plan), len(lines), os.path.join(a.work, 'list.txt')))


def contrast(a):
    """FidelityFX matches 8x8 blocks of an 8-bit luma. How many blocks of the frame that hold content (3 codes or more in
    the swapchain) have one single luma value, from linear light (flow_input_srgb=0) and from the encoded bytes (1)."""
    total = {}
    for p in json.load(open(os.path.join(a.work, 'plan.json'))):
        w, h = p['w'], p['h']
        c = load(p['files'][0], w, h)[:h // 8 * 8, :w // 8 * 8, :3] / 255.0
        blocks = lambda v: v.reshape(h // 8, 8, w // 8, -1).swapaxes(1, 2).reshape(h // 8, w // 8, -1)
        content = np.ptp(blocks(c), axis=2) >= 3 / 255
        row = []
        for x in (np.round(np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4) * 255) / 255, c):
            luma = blocks(np.round(x @ np.array([0.2126, 0.7152, 0.0722]) * 255))
            row.append(float((np.ptp(luma, axis=2) == 0)[content].mean()))
        total.setdefault(p['dim'], []).append(row)
    for dim, rows in total.items():
        print('1/%-3d %2d frames: flat blocks, linear %.3f, encoded %.3f' % ((dim, len(rows)) + tuple(np.mean(rows, axis=0))))


def score(a):
    plan, total = json.load(open(os.path.join(a.work, 'plan.json'))), {}
    zones = ('image', 'edge', 'uncovered', 'detail')
    for p in plan:
        w, h = p['w'], p['h']
        r0, r1, r2 = (load(f, w, h)[..., :3] for f in p['files'])
        sx, sy, inside = source_map(p['q'][2], p['q'][1], p['tangents'], w, h)
        truth = sample(r1, sx, sy)
        px, py, covered = source_map(p['q'][2], p['q'][0], p['tangents'], w, h)
        depth = inside_distance(px, py, w, h)
        blend = 0.5 * sample(r0, px, py) + 0.5 * r2
        masks = {'image': inside, 'edge': inside & covered & (depth < 96) if p['step'] > 0.2 else np.zeros_like(inside),
                 'uncovered': inside & ~covered,
                 'detail': inside & covered & (np.abs(blend - truth).mean(axis=2) > 2)}
        name = os.path.basename(p['capture'])
        run = os.path.basename(os.path.dirname(os.path.dirname(p['capture'])))
        for key, path in p['outs'].items():
            error = np.abs(load(path, w, h)[..., :3].astype(np.float32) - truth).mean(axis=2)
            row = [float(error[masks[z]].mean()) if masks[z].any() else float('nan') for z in zones]
            print('%-34s %-14s step %.2f deg 1/%-3d level %5.1f key %-4s ' % (run[:34], name[:14], p['step'], p['dim'], truth[inside].mean(), key) +
                  '  '.join('%s %6.3f' % z for z in zip(zones, row)))
            total.setdefault((p['dim'], key), []).append(row)
    print()
    for (dim, key), rows in sorted(total.items(), key=lambda t: (t[0][0], int(t[0][1]))):
        base = np.array(total[(dim, min((k for d, k in total if d == dim), key=int))])
        rows = np.array(rows)
        better = ['%d/%d' % (int((rows[:, i] < base[:, i] - 1e-9).sum()), int((~np.isnan(rows[:, i])).sum())) for i in range(4)]
        print('1/%-3d key %-4s mean of %2d: ' % (dim, key, len(rows)) + '  '.join('%s %6.3f (better in %s)' % (z, np.nanmean(rows[:, i]), better[i])
              if (~np.isnan(rows[:, i])).any() else '%s -' % z for i, z in enumerate(zones)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='do', required=True)
    p = sub.add_parser('prepare')
    p.add_argument('work')
    p.add_argument('captures', nargs='+')
    p.add_argument('--backend', default='fidelityfx', choices=['fidelityfx', 'fidelityfx-gpu', 'nvidia'])
    p.add_argument('--keys', type=lambda s: [int(x) for x in s.split(',')], default=[0, 128])
    p.add_argument('--dim', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    p.add_argument('--per', type=int, default=2)
    p.add_argument('--size', default='')
    for name in ('score', 'contrast'):
        sub.add_parser(name).add_argument('work')
    a = ap.parse_args()
    {'prepare': prepare, 'score': score, 'contrast': contrast}[a.do](a)


if __name__ == '__main__':
    main()
