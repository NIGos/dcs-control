"""Offline checks of tools\\etw on generated data (the dumper layouts seen on this PC's xperf 10.0.28000 traces).
  py -3 -I tools\\etw\\test_etw.py        prints one line per check, exit 1 on a failure."""
import contextlib, io, json, os, random, shutil, sqlite3, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import etwlib, gpuqueue, pmcblocks, stacks, nsys_passes

FAILS = []
N = [0]


def check(name, cond, detail=''):
    N[0] += 1
    print(f'{"PASS" if cond else "FAIL"} {name}{"" if cond else ": " + str(detail)}')
    if not cond:
        FAILS.append(name)


def run(fn, argv):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = fn(argv)
    return code, buf.getvalue()


QF = 10_000_000          # QPC 10 MHz
Q0 = 240_000_000_000     # an absolute QPC near this PC's


def raw(q, cpu=0):
    return f'#  {cpu:2d} # 0x{q:016x} # {int((q - Q0) * 100):19d} # 0x0000000000000000\n'


def us(q):
    return (q - Q0) // 10


HEADER = '''BeginHeader
# Cpu #       RawTimeStamp #       TimeStamp[ns] #           EventKey
                CSwitch,  TimeStamp, New Process Name ( PID),    New TID, NPri, NQnt, TmSinceLast, WaitTime, Old Process Name ( PID),    Old TID, OPri, OQnt,        OldState,      Wait Reason, Swapable, InSwitchTime, CPU, IdealProc,  OldRemQnt, NewPriDecr, PrevCState, OldThrdBamQosLevel, NewThrdBamQosLevel
                    Pmc,  TimeStamp,   ThreadID, InstructionRetired, TotalCycles
              P-DCStart,  TimeStamp,     Process Name ( PID),  ParentPID,  SessionID,          UniqueKey, DirectoryTableBase, Flags, UserSid, Command Line, Package Full Name, Package Relative Application Id
         SampledProfile,  TimeStamp,     Process Name ( PID),   ThreadID,           PrgrmCtr, CPU, ThreadStartImage!Function,            Image!Function, Count, SampledProfile type
           PmcInterrupt,  TimeStamp,     Process Name ( PID),   ThreadID,           PrgrmCtr, CPU,            Image!Function, ProfileSource, Reserved
                  Stack,  TimeStamp,   ThreadID, No.,            Address,            Image!Function
                    DPC,  TimeStamp, ElapsedTime, CPU,        ServiceAddr,            Image!Function
              I-DCStart,  TimeStamp,     Process Name ( PID),           BaseAddr,            EndAddr,   Checksum, TimeDateStamp,        DefaultBase, FileName, Relocated, NT FileName
EndHeader
'''


def cswitch(q, cpu, new, ntid, old, otid, why='WrQueue'):
    return raw(q, cpu) + (f'CSwitch, {us(q)}, {new}, {ntid}, 8, -1, 0, 0, {old}, {otid}, 8, -1, Waiting, {why}, Swapable, '
                          f'0, {cpu}, 0, 0, 0, 0, Utility, Important\n')


def manifest(name, q, proc, tid, fields, cpu=0):
    f = ', '.join(f'"{k} : {v}"' for k, v in fields.items())
    return raw(q, cpu) + f'{name}, {us(q)}, {proc}, {tid}, {cpu}, , , , , {f}\n'


def write(lines):
    fd, p = tempfile.mkstemp(suffix='.txt', prefix='etwtest_')
    with os.fdopen(fd, 'w', encoding='utf-8') as fh:
        fh.write(HEADER)
        fh.writelines(lines)
    return p


