"""compare_objects.py on small hand-made object files: the same bytes, another order, other code, another target, and what a
move must not lose: an export, a library, an alignment, a size."""
import contextlib
import io
import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_objects  # noqa: E402

CODE, DATA, ZERO, INFO = 0x60000020, 0xC0000040, 0xC0000080, 0x00100A00


def aligned(flags, to):
    return flags | (to.bit_length() << 20)


def make(functions, initializers=(), options=b'', variables=(), align=16, zero=()):
    """functions: [(name, code, [(offset, name)])] in file order, each its own .text$mn section; options: the .drectve text;
    variables, zero: [(offset, name)] of one .data and one .bss section, the last without a name: the section's end."""
    sections = [(b'.text$mn', [(0, name)], code, relocs, CODE) for name, code, relocs in functions]
    sections += [(b'.CRT$XCU', [(0, name + b'$init')], b'\0' * 8, [(0, name)], DATA) for name in initializers]
    if options:
        sections.append((b'.drectve', [], options, [], INFO))
    if variables:
        body = b''.join(bytes([len(n) + 1]).ljust(e - o, b'\0') for (o, n), (e, _) in zip(variables, variables[1:]))
        sections.append((b'.data', variables[:-1], body, [], aligned(DATA, align)))
    if zero:
        sections.append((b'.bss', zero[:-1], zero[-1][0], [], aligned(ZERO, 16)))
    symbols, index, count = b'', {}, 0
    for i, (sec, names, _, _, _) in enumerate(sections):
        for at, label, kind in [(0, sec, 3)] + [(o, n[:8], 2) for o, n in names]:
            symbols += label.ljust(8, b'\0') + struct.pack('<IiHBB', at, i + 1, 0, kind, 0)
            index[label], count = count, count + 1
    at = 56 + 40 * len(sections)
    heads = body = b''
    for sec, _, code, relocs, flags in sections:
        size, code = (code, b'') if isinstance(code, int) else (len(code), code)
        data = at + len(body)
        body += code + b''.join(struct.pack('<IIH', o, index[n], 4) for o, n in relocs)
        heads += sec.ljust(8, b'\0') + struct.pack('<IIIIIIHHI', 0, 0, size, data if code else 0, data + len(code), 0, len(relocs), 0, flags)
    head = struct.pack('<HH', 0, 0xFFFF) + b'\0' * 40 + struct.pack('<III', len(sections), at + len(body), count)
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
EXPORTS = b'\xef\xbb\xbf   /DEFAULTLIB:"LIBCMT" /EXPORT:f /EXPORT:g'
V = [(0, b'a'), (16, b'bb'), (32, b'ccc'), (36, b'')]  # bb: 4 to 16 bytes, for all this tells
Z = [(0, b'buf'), (1024, b'n'), (1028, b'')]
BASE = make([F, G, H], options=EXPORTS, variables=V, zero=Z)
CASES = [
    ('the same file', 0, make([F, G, H]), make([F, G, H]), ''),
    ('another order', 3, make([F, G, H]), make([H, G, F]), ''),
    ('one other byte', 1, make([F, G, H]), make([H, (b'g', b'\x06\x09', []), F]), 'g  (contents)'),
    ('a call to another function', 1, make([F, G, H]), make([H, G, (F[0], F[1], [(1, b'h')])]), 'f  (what it points at)'),
    ('one function more', 1, make([F, G]), make([F, G, H]), 'h  (0 -> 1 of them)'),
    ('the initializers in another order', 1, make([F, G, H], [b'f', b'g']), make([F, G, H], [b'g', b'f']), 'initializers'),
    ('no object file', 2, make([F, G]), b'MZ' + b'\0' * 80, ''),
    ('variables, options and buffers in another order', 3, BASE,
     make([H, F, G], options=b'/EXPORT:g /EXPORT:f /DEFAULTLIB:"LIBCMT" ', variables=[(0, b'ccc'), (16, b'a'), (32, b'bb'), (48, b'')],
          zero=[(0, b'n'), (16, b'buf'), (1040, b'')]), ''),
    ('an export lost', 1, BASE, make([H, G, F], options=EXPORTS[:-10], variables=V, zero=Z), '/EXPORT:g  (only before)'),
    ('a library more', 1, BASE, make([H, G, F], options=EXPORTS + b' /DEFAULTLIB:"version.lib"', variables=V, zero=Z), 'version.lib"  (only after)'),
    ('an alignment lost', 1, make([F, G], variables=V, align=64), make([G, F], variables=V, align=16), 'alignment 16'),
    ('a buffer of half the size', 1, BASE, make([H, G, F], options=EXPORTS, variables=V, zero=[(0, b'buf'), (512, b'n'), (516, b'')]), 'buf  (size 1024 -> 512)'),
    ('a table grown by zeros', 1, BASE, make([H, G, F], options=EXPORTS, variables=[(0, b'a'), (16, b'bb'), (48, b'ccc'), (52, b'')], zero=Z), 'bb  (size 16 -> 32)'),
    ('a function grown by zeros', 1, make([F, G]), make([(b'g', b'\x06\x07\0', []), F]), 'g  (size 2 -> 3)'),
]
failed = 0
for what, want, a, b, words in CASES:
    got, said = verdict(a, b)
    ok = got == want and words in said
    failed += not ok
    print(f'{"ok  " if ok else "FAIL"} {what}: exit {got}' + ('' if ok else f', wanted {want} and "{words}": {said}'))
sys.exit(1 if failed else 0)
