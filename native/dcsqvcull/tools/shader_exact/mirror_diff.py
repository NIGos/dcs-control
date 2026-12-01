# Compares screenshots of DCS's paused desktop mirror taken in blocks with the exact shader fixes off and on
# (files NN_<config>_<k>.png, block NN in flight order). A paused frame still changes from frame to frame (projection
# jitter, DLSS accumulation, moving clouds), so the OFF-vs-OFF figures are the floor the ON-vs-OFF ones are read
# against. For each frame of the second block the closest frame of the first block is used.
#   mirror_diff.py <folder> <blockA:blockB> [...]
import glob, os, sys
import numpy as np
from PIL import Image


def main():
    folder = sys.argv[1]
    im = {os.path.basename(f): np.asarray(Image.open(f).convert('RGB'), dtype=np.int16) for f in sorted(glob.glob(os.path.join(folder, '*.png')))}
    names = list(im)

    def block(i):
        return [n for n in names if n.startswith('%02d_' % i)]

    for pair in sys.argv[2:]:
        a, b = (int(x) for x in pair.split(':'))
        res = []
        for x in block(b):
            res.append(min(((np.abs(im[x] - im[y]).max(axis=2) > 0).mean(), np.abs(im[x] - im[y]).mean(), int(np.abs(im[x] - im[y]).max()))
                           for y in block(a)))
        la, lb = block(a)[0].split('_')[1], block(b)[0].split('_')[1]
        print('block %d (%s) vs block %d (%s): %.3f %% of pixels differ, mean |diff| %.4f levels, max %d'
              % (b, lb, a, la, 100 * np.mean([r[0] for r in res]), np.mean([r[1] for r in res]), max(r[2] for r in res)))


main()
