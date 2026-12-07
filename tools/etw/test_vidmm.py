"""Synthetic test of vidmm.py (G1 etwcap profile parser). py -3 -I tools\\etw\\test_vidmm.py"""
import contextlib, io, os, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vidmm  # noqa: E402

Q0 = 10_000_000
HEADER = 'BeginHeader\n# Cpu #       RawTimeStamp #       TimeStamp[ns] #           EventKey\nEndHeader\n'


def ev(name, q, proc, fields):
    f = ', '.join(f'"{k} : {v}"' for k, v in fields.items())
    return f'#   0 # 0x{q:016x} # {(q - Q0) * 100:19d} # 0x0\nMicrosoft-Windows-DxgKrnl/{name}, {(q - Q0) // 10}, {proc}, 1, 0, , , , , {f}\n'


def main():
    lines = [
        ev('AdapterAllocation/win:DC_Start', Q0 + 1, 'System (   4)', {'Size': hex(512 * 1048576), 'hAllocation': '0x1'}),
        ev('AdapterAllocation/win:DC_Start', Q0 + 2, 'DCS.exe (100)', {'Size': hex(2048 * 1048576), 'hAllocation': '0x2'}),
        ev('AdapterAllocation/win:DC_Start', Q0 + 3, 'DCS.exe (100)', {'Size': str(1024 * 1048576), 'hAllocation': '0x3'}),
        ev('VidMmEvict', Q0 + 10, 'DCS.exe (100)', {'AllocationSize': hex(64 * 1048576)}),
        ev('ReportSegment/win:DC_Start', Q0 + 11, 'System (   4)', {'SegmentId': '1'}),
        'SomeKernelEvent, 5, x, y\n',
    ]
    fd, p = tempfile.mkstemp(suffix='.txt')
    with os.fdopen(fd, 'w', encoding='utf-8') as fh:
        fh.write(HEADER)
        fh.writelines(lines)
    fails = []
    try:
        agg = vidmm.load(p)
        if agg['events'] != 5: fails.append(f"events {agg['events']}")
        if agg['count']['AdapterAllocation/win:DC_Start'] != 3: fails.append('count')
        if agg['byProc'][('rundown', 'DCS.exe', 'AdapterAllocation/win:DC_Start')] != 3072 * 1048576: fails.append('dcs rundown bytes')
        if agg['byProc'][('live', 'DCS.exe', 'VidMmEvict')] != 64 * 1048576: fails.append('live evict bytes (AllocationSize)')
        text = vidmm.report(agg)
        if 'DCS.exe' not in text or '3072.0 MB' not in text or '512.0 MB' not in text: fails.append('report: ' + text)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            vidmm.main([p, '--list-fields'])
        if 'ReportSegment/win:DC_Start: SegmentId' not in buf.getvalue(): fails.append('list-fields: ' + buf.getvalue())
    finally:
        os.remove(p)
    for f in fails:
        print('FAIL', f)
    print(f'{6 - len(fails)} passed, {len(fails)} failed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
