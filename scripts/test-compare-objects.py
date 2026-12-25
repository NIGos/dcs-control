"""compare_objects.py on small hand-made object files: the same bytes, another order, other code, another target."""
import contextlib
import io
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_objects  # noqa: E402


def make(functions, initializers=()):
    """functions: [(name, code, [(offset, name)])] in file order, each its own .text$mn section."""
    sections = [(b'.text$mn', name, code, relocs) for name, code, relocs in functions]
    sections += [(b'.CRT$XCU', name + b'$init', b'\0' * 8, [(0, name)]) for name in initializers]
    index = {name: 2 * i + 1 for i, (_, name, _, _) in enumerate(sections)}
    symbols = b''
    for i, (sec, name, _, _) in enumerate(sections):
        for label, kind in ((sec, 3), (name[:8], 2)):
            symbols += label.ljust(8, b'\0') + struct.pack('<IiHBB', 0, i + 1, 0, kind, 0)
    at = 56 + 40 * len(sections)
    heads = body = b''
    for sec, _, code, relocs in sections:
        data = at + len(body)
        body += code + b''.join(struct.pack('<IIH', o, index[n], 4) for o, n in relocs)
        heads += sec.ljust(8, b'\0') + struct.pack('<IIIIIIHHI', 0, 0, len(code), data, data + len(code), 0, len(relocs), 0, 0x60000020)
    head = struct.pack('<HH', 0, 0xFFFF) + b'\0' * 40 + struct.pack('<III', len(sections), at + len(body), 2 * len(sections))
    return head + heads + body + symbols + struct.pack('<I', 4)


def verdict(a, b):
    with tempfile.TemporaryDirectory() as d:
        paths = [os.path.join(d, n) for n in ('a.obj', 'b.obj')]
        for p, data in zip(paths, (a, b)):
            with open(p, 'wb') as f:
                f.write(data)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = compare_objects.main(['', *paths])
        return code, out.getvalue()


F, G, H = (b'f', b'\x01\x02\x03\x04\x05', [(1, b'g')]), (b'g', b'\x06\x07', []), (b'h', b'\x08', [])
CASES = [
    ('the same file', 0, make([F, G, H]), make([F, G, H])),
    ('another order', 3, make([F, G, H]), make([H, G, F])),
    ('one other byte', 1, make([F, G, H]), make([H, (b'g', b'\x06\x09', []), F])),
    ('a call to another function', 1, make([F, G, H]), make([H, G, (F[0], F[1], [(1, b'h')])])),
    ('one function more', 1, make([F, G]), make([F, G, H])),
    ('the initializers in another order', 1, make([F, G, H], [b'f', b'g']), make([F, G, H], [b'g', b'f'])),
    ('no object file', 2, make([F, G]), b'MZ' + b'\0' * 80),
]
failed = 0
for what, want, a, b in CASES:
    got, said = verdict(a, b)
    ok = got == want
    failed += not ok
    print(f'{"ok  " if ok else "FAIL"} {what}: exit {got}' + ('' if ok else f', wanted {want}: {said}'))
sys.exit(1 if failed else 0)
