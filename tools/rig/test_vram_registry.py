# Checks of vram_registry.py on a generated flight log: py tools\rig\test_vram_registry.py
import io, json, os, sys, contextlib, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vram_registry

failures = 0
MB = 1024 * 1024


def expect(name, cond):
    global failures
    print(('ok   ' if cond else 'FAIL ') + name)
    failures += 0 if cond else 1


def rec(seq, ms, op, result, us, a, b, c):
    return f'seq={seq} ms={ms:.3f} tid=7 phase=I op={op} result={result} dur_us={us} a={a} b={b} c={c & ((1 << 64) - 1)}\n'


lines = ['seq=1 ms=1.000 tid=7 phase=I op=vram_status result=1 dur_us=0 a=123 b=456 c=1\n']  # diag_vram: not read
seq = 2
# Composite 5424x5356x2 x3 images: 697 MB counted, measured 1394 MB the first time (a runtime shadow copy) and 1400.
composite = 3 * 2 * 5424 * 5356 * 4
for measured in (2 * composite, 2 * composite + 6 * MB):
    lines.append(rec(seq, 100.0 + seq, 'vram_status', 20, 30000, 1 | (3 << 16), composite, measured)); seq += 1
# Focus ring synthetic (role 2): 3 images, measured less than counted once (another thread freed memory): negative c.
lines.append(rec(seq, 200.0, 'vram_status', 20, 9000, 3 | (2 << 8) | (3 << 16), 90 * MB, -5 * MB)); seq += 1
# A lazy runtime swapchain made and given back.
lines.append(rec(seq, 210.0, 'vram_status', 20, 31000, 4 | (3 << 16), 117 * MB, 117 * MB)); seq += 1
lines.append(rec(seq, 211.0, 'vram_status', 21, 0, 4, 117 * MB, 0x1234)); seq += 1
# Synthesizer bracket +40 MB.
lines.append(rec(seq, 220.0, 'vram_status', 22, 46000, 6 | (1 << 8), 0, 40 * MB)); seq += 1
# Summaries.
lines.append(rec(seq, 10000.0, 'vram_status', 23, 0, 1 | (2 << 16), 2 * composite, 2 * composite + 2 * composite + 6 * MB)); seq += 1
lines.append(rec(seq, 10000.0, 'vram_status', 23, 0, 3 | (1 << 16), 90 * MB, -5 * MB)); seq += 1
lines.append(rec(seq, 10000.0, 'vram_status', 24, 0, 24000 | (28500 << 32), 2 * composite + 90 * MB, 1)); seq += 1
lines.append(rec(seq, 10001.0, 'vram_status', 25, 0, 6, 0, 0)); seq += 1
# Eviction: two evictions, one make-resident of 4.2 ms, one failure at the fence.
lines.append(rec(seq, 12000.0, 'd3d11_bridge', 16, 0, 0x1235, 3, 3100)); seq += 1
lines.append(rec(seq, 20000.0, 'd3d11_bridge', 17, 4200, 0x1235, 3, 0)); seq += 1
lines.append(rec(seq, 25000.0, 'd3d11_bridge', 16, 0, 0x1235, 3, 3050)); seq += 1
lines.append(rec(seq, 30000.0, 'd3d11_bridge', 18, 0, 0x1235, 0x80070102, 3)); seq += 1
lines.append(rec(seq, 30001.0, 'd3d11_bridge', 10, 0, 0x1235, 1, 60000)); seq += 1  # result=10: not read here
lines.append('seq=99 ms=300.0 tid=7 phase=I op=vram_status result=20 dur_us=x a=1 b=1 c=1\n')  # malformed: ignored

recs = vram_registry.parse(lines)
expect('14 records parsed (diag_vram line, result=10 and the malformed one ignored)', len(recs) == 14)
expect('a negative delta unpacked as signed', [r for r in recs if r['result'] == 20 and r['a'] & 0xff == 3][0]['c'] == -5 * MB)
s = vram_registry.summarize(recs)
cat = s['categories']
expect('composite made twice, 1394.6 MB counted', cat['composite']['made'] == 2 and abs(cat['composite']['made_mb'] - 2 * composite / MB) < 0.1)
expect('composite: the runtime extra is the minimum, 697.3 MB', abs(cat['composite']['extra_min_mb'] - composite / MB) < 0.1)
expect('composite live from the summary: 2 swapchains', cat['composite']['live'] == 2)
expect('ring_synthetic by role focus, 3 images', cat['ring_synthetic']['by_role']['focus']['images'] == 3)
expect('ring_synthetic extra min -95 MB', abs(cat['ring_synthetic']['extra_min_mb'] + 95.0) < 0.1)
expect('lazy_runtime made once and given back once', cat['lazy_runtime']['made'] == 1 and cat['lazy_runtime']['given_back'] == 1)
expect('synthesizer bracket measured 40 MB', cat['synthesizer']['measured_min_mb'] == 40.0 and cat['synthesizer']['extra_min_mb'] is None)
t = s['last_summary']
expect('last summary: usage 24000 MiB, budget 28500 MiB', t['usage_mb'] == 24000 and t['budget_mb'] == 28500)
e = s['evict']
expect('eviction: 2 evicted, 1 resident at 4.2 ms, 1 failure at stage 3',
       e['evicted'] == 2 and e['made_resident'] == 1 and e['resident_ms_p50'] == 4.2 and e['failures'][0]['stage'] == 3)
expect('priority: one call, 6 images', s['priority'] == dict(calls=1, images=6, failed=0))

with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, 'ofxr-bridge-flight-test.log')
    with open(path, 'w', encoding='ascii') as f:
        f.writelines(lines)
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = vram_registry.main([path])
    text = out.getvalue()
    expect('text report runs and names the composite row', code == 0 and 'composite' in text and 'lazy eviction: 2 evicted' in text)
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        vram_registry.main([path, '--json'])
    expect('json report parses', json.loads(out.getvalue())['categories']['composite']['made'] == 2)

expect('an empty log gives an empty summary', vram_registry.summarize([])['categories'] == {})
print(f'{failures} failure(s)')
sys.exit(1 if failures else 0)
