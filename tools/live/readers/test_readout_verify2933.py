"""Synthetic test of readout_verify2933.py (no flight): a fake verify start with the lines as r10/integ writes them, then one
broken copy per check (each must FAIL its own row and the verdict), the --early watchdog and --check-source.
  py -3 -I test_readout_verify2933.py"""
import contextlib, datetime as dt, io, json, os, shutil, subprocess, sys, tempfile

os.environ['DCSC_DCS_VERSION'] = '2.9.33.31054'  # the fixtures are of 2.9.33
os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_verify2933 as rv  # noqa: E402

DAY = dt.datetime(2026, 12, 10)
T0 = 14 * 3600
fails = passes = 0

DCS = [
    '2026-12-10 13:58:01.000 INFO    APP (Main): DCS/2.9.33.31054 (x86_64; MT; Windows NT 10.0.26300)',
    '2026-12-10 13:58:40.000 INFO    Dispatcher (Main): loadMission E:\\x\\census_f4_germany_f2.miz',
    '2026-12-10 13:59:10.000 INFO    Dispatcher (Main): loadMission Done: Control passed to the player',
    '2026-12-10 13:59:20.000 INFO    DcsQvCull (Main): rig autostart: flying (model time 1.2 s)',
    '2026-12-10 14:08:00.000 INFO    EDCORE (Main): === Log closed.',
]
QV = [
    (-90, 'reloc: GraphicsCore.dll is not the analysed build (0x6b127c00, analysed 0x6a1b2c3d): 412 locations, 400 unchanged, 12 relocated, 0 not found'),
    (-90, 'reloc: Visualizer.dll is the analysed build (0x6b127d20): 88 recorded locations used as is'),
    (-89, 'audio: hooks in (ed_sound.dll 0x6b127b3f, the analysed build)'),
    (-88, 'gbuffer inst: ready (SceneRenderable observer on gb_count\'s hook; selection mirror verified)'),
    (-88, 'shadow texture skip: installed (ModelMaterialMT slot 5; texture sets no shadow pass reads are skipped, masks from shadow inst\'s compile of each shader\'s key)'),
    (-80, 'cockpit mask: xrEndFrame hooked (-> RuntimeA): masks committed with DCS\'s displayTime'),
    (-40, 'shadow batching: ready (cascade execute and caster hooks, DX11Renderer instanced draw; group base passed to slot 5\'s copy, [item+0xd4] untouched)'),
    (-40, 'gbuffer recorder: ready (scope 0x10055: executions by ordinal bits 0-15, A2C bit 16; 16 workers)'),
    (-39, 'cascade cache: ready (GraphicsCore SceneRender slot 1 and the cascade execute; static items: 1)'),
    (-30, 'shadow texture skip: shader 0000012345678000 (model/def_material.fx/7): 6 parameters, 4 read by the shadow passes of our compile [a], not read: b c; key 7'),
    (-29, 'shadow texture skip: shader 0000012345679000: no compile; its texture sets are kept (key 9)'),
    (20, '==== suite start ===='),
    (30, '  frame start: OpenXR dispatch hooked: xrWaitFrame xrBeginFrame xrEndFrame'),
    (60, '-- render passes, GPU time'),
    (90, '==== suite finished ===='),
]
QV += [(s, f'perf: fps=72.0 frame=13.9 ms') for s in range(-60, 400, 10)]
CPU = ['event=init version=0.7.5 sound=1 mode=on max_hz=90 cull_div=2 safe_margin_m=50 log_interval_s=10 pacer=on terrain=deferred route=deferred zlib=on',
       'event=terrain_init flat_hash@0x15870(ins=0x105f0,by=content)',
       'event=route_init fast_route@0xa1600(by=content)',
       'event=interval frames=600 terr_calls=0 terr_core=0.00% terr_hits=0 terr_rebuilds=0/0 route_calls=0 route_core=0.00%',
       'event=interval frames=600 terr_calls=5123 terr_core=1.20% terr_hits=4000 terr_rebuilds=2/9 route_calls=88 route_core=0.10%']
