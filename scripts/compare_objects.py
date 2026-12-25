"""Compares two object files (cl /bigobj, x64) by name: the code and data of every function and variable and what they point
at, whatever their order.

  py -3 -I -X utf8 scripts/compare_objects.py <before.obj> <after.obj>

cl orders the functions and data of a compile unit by its own count of names and files, so moving code into one more
include file can give a DLL with other bytes and the same code. This tells the two cases apart. Exit code 0: the same
bytes; 3: the same code and data in another order; 1: something differs (named); 2: not readable.

The order of the dynamic initializers counts as a difference. Not seen: the zero bytes at the end of a variable or function
(they are its padding too), and the size of variables without a value.
"""
import bisect
import collections
import struct
import sys

UNINITIALIZED = 0x80
SKIPPED = (b'.debug', b'.drectve', b'.chks64', b'.llvm')


class Object:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.raw = b = f.read()
        if struct.unpack_from('<HH', b, 0) != (0, 0xFFFF):
            raise ValueError(f'{path}: not a /bigobj object file')
        count, = struct.unpack_from('<I', b, 44)
        table, symbols = struct.unpack_from('<II', b, 48)
        strings = table + 20 * symbols

        def name_at(o):
            if b[o:o + 4] != b'\0\0\0\0':
                return b[o:o + 8].rstrip(b'\0')
            at = strings + struct.unpack_from('<I', b, o + 4)[0]
            return b[at:b.index(b'\0', at)]

        self.sections = []
        for i in range(count):
            o = 56 + 40 * i
            _, _, size, data, relocs, _, n, _, flags = struct.unpack_from('<IIIIIIHHI', b, o + 8)
            if flags & 0x01000000 and n == 0xFFFF:  # more than 65534: the first entry holds the count
                n, relocs = struct.unpack_from('<I', b, relocs)[0] - 1, relocs + 10
            self.sections.append((b[o:o + 8].rstrip(b'\0'), size, data, relocs, n, flags))
        self.symbols = {}
        self.owners = collections.defaultdict(list)  # section -> its (offset, name), without labels and section names
        i = 0
        while i < symbols:
            o = table + 20 * i
            value, section, _, kind, extra = struct.unpack_from('<IiHBB', b, o + 8)
            name = name_at(o)
            self.symbols[i] = (name, value, section, kind)
            if section > 0 and kind in (2, 3) and not name.startswith((b'$LN', b'.')):
                self.owners[section - 1].append((value, name))
            i += 1 + extra
        for places in self.owners.values():
            places.sort()

    def target(self, index):
        """A name; for a label or a section's own symbol: the name before it and the distance."""
        name, value, section, _ = self.symbols[index]
        if section > 0 and name.startswith((b'$LN', b'.')):
            places = self.owners.get(section - 1)
            if places:
                k = max(bisect.bisect_right(places, (value, b'\xff')) - 1, 0)
                return places[k][1], value - places[k][0]
        return name, 0

    def pieces(self):
        """(section name, symbol name) -> its contents, one entry for each of that name."""
        out = collections.defaultdict(list)
        for i, (sec, size, data, relocs, n, flags) in enumerate(self.sections):
            if sec.startswith(SKIPPED):
                continue
            places = self.owners.get(i) or [(0, b'(no name)')]
            starts = sorted({0} | {p[0] for p in places})
            fixes = collections.defaultdict(list)
            for k in range(n):
                at, sym, kind = struct.unpack_from('<IIH', self.raw, relocs + 10 * k)
                s = bisect.bisect_right(starts, at) - 1
                fixes[starts[s]].append((at - starts[s], kind, self.target(sym)))
            names = collections.defaultdict(list)
            for at, name in places:
                names[at].append(name)
            for k, at in enumerate(starts):
                end = starts[k + 1] if k + 1 < len(starts) else size
                body = b'' if flags & UNINITIALIZED or not data else self.raw[data + at:data + end].rstrip(b'\0')
                key = (sec, b' = '.join(sorted(names.get(at, [b'(start)']))))
                out[key].append((body, tuple(sorted(fixes.get(at, [])))))
        for v in out.values():
            v.sort()
        return out

    def initializers(self):
        return [self.target(struct.unpack_from('<I', self.raw, relocs + 10 * k + 4)[0])
                for sec, _, _, relocs, n, _ in self.sections if sec.startswith(b'.CRT$XC') for k in range(n)]


def compare(a, b):
    x, y = a.pieces(), b.pieces()
    return sum(map(len, x.values())), [k for k in sorted(set(x) | set(y)) if x.get(k) != y.get(k)]


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    try:
        with open(argv[1], 'rb') as f, open(argv[2], 'rb') as g:
            if f.read() == g.read():
                print('the same bytes')
                return 0
        a, b = Object(argv[1]), Object(argv[2])
    except (OSError, ValueError, struct.error) as e:
        print(e)
        return 2
    count, different = compare(a, b)
    if different:
        print(f'DIFFERENT: {len(different)} of {count} functions and data')
        for sec, name in different[:40]:
            print(f'  {sec.decode()}  {name.decode(errors="replace")[:200]}')
        return 1
    if a.initializers() != b.initializers():
        print('DIFFERENT: the dynamic initializers run in another order')
        return 1
    print(f'the same code and data in another order: {count} functions and data')
    return 3


if __name__ == '__main__':
    sys.exit(main(sys.argv))