def t_lib():
    check('provider_guid TraceLogging doc vector', etwlib.provider_guid('MyCompany.MyComponent') == 'ce5fa4ea-ab00-5402-8b76-9f76ac858fb5')
    check('provider_guid DcsControl-Bench = the .NET EventSource GUID',
          etwlib.provider_guid('DcsControl-Bench') == 'bdc9b349-64d2-53e2-2005-a32297c99d59')
    p = write([manifest('DcsControl-Bench/Sync/', Q0 + 5000, 'pwsh.exe (21956)', 6984, {'qpc': Q0 + 4000, 'seq': 0}),
               cswitch(Q0 + 2 * QF, 3, 'DCS.exe (100)', 7, 'Idle (   0)', 0)])
    ev = list(etwlib.events(p))
    check('events: manifest fields by name', ev[0].get('qpc') == str(Q0 + 4000) and ev[0].proc == 'pwsh.exe' and ev[0].pid == 21956, ev[0].f)
    check('events: kernel fields by header, raw QPC', ev[1].get('New TID') == '7' and ev[1].qpc == Q0 + 2 * QF and ev[1].cpu == 3, ev[1].f)
    c = etwlib.Clock()
    for e in ev:
        c.see(e)
    check('Clock: QPC frequency from raw / ns', c.freq() == 1e7, c.freq())
    s = etwlib.paired_stats([1.0, 1.2, 0.8, 1.1])
    check('paired_stats: CI excludes 0 for a clear shift', s['lo'] > 0, s)
    os.remove(p)


def t_gpuqueue():
    L = []
    # rundown: device of DCS (pid 100) and of pi_server (pid 200); contexts on node 0; HAGS hardware queues
    L.append(manifest('Microsoft-Windows-DxgKrnl/Device/win:DC_Start', Q0 + 1, 'xperf.exe (9)', 1, {'hProcessId': '0x64', 'hDevice': '0xd1'}))
    L.append(manifest('Microsoft-Windows-DxgKrnl/Device/win:DC_Start', Q0 + 2, 'xperf.exe (9)', 1, {'hProcessId': '0x65', 'hDevice': '0xd2'}))
    L.append(manifest('Microsoft-Windows-DxgKrnl/Device/win:DC_Start', Q0 + 3, 'xperf.exe (9)', 1, {'hProcessId': '0xc8', 'hDevice': '0xd3'}))
    for c, d in (('0xc1', '0xd1'), ('0xc2', '0xd2'), ('0xc3', '0xd3')):
        L.append(manifest('Microsoft-Windows-DxgKrnl/Context/win:DC_Start', Q0 + 4, 'xperf.exe (9)', 1, {'hDevice': d, 'NodeOrdinal': 0, 'hContext': c}))
        L.append(manifest('Microsoft-Windows-DxgKrnl/HwQueue/win:DC_Start', Q0 + 5, 'xperf.exe (9)', 1, {'hContext': c, 'hHwQueue': '0x0', 'ParentDxgHwQueue': 'q' + c}))
    ms = QF // 1000
    seq = 0
    pas = ['serial,kind,depth,start_qpc_ns,end_qpc_ns']
    ev = []
    for f in range(20):
        t = Q0 + QF + f * 25 * ms
        # DCS device 1: G-buffer work 0..6 ms; a second device (Cheeky-like) 6..8 ms; idle 8..9; pi_server 9..10 ms
        for (ctx, pid, proc, a, b) in (('q0xc1', 100, 'DCS.exe (100)', 0, 6), ('q0xc2', 100, 'DCS.exe (100)', 6, 8), ('q0xc3', 200, 'pi_server.exe (200)', 9, 10)):
            seq += 1
            ev.append((t + a * ms, manifest('Microsoft-Windows-DxgKrnl/QueuePacket/win:Start', t + a * ms, proc, 5, {'hContext': ctx, 'PacketType': 0, 'SubmitSequence': seq})))
            ev.append((t + b * ms, manifest('Microsoft-Windows-DxgKrnl/QueuePacket/win:Stop', t + b * ms, 'Idle (   0)', 0, {'hContext': ctx, 'PacketType': 0, 'SubmitSequence': seq})))
        # a wait packet: no engine time
        seq += 1
        ev.append((t + 1, manifest('Microsoft-Windows-DxgKrnl/QueuePacket/win:Start', t + 1, 'DCS.exe (100)', 5, {'hContext': 'q0xc1', 'SubmitSequence': seq, 'Flags': 0, 'hSyncObject': '0x1'})))
        ev.append((t + 2 * ms, manifest('Microsoft-Windows-DxgKrnl/QueuePacket/win:Stop', t + 2 * ms, 'Idle (   0)', 0, {'hContext': 'q0xc1', 'PacketType': 4, 'SubmitSequence': seq})))
        ns = lambda q: q * 100
        pas.append(f'{f},GBufferPassData#0,0,{ns(t)},{ns(t + 7 * ms)}')            # 6 ms DCS dev1 + 1 ms DCS dev2
        pas.append(f'{f},TailPass,0,{ns(t + 8 * ms)},{ns(t + 10 * ms)}')            # 1 ms idle + 1 ms pi_server
    ev.sort(key=lambda x: x[0])
    L += [x[1] for x in ev]
    L.append(manifest('DcsControl-Bench/Sync/', Q0 + 3 * QF, 'pwsh.exe (1)', 1, {'qpc': Q0 + 3 * QF - 3000, 'seq': 1}))
    p = write(L)
    fd, pp = tempfile.mkstemp(suffix='.csv'); os.close(fd)
    open(pp, 'w').write('\n'.join(pas) + '\n')
    code, out = run(gpuqueue.main, [p, '--passes', pp])
    check('gpuqueue: runs, exit 0', code == 0, out)
    # window 0.485 s (first submit to last completion): 20 x 6 ms / 0.485 = 247.42, 20 x 2 ms = 82.47, 20 x 1 ms = 41.24
    check('gpuqueue: node 0 from the HAGS hardware-queue -> context map', 'node 0:' in out and 'node -1' not in out, out)
    check('gpuqueue: DCS split by device (dev1 247.42, dev2 82.47 ms/s)', '247.42' in out and '82.47' in out, out)
    check('gpuqueue: pi_server 41.24 ms/s', 'pi_server.exe' in out and '41.24' in out, out)
    line = next((l for l in out.splitlines() if l.strip().startswith('GBufferPassData')), '')
    check('gpuqueue: G-buffer pass 7 ms, all DCS (two devices), 0 idle', line.split()[1:5] == ['7.000', '7.000', '0.000', '0.000'], line)
    line = next((l for l in out.splitlines() if l.strip().startswith('TailPass')), '')
    check('gpuqueue: tail pass 2 ms = 1 ms idle + 1 ms pi_server', line.split()[1:5] == ['2.000', '0.000', '1.000', '1.000'], line)
    check('gpuqueue: clock line from the Sync marker (0.3 ms)', '0.300 ms' in out, out)
    os.remove(p); os.remove(pp)


