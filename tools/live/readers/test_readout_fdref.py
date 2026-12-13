"""Test of readout_fdref.py on the real mask start (fg-diag runs\\20261209-1708, read only): a reference arm is built from its
small files (the mask lines dropped, [Perception] FarDepthOverlayMask=0 in a UTF-16 flown ini, as the rig writes it) in a temp
round; the fdpair read-out must accept it; a reference with the mask on must be refused; --early must ABORT on the mask line.
Skipped (exit 0) when the mask round is not on this machine.
  py -3 -I test_readout_fdref.py"""
import contextlib, io, json, os, re, shutil, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_fdref as rf  # noqa: E402

fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2500:] if detail else ''))


def make_ref(src, root, mask='0', drop_mask=True, name='fardepth_fdref_1210-1500_off'):
    d = os.path.join(root, 'rig', name); os.makedirs(d)
    for f in os.listdir(src):
        p = os.path.join(src, f)
        if not os.path.isfile(p) or os.path.getsize(p) > 64 << 20 or f.endswith('.png'):
            continue
        if f == 'DcsQvCull.log' and drop_mask:
            with open(p, encoding='utf-8', errors='replace') as fh, open(os.path.join(d, f), 'w', encoding='utf-8') as o:
                o.writelines(l for l in fh if 'far depth:' not in l)
        elif f == 'engine-ini-flown.ini':
            t = open(p, 'rb').read()
            t = t.decode('utf-16') if t[:2] in (b'\xff\xfe', b'\xfe\xff') else t.decode('utf-8-sig')
            t = re.sub(r'(?im)^(FarDepthOverlayMask\s*=\s*)\S+', r'\g<1>' + mask, t)
            open(os.path.join(d, f), 'w', encoding='utf-16').write(t)
        else:
            shutil.copy2(p, os.path.join(d, f))
    shutil.copy2(os.path.join(os.path.dirname(src), 'steps.log'), os.path.join(root, 'rig', 'steps.log'))
    return d


def run(args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = rf.main(args)
    return rc, out.getvalue()


def main():
    masks = rf.find(rf.MASK_RUN, 'fardepth')
    if not masks:
        print(f'SKIP: no mask start in {rf.MASK_RUN}'); return 0
    tmp = tempfile.mkdtemp(prefix='fdref-')
    try:
        root = os.path.join(tmp, 'good'); ref = make_ref(masks[0], root)
        rc, out = run(['--run', root])
        j = json.load(open(os.path.join(root, 'readout-fdref.json'), encoding='utf-8'))
        md = open(os.path.join(root, 'readout-refly-fardepth-fdpair.md'), encoding='utf-8').read()
        check(rc == 0 and j['refProblem'] == '' and j['verdict'] and 'ERROR' not in j['verdict'], f'good reference accepted ({j["verdict"]})', out + md)
        check('fdpair' in md and '## fdref' in md and 'reference check: valid' in md, 'fdpair notes + fdref section in the read-out', md)
        check(not os.path.exists(os.path.join(rf.MASK_RUN, 'readout-refly-fardepth-fdpair.md')), 'nothing written into the mask round')
        root = os.path.join(tmp, 'maskon'); make_ref(masks[0], root, mask='1', drop_mask=False)
        rc, out = run(['--run', root])
        j = json.load(open(os.path.join(root, 'readout-fdref.json'), encoding='utf-8'))
        check('not a reference' in j['refProblem'], 'mask-on reference refused', json.dumps(j))
        root = os.path.join(tmp, 'none'); os.makedirs(os.path.join(root, 'rig'))
        rc, out = run(['--run', root])
        j = json.load(open(os.path.join(root, 'readout-fdref.json'), encoding='utf-8'))
        check(j['verdict'] == 'NO DATA', 'no reference arm: NO DATA', json.dumps(j))
        for tag, drop, want in (('emask', False, 3), ('eok', True, None)):
            root = os.path.join(tmp, tag); d = make_ref(masks[0], root, name='early', drop_mask=drop)
            with open(os.path.join(d, 'marks.tsv'), 'a', encoding='utf-8') as fh:
                fh.write('2026-12-09T17:12:40.0000000+01:00\t0\tearly-now\n')
            rc, out = run(['--early', '--arm', d, '--item', 'fdref', '--arm-name', 'fdref'])
            if want is None:
                check('overlay mask on' not in out and rc in (0, 3), f'--early {tag}: the missing mask line is not a problem (exit {rc})', out)
            else:
                check(rc == want and 'not a reference' in out, f'--early {tag}: exit {want}', out)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f'\n{passes} passed, {fails} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