OLD_CPU = ['event=init version=0.7.4 sound=1 mode=on terrain=skip(build) route=skip(build) zlib=on',
           'event=interval frames=600 terr_calls=0 terr_core=0.00%']


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2500:] if detail else ''))


def ts(s):
    s = s % 86400
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def write(d, rel, data):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(data if isinstance(data, str) else json.dumps(data))
    return p


def make(root, dcs=None, qv=None, cpu=None, meta=None, rj=None, marks=None, name='verify2933_verify_1210-1400_off'):
    rig = os.path.join(root, 'rig'); d = os.path.join(rig, name); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', rj or {'run': name, 'started': iso(T0 - 160)})
    mk = marks if marks is not None else [(T0 + 10, 'verify start'), (T0 + 15, 'suite'), (T0 + 300, 'end')]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in mk))
    write(d, 'dcs.log', '\n'.join(DCS if dcs is None else dcs) + '\n')
    write(d, 'DcsQvCull.log', ''.join(f'{ts(T0 + s)} {x}\n' for s, x in sorted(QV if qv is None else qv, key=lambda z: z[0])))
    if cpu is not False:
        write(d, 'DcsCpuOpt.log', '\n'.join(OLD_CPU + (CPU if cpu is None else cpu)) + '\n')
        write(d, 'DcsCpuOpt.copy.json', meta or {'writtenThisStart': True, 'started': iso(T0 - 160), 'lastWrite': iso(T0 + 400)})
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        print(f'{DAY + dt.timedelta(seconds=T0 + 325):%Y-%m-%d %H:%M:%S} {name} DCS closed normally', file=fh)
    return d


def read(root, proof=False):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = rv.main(['--run', root, '--dcs-logs', os.path.join(root, 'nologs')] + (['--proof'] if proof else []))
    j = json.load(open(os.path.join(root, 'readout-verify2933.json'), encoding='utf-8'))
    return rc, j, open(os.path.join(root, 'readout-verify2933.md'), encoding='utf-8').read()


def case(tmp, tag, row, want_row='FAIL', want='FAIL', proof=False, **kw):
    root = os.path.join(tmp, tag); os.makedirs(root)
    make(root, **kw)
    rc, j, md = read(root, proof)
    got = j['rows'].get(row, ['-'])[0] if row else None
    ok = rc == 0 and j['verdict'] == want and (row is None or got == want_row) and (want != 'FAIL' or row in j['failing'])
    check(ok, f'{tag}: {row or "all"} {want_row if row else ""} -> verdict {want}', md)
    return j, md


def without(rx):
    return [(s, x) for s, x in QV if rx not in x]