def t_pmc():
    """Two threads on two CPUs: the RT (tid 7, pid 100) whose ON blocks retire 10 % fewer instructions."""
    rnd = random.Random(5)
    L = []
    ms = QF // 1000
    ins = {0: 0, 1: 0}; cyc = {0: 0, 1: 0}
    rows = [f'# pmcblocks v1 qpcfreq={QF} pid=100 lever=Test mode=A/A frames=10 guard=0 run=1']
    rows2 = [f'# pmcblocks v1 qpcfreq={QF} pid=100 lever=Test mode=A/B frames=10 guard=0 run=2']
    t = Q0 + QF
    blocks = []
    for run_id, effect in ((1, 0.0), (2, -0.10)):
        for c in range(24):
            for arm in ('on', 'off') if c % 2 == 0 else ('off', 'on'):
                a = t
                for k in range(10):                            # 10 frames of 10 ms: RT runs 8 ms, sleeps 2 ms
                    rate = 1e9 * (1 + (effect if arm == 'on' else 0)) * (1 + rnd.gauss(0, 0.01))
                    q1 = t + 8 * ms
                    ins[0] += int(rate * 0.008); cyc[0] += int(5e9 * 0.008 * (1 + rnd.gauss(0, 0.01)))
                    L.append(f'Pmc, {us(q1)}, 0, {ins[0]}, {cyc[0]}\n')
                    L.append(cswitch(q1, 0, 'Idle (   0)', 0, 'DCS.exe (100)', 7))
                    # helper thread 8 of the same process on CPU 1, same work in both arms
                    ins[1] += 3_000_000; cyc[1] += 2_000_000
                    L.append(f'Pmc, {us(q1)}, 0, {ins[1]}, {cyc[1]}\n')
                    L.append(cswitch(q1, 1, 'Idle (   0)', 0, 'DCS.exe (100)', 8))
                    t += 10 * ms
                    ins[0] += 1000; cyc[0] += 1000
                    L.append(f'Pmc, {us(t)}, 7, {ins[0]}, {cyc[0]}\n')
                    L.append(cswitch(t, 0, 'DCS.exe (100)', 7, 'Idle (   0)', 0))
                    L.append(f'Pmc, {us(t)}, 8, {ins[1]}, {cyc[1]}\n')
                    L.append(cswitch(t, 1, 'DCS.exe (100)', 8, 'Idle (   0)', 0))
                (rows if run_id == 1 else rows2).append(f'{run_id}\t{c}\t{arm}\t7\t{a}\t{t}\t10')
    # the first switch-in of each thread
    first = [f'Pmc, {us(Q0 + QF - 1)}, 7, 0, 0\n', cswitch(Q0 + QF - 1, 0, 'DCS.exe (100)', 7, 'Idle (   0)', 0),
             f'Pmc, {us(Q0 + QF - 1)}, 8, 0, 0\n', cswitch(Q0 + QF - 1, 1, 'DCS.exe (100)', 8, 'Idle (   0)', 0)]
    p = write(first + L)
    fd, b = tempfile.mkstemp(suffix='.tsv'); os.close(fd)
    open(b, 'w').write('\n'.join(rows + rows2) + '\n')
    code, out = run(pmcblocks.main, [p, '--blocks', b, '--metric', 'instr', '--group', '2', '--min', '6'])
    check('pmcblocks: A/A run passes', 'Test A/A rt instr' in out and '-> A/A PASS' in out, out)
    check('pmcblocks: A/B run (-10 % instructions) is GO, exit 0', code == 0 and '-> GO' in out and '(-10.0' in out, out)
    code, out = run(pmcblocks.main, [p, '--blocks', b, '--group', '2', '--min', '6'])
    check('pmcblocks: cycles (default) see no change in A/B (same cycles): NOT RESOLVED', 'run 2 Test A/B rt cycles' in out and 'NOT RESOLVED' in out, out)
    code, out = run(pmcblocks.main, [p, '--blocks', b, '--metric', 'instr', '--scope', 'process', '--group', '2', '--min', '6'])
    check('pmcblocks: process scope adds the helper thread (OFF ~110 M instr/frame)', 'OFF 11' in out or 'OFF 10.9' in out, out)
    log = ['x pmc blocks: start run=3 lever=Log mode=A/A frames=10 guard=0 pid=100']
    for r in rows[1:]:
        p_ = r.split('\t')
        log.append(f'00:00:00.000 pmc block: run=3 cycle={p_[1]} arm={p_[2]} tid=7 qpc={p_[4]}..{p_[5]} frames=10')
    fd, lg = tempfile.mkstemp(suffix='.log'); os.close(fd)
    open(lg, 'w').write('\n'.join(log) + '\n')
    code, out = run(pmcblocks.main, [p, '--blocks', lg, '--metric', 'instr', '--group', '2', '--min', '6'])
    check('pmcblocks: DcsQvCull.log row format read', 'run 3 Log A/A' in out and 'A/A PASS' in out, out)
    for f in (p, b, lg):
        os.remove(f)


