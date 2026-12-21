"""make_low_clouds_miz.py (2026-12-21): census_germany_low.miz (F-16C at 450 m, clear sky) with the cloud layer of heavy_germany_f4.miz.
  py -3 -I make_low_clouds_miz.py <census_germany_low.miz> <heavy_germany_f4.miz> <dst.miz>
Only the "clouds" block of the mission's weather changes; every other byte and file is copied. The sources are read only."""
import re
import sys
import zipfile

BLOCK = re.compile(r'\["clouds"\] =\s*\{[^{}]*\}')


def clouds(text):
    m = BLOCK.findall(text)
    if len(m) != 1:
        raise SystemExit('%d "clouds" blocks, one wanted' % len(m))
    return m[0]


def main(src, sky, dst):
    with zipfile.ZipFile(sky) as z:
        new = clouds(z.read('mission').decode('utf-8'))
    if '["preset"]' not in new:
        raise SystemExit('the sky has no cloud preset')
    with zipfile.ZipFile(src) as z, zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED) as o:
        for i in z.infolist():
            b = z.read(i)
            if i.filename == 'mission':
                t = b.decode('utf-8')
                b = t.replace(clouds(t), new).encode('utf-8')
            o.writestr(i, b)
    print(re.sub(r'\s+', ' ', new))


if __name__ == '__main__':
    main(*sys.argv[1:4])
