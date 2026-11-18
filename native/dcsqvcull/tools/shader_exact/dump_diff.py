# Compares paused frame dumps ([Perception] CockpitTrueIpdFrameDump, 24-bit BMP per view and frame) taken with the
# exact shader fixes OFF and ON. A paused DCS still jitters the projection and DLSS accumulates over frames, so two
# OFF dumps are not byte-identical either: for each view the ON-vs-OFF difference is reported next to the OFF-vs-OFF
# one (the floor). For every frame of dump B the closest frame of dump A is taken (same view).
#   dump_diff.py <dump folder A> <dump folder B> [...more pairs as A B]
# Per view: frames, byte-identical matches, and for the closest match the share of pixels that differ, the mean and
# the largest absolute difference (8-bit levels).
import os, re, sys
import numpy as np
from PIL import Image


def load(folder):
    views = {}
    for f in sorted(os.listdir(folder)):
        m = re.search(r'v(?:iew)?_?(\d).*\.bmp$', f, re.I)
        if not m:
            continue
        views.setdefault(int(m.group(1)), []).append(np.asarray(Image.open(os.path.join(folder, f)).convert('RGB'), dtype=np.int16))
    return views


def compare(a, b):
    out = {}
    for v in sorted(set(a) & set(b)):
        ident = 0
        share, mean, mx = [], [], []
        for fb in b[v]:
            best = None
            for fa in a[v]:
                if fa.shape != fb.shape:
                    continue
                d = np.abs(fa - fb)
                key = (int(d.sum()), float((d.max(axis=2) > 0).mean()), float(d.mean()), int(d.max()))
                if best is None or key < best:
                    best = key
            if best is None:
                continue
            if best[0] == 0:
                ident += 1
            share.append(best[1]); mean.append(best[2]); mx.append(best[3])
        out[v] = (len(b[v]), ident, float(np.mean(share)) if share else float('nan'), float(np.mean(mean)) if mean else float('nan'), max(mx) if mx else -1)
    return out


def main():
    args = sys.argv[1:]
    for i in range(0, len(args) - 1, 2):
        a, b = load(args[i]), load(args[i + 1])
        print('%s  vs  %s' % (os.path.basename(args[i]), os.path.basename(args[i + 1])))
        for v, (n, ident, share, mean, mx) in compare(a, b).items():
            print('  view %d: %d frames, %d byte-identical to a frame of the other dump; closest match: %.4f %% of pixels differ, mean |diff| %.5f, max %d'
                  % (v, n, ident, 100 * share, mean, mx))


main()