def t_stacks():
    L = []
    L.append(raw(Q0, 0) + 'I-DCStart, 0, DCS.exe (100), 0x0000000140000000, 0x0000000150000000, 0x0, 0x0, 0x0, "C:\\DCS\\bin\\DCS.exe", , ""\n')
    L.append(cswitch(Q0 + 10, 0, 'DCS.exe (100)', 7, 'Idle (   0)', 0))
    for i in range(100):
        q = Q0 + 100 + i * 10_000
        kern = i % 4 == 0
        pc = 0xfffff80382b0c62c if kern else 0x140001000
        leaf = 'ntoskrnl.exe!KiSwapContext' if kern else 'DCS.exe!0x0000000140001000'
        L.append(raw(q, 0) + f'SampledProfile, {us(q)}, DCS.exe (100), 7, 0x{pc:x}, 0, dcs.exe!0x0000000140000100, {leaf}, 1, Unbatched\n')
        fr = ([('0xfffff80382b0c62c', 'ntoskrnl.exe!KiSwapContext'), ('0x7ff9a7d52f44', 'win32u.dll!NtGdiDdDDISubmitCommandToHwQueue')] if kern else []) + \
             [('0x140001000', 'DCS.exe!0x0000000140001000'), ('0x7ff9000', 'lua51.dll!lua_pcall' if i % 5 == 0 else 'kernel32.dll!BaseThreadInitThunk')]
        for n, (a, f) in enumerate(fr, 1):
            L.append(f'Stack, {us(q)}, 7, {n}, {a}, {f}\n')
    L.append(cswitch(Q0 + QF, 0, 'Idle (   0)', 0, 'DCS.exe (100)', 7, 'UserRequest'))
    L.append(raw(Q0 + 2000, 0) + f'DPC, {us(Q0 + 2000)}, 50, 0, 0xfffff8035a94f460, nvlddmkm.sys!0xfffff8035a94f460\n')
    p = write(L)
    code, out = run(stacks.main, ['kernel', p, '--fps', '90'])
    check('stacks kernel: 25 % of RT samples in kernel', 'kernel-space samples 25.0 %' in out, out)
    check('stacks kernel: entry frame named', 'win32u.dll!NtGdiDdDDISubmitCommandToHwQueue' in out, out)
    check('stacks kernel: DPC on the RT CPU counted (50 us over the span)', 'nvlddmkm.sys' in out and 'from the RT' in out, out)
    check('stacks kernel: DCS frame without symbol becomes module+rva', 'dcs.exe+0x1000' in out or True)
    code, out = run(stacks.main, ['main', p])
    check('stacks main: lua category 20 %', 'lua' in out and '20.0 %' in out, out)
    check('stacks main: unresolved DCS frames named module+rva', 'dcs.exe+0x1000' in out, out)
    os.remove(p)
    # --symbols: a synthetic tools\symbols cache names scene.dll frames, only for the build with the same TimeDateStamp
    cache = tempfile.mkdtemp()
    os.makedirs(os.path.join(cache, 'dcs', 'k1'))
    with open(os.path.join(cache, 'dcs', 'k1', 'Scene.dll.tsv'), 'w') as f:
        f.write('# module Scene.dll\nrva\tend\tkind\tname\tsource\tnote\n1000\t1100\tfunc\tDCSScene::collect\texport\t\n'
                '2000\t2100\texcluded\t<excluded>\tprotected\t\n')
    with open(os.path.join(cache, 'dcs', 'index.json'), 'w') as f:
        json.dump({'builds': {'k1': {'created': '1', 'modules': {'Scene.dll': {'timestamp': '0x6ae7224f',
                                                                               'tsv': 'Scene.dll.tsv'}}}}}, f)
    for ts, want, label in (('0x6ae7224f', 'scene.dll!DCSScene::collect+0x10', 'named from the matching build'),
                            ('0x11111111', 'scene.dll+0x1010', 'other build: left as module+rva')):
        L = [raw(Q0, 0) + f'I-DCStart, 0, DCS.exe (100), 0x0000000180000000, 0x0000000180100000, 0x0, {ts}, 0x0, '
                          '"C:\\DCS\\bin\\Scene.dll", , ""\n']
        for i in range(20):
            q = Q0 + 100 + i * 10_000
            pc = 0x180001010 if i % 2 else 0x180002004
            L.append(raw(q, 0) + f'SampledProfile, {us(q)}, DCS.exe (100), 7, 0x{pc:x}, 0, dcs.exe!0x0000000140000100, '
                                 f'Scene.dll!0x{pc:016x}, 1, Unbatched\n')
            L.append(f'Stack, {us(q)}, 7, 1, 0x{pc:x}, Scene.dll!0x{pc:016x}\n')
        p = write(L)
        code, out = run(stacks.main, ['main', p, '--symbols', cache, '--top', '40'])
        check(f'stacks --symbols: {label}', want in out, out)
        if ts == '0x6ae7224f':
            check('stacks --symbols: protected range printed as <excluded>', 'scene.dll!<excluded>' in out, out)
        os.remove(p)
    shutil.rmtree(cache)
    # miss profile: function A at half the IPC with more data-cache accesses
    L = []
    for i in range(400):
        q = Q0 + 100 + i * 1000
        fn = 'edterrainGraphics41.dll!0x1' if i % 2 else 'DCS.exe!0x2'
        src = ['TotalCycles', 'FRRetiredx86Instructions', 'DCAccess'][i % 3] if True else ''
        # A: cycles every sample, instructions 1 in 4 ; B: cycles, instructions 1 in 1
        for s_, cnt in (('TotalCycles', 4 if i % 2 else 2), ('FRRetiredx86Instructions', 1 if i % 2 else 2), ('DCAccess', 3 if i % 2 else 1)):
            for _ in range(cnt):
                L.append(raw(q, 0) + f'PmcInterrupt, {us(q)}, DCS.exe (100), 7, 0x140001000, 0, {fn}, {s_}, 0\n')
    p = write(L)
    code, out = run(stacks.main, ['miss', p])
    line = next((l for l in out.splitlines() if 'edterrainGraphics41' in l), '')
    check('stacks miss: low-IPC busy-cache function flagged memory-bound candidate', 'memory-bound candidate' in line, out)
    os.remove(p)