def main():
    tmp = tempfile.mkdtemp(prefix='verify2933-')
    try:
        j, md = case(tmp, 'good', None, want='PASS')
        check(all(v[0] == 'PASS' for v in j['rows'].values()) and len(j['rows']) == len(rv.ROWS), 'good: every row PASS', md)
        check('kept" lines 1' in md and 'pass flush not exercised' in md, 'good: kept-masks and pass-flush notes reported', md)
        # dcs.log rows
        case(tmp, 'v2932', 'dcs_version', dcs=[DCS[0].replace('2.9.33.31054', '2.9.32.30490')] + DCS[1:])
        case(tmp, 'wrongmis', 'mission', dcs=[DCS[0], DCS[1].replace('census_f4_germany_f2', 'heavy_germany_f4')] + DCS[2:])
        case(tmp, 'nodone', 'mission_done', dcs=[DCS[0], DCS[1], DCS[3], DCS[4]])
        case(tmp, 'nofly', 'flying', dcs=DCS[:3] + DCS[4:])
        # DcsQvCull.log rows
        case(tmp, 'nofs', 'frame_start', qv=without('frame start: OpenXR dispatch hooked'))
        case(tmp, 'nocm', 'cockpit_mask', qv=without('cockpit mask: xrEndFrame hooked'))
        case(tmp, 'visbad', 'vis_analysed', qv=QV + [(31, '  frame start: Visualizer.dll is not an analysed build; OpenXR calls not timed')])
        case(tmp, 'rva', 'analysed_rva', qv=QV + [(61, '  gpu pass timing: OpenXR vt[3] is Visualizer+0x1234, not this build\'s analysed RVA (0x5678); not hooked')])
        case(tmp, 'rvapf', 'analysed_rva', qv=QV + [(61, '  pass flush: OpenXR vt[3] is Visualizer+0x1234, not this build\'s analysed RVA (0x5678)')])
        case(tmp, 'nogpt', 'analysed_rva', qv=without('-- render passes, GPU time'))
        case(tmp, 'suiteab', 'suite', qv=without('==== suite finished') + [(90, '==== suite aborted ====')])
        case(tmp, 'nocc', 'cascade_cache', qv=without('cascade cache: ready'))
        case(tmp, 'ccun', 'cascade_cache', qv=QV + [(-38, 'cascade cache: GraphicsCore.dll is not the analysed build (SceneRender slot 1 / parseShadowMap); unavailable')])
        case(tmp, 'gbdesc', 'gbuffer_rec', qv=QV + [(-38, 'gbuffer recorder: cockpit executions need the collection descriptors (GraphicsCore\'s collection descriptors differ from R24\'s); off')])
        case(tmp, 'gbdis', 'gbuffer_rec', qv=QV + [(100, 'gbuffer recorder: disabled for this session (draw mismatch)')])
        case(tmp, 'gbun', 'gbuffer_rec', qv=without('gbuffer recorder: ready') + [(-40, 'gbuffer recorder: GraphicsCore not ready; unavailable')])
        case(tmp, 'nosb', 'shadow_batching', qv=without('shadow batching: ready'))
        case(tmp, 'nogi', 'gbuffer_inst', qv=without('gbuffer inst: ready'))
        case(tmp, 'stnone', 'shadow_tex', qv=without('shadow texture skip: installed'))
        case(tmp, 'stzero', 'shadow_tex', qv=[(s, x.replace('4 read by', '0 read by')) for s, x in QV])
        case(tmp, 'stskip', 'shadow_tex', qv=QV + [(-87, 'shadow texture skip: ModelMaterialMT slot 5 does not match this build; skipped')])
        case(tmp, 'audio32', 'audio', qv=[(s, x.replace('0x6b127b3f', '0x6a0f1e2d')) for s, x in QV])
        case(tmp, 'relocnf', 'reloc', qv=[(s, x.replace('0 not found', '2 not found')) for s, x in QV])
        case(tmp, 'relocmiss', 'reloc', qv=QV + [(-91, 'reloc: Scene.dll not found (module not loaded); hooks that need it stay off')])
        case(tmp, 'relocnone', 'reloc', qv=without('reloc: '))
        # CPU Opt rows
        case(tmp, 'nocpu', 'cpu_init', cpu=False)
        case(tmp, 'cpustale', 'cpu_init', meta={'writtenThisStart': False, 'started': iso(T0 - 160), 'lastWrite': iso(T0 - 9000)})
        case(tmp, 'cpunometa', 'cpu_init', meta={'lastWrite': iso(T0)})
        case(tmp, 'terrskip', 'cpu_terrain', cpu=[CPU[0], CPU[2], CPU[4]])
        case(tmp, 'terrbuild', 'cpu_terrain', cpu=[CPU[0].replace('terrain=deferred', 'terrain=flat_hash@0x15870(ins=0x105f0,by=build_2.9.32[0x1])'), CPU[2], CPU[4]])
        j, md = case(tmp, 'terrinit', None, want='PASS', cpu=[CPU[0].replace('terrain=deferred', 'terrain=flat_hash@0x15870(ins=0x105f0,by=content)')
                                                              .replace('route=deferred', 'route=fast_route@0xa1600(by=content)'), CPU[4]])
        case(tmp, 'routeerr', 'cpu_route', cpu=[CPU[0], CPU[1], 'event=route_init err(pattern)', CPU[4]])
        # cpu_terr_calls (AMENDED 2026-12-10): census = counter lines present; proof mode = terr_calls > 0
        j, md = case(tmp, 'terr0', 'cpu_terr_calls', want_row='PASS', want='PASS', cpu=CPU[:4])
        check('0 calls expected' in j['rows']['cpu_terr_calls'][1] and 'mission file not read' in j['rows']['cpu_terr_calls'][1],
              'terr0: census rule, unread .miz said', md)
        case(tmp, 'noterr', 'cpu_terr_calls', cpu=CPU[:3] + ['event=interval frames=600 route_calls=0 route_core=0.00%'])
        pdcs = [DCS[0], DCS[1].replace('census_f4_germany_f2.miz', rv.PROOF_MISSION)] + DCS[2:]
        no_suite = [(s, x) for s, x in QV if not any(t in x for t in ('frame start:', 'render passes', 'suite', 'cascade cache', 'gbuffer', 'shadow'))]
        j, md = case(tmp, 'proofpos', None, want='PASS', dcs=pdcs, qv=no_suite)
        check(j.get('proof') is True and 'proof mode' in j['rows']['cpu_terr_calls'][1] and 'REPORT FAIL' in md,
              'proofpos: proof by mission name, suite rows REPORT', md)
        case(tmp, 'proof0', 'cpu_terr_calls', dcs=pdcs, cpu=CPU[:4])
        case(tmp, 'proofflag', 'mission', proof=True)                       # --proof on the census mission
        case(tmp, 'proofflag0', 'cpu_terr_calls', proof=True, cpu=CPU[:4], dcs=pdcs)
        # a census-named .miz that destroys map objects: proof rule by content
        mz = os.path.join(tmp, 'miz', 'census_f4_germany_f2.miz'); os.makedirs(os.path.dirname(mz))
        import zipfile
        with zipfile.ZipFile(mz, 'w') as z:
            z.writestr('mission', 'mission = { ["trig"] = { ["actions"] = { [1] = "a_scenery_destruction_zone(312, 100);" } } }')
        sdcs = [DCS[0], f'2026-12-10 13:58:40.000 INFO    Dispatcher (Main): loadMission {mz}'] + DCS[2:]
        j, md = case(tmp, 'scen0', 'cpu_terr_calls', dcs=sdcs, cpu=CPU[:4])
        check('scenery destruction / removal action' in j['rows']['cpu_terr_calls'][1], 'scen0: proof by .miz content', md)
        with zipfile.ZipFile(mz, 'w') as z:
            z.writestr('mission', 'mission = { ["trig"] = { ["actions"] = { [1] = "a_activate_group(60);" } } }')
        j, md = case(tmp, 'noscen0', 'cpu_terr_calls', want_row='PASS', want='PASS', dcs=sdcs, cpu=CPU[:4])
        check('no scenery destruction / removal in the mission' in j['rows']['cpu_terr_calls'][1], 'noscen0: census rule, .miz read', md)
        # --item / --arm-name select the arm and name the files
        root = os.path.join(tmp, 'itemarm'); os.makedirs(root)
        make(root, dcs=pdcs, cpu=CPU, name='terrproof_proof_1210-1400_off')
        with contextlib.redirect_stdout(io.StringIO()):
            rc = rv.main(['--run', root, '--dcs-logs', os.path.join(root, 'nologs'), '--proof', '--item', 'terrproof', '--arm-name', 'proof'])
        jj = json.load(open(os.path.join(root, 'readout-terrproof.json'), encoding='utf-8'))
        check(rc == 0 and jj['verdict'] == 'PASS' and jj['item'] == 'terrproof', '--item terrproof --arm-name proof: PASS', json.dumps(jj)[:2000])
        # exit
        case(tmp, 'rigerr', 'exit', rj={'run': 'x', 'started': iso(T0 - 160), 'error': 'DCS crashed (DCS.exe gone)'})
        # no arm
        root = os.path.join(tmp, 'empty'); os.makedirs(os.path.join(root, 'rig'))
        rc, j, md = read(root)
        check(j['verdict'] == 'NO DATA', 'empty round: NO DATA', md)
        # --early
        for tag, kw, want in (('egood', {}, 0), ('e2932', {'dcs': [DCS[0].replace('2.9.33.31054', '2.9.32.30490')] + DCS[1:]}, 3),
                              ('evis', {'qv': QV + [(-79, 'cockpit mask: Visualizer.dll is not an analysed build; frames committed late')]}, 3),
                              ('eaudio', {'qv': [(s, x.replace('0x6b127b3f', '0x6a0f1e2d')) for s, x in QV]}, 3),
                              ('epre', {'qv': [(s, x) for s, x in QV if s < 25 and 'cascade' not in x]}, 0)):
            root = os.path.join(tmp, tag); os.makedirs(root)
            d = make(root, name='early', marks=[(T0 + 10, 'verify start'), (T0 + 20, 'early-now')], **kw)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = rv.main(['--early', '--arm', d, '--item', 'verify2933', '--arm-name', 'verify'])
            check(rc == want, f'--early {tag}: exit {want}', out.getvalue())
        # a source file cut into parts: x.h and x/*.inc, on disk and at a commit
        src = os.path.join(tmp, 'src'); os.makedirs(os.path.join(src, 'a', 'x', 'deep'))
        for n, t in (('a/x.h', 'head text'), ('a/x/part.inc', 'part text'), ('a/x/deep/more.inc', 'deep text'), ('a/xy.h', 'another file')):
            with open(os.path.join(src, *n.split('/')), 'w') as h:
                h.write(t)
        def git(*a):
            return subprocess.run(['git', '-C', src, '-c', 'user.name=test', '-c', 'user.email=test@example.invalid', '-c', 'core.hooksPath=none', *a], capture_output=True, text=True, check=True).stdout.strip()
        git('init', '-q'); git('add', '.'); git('commit', '-qm', 'one'); one = git('rev-parse', 'HEAD')
        on_disk, at_one = rv.source_text(src, 'a/x.h'), rv.source_text(src, 'a/x.h', one)
        check(all(w in t for t in (on_disk, at_one) for w in ('head text', 'part text', 'deep text')), 'source: a file and its parts', repr((on_disk, at_one)))
        check('another file' not in on_disk + at_one, 'source: no other file')
        shutil.rmtree(os.path.join(src, 'a', 'x'))
        check('part text' in rv.source_text(src, 'a/x.h', one) and 'part text' not in rv.source_text(src, 'a/x.h'), 'source: a commit is read as it was, not as the checkout is')
        check(rv.source_text(src, 'a/gone.h') is None and rv.source_text(src, 'a/gone.h', one) is None and rv.source_text(src, 'a/x.h', 'f' * 40) is None,
              'source: no file, or no such commit, is no text')
        here = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
        if os.path.exists(os.path.join(here, 'native', 'dcsqvcull')):   # not in the working folder of the flights
            import readout_verify_r12 as r12
            miss = [(k, s) for k, s, _, ok in r12.check_source(here) if not ok]
            check([k for k, _ in miss] == ['analysed_rva'], 'source: the literals of the verify flight are in this checkout, in the parts too', repr(miss))
        # --check-source against the r10 checkout (skipped when it is not on this machine)
        if os.path.isdir(rv.REPO_DEFAULT):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                rc = rv.main(['--check-source'])
            check(rc == 0, '--check-source: every literal in r10-integ', out.getvalue())
            bad = os.path.join(tmp, 'norepo')
            with contextlib.redirect_stdout(io.StringIO()):
                rc = rv.main(['--check-source', '--repo', bad])
            check(rc == 1, '--check-source on a missing repo: exit 1')
        else:
            print('SKIP --check-source (r10-integ not on this machine)')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f'\n{passes} passed, {fails} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