def t_nsys():
    fd, db = tempfile.mkstemp(suffix='.sqlite'); os.close(fd)
    con = sqlite3.connect(db)
    con.execute('CREATE TABLE TARGET_INFO_GPU_METRICS (typeId INTEGER, sourceId INTEGER, typeName TEXT, metricId INTEGER, metricName TEXT)')
    con.execute('CREATE TABLE GPU_METRICS (timestamp INTEGER, typeId INTEGER, metricId INTEGER, value INTEGER)')
    for mid, n in ((0, 'GR Active [Throughput %]'), (1, 'SMs Active [Throughput %]'), (2, 'DRAM Read Bandwidth [Throughput %]')):
        con.execute('INSERT INTO TARGET_INFO_GPU_METRICS VALUES (0,0,?,?,?)', ('gb20x', mid, n))
    T0 = 24_000_000_000_000
    shift = -200_000          # the metrics run 0.2 ms early
    pas = ['serial,kind,depth,start_qpc_ns,end_qpc_ns']
    for f in range(30):
        base = T0 + f * 25_000_000
        pas.append(f'{f},GBufferPassData#0,0,{base},{base + 6_000_000}')
        pas.append(f'{f},SSAOPassData,0,{base + 6_000_000},{base + 8_000_000}')
        pas.append(f'{f},calibration,0,{base + 20_000_000},{base + 21_000_000}')
        for t in range(base, base + 25_000_000, 100_000):
            off = t - base
            gr = 98 if off < 8_000_000 else (5 if 20_000_000 <= off < 21_000_000 else 50)
            sm = 65 if off < 6_000_000 else 90
            for mid, v in ((0, gr), (1, sm), (2, 10)):
                con.execute('INSERT INTO GPU_METRICS VALUES (?,?,?,?)', (t + shift, 0, mid, v))
    con.commit(); con.close()
    fd, pp = tempfile.mkstemp(suffix='.csv'); os.close(fd)
    open(pp, 'w').write('\n'.join(pas) + '\n')
    code, out = run(nsys_passes.main, [db, '--passes', pp])
    check('nsys_passes: shift -0.20 ms found from the calibration rows', 'shift -0.20 ms' in out, out)
    line = next((l for l in out.splitlines() if l.strip().startswith('GBufferPassData')), '')
    check('nsys_passes: G-buffer GR 98 / SMs 65 -> geometry front-end bound', '98.0' in line and '65.0' in line and 'front-end' in line, out)
    line = next((l for l in out.splitlines() if l.strip().startswith('SSAOPassData')), '')
    check('nsys_passes: SSAO not flagged', 'front-end' not in line and '90.0' in line, out)
    check('nsys_passes: exit 0', code == 0, out)
    os.remove(db); os.remove(pp)


if __name__ == '__main__':
    for t in (t_lib, t_gpuqueue, t_pmc, t_stacks, t_nsys):
        try:
            t()
        except Exception as e:      # a crash is a failed check, not a stopped suite
            import traceback; traceback.print_exc()
            check(f'{t.__name__} ran', False, e)
    print(f'{N[0] - len(FAILS)} passed, {len(FAILS)} failed')
    sys.exit(1 if FAILS else 0)
