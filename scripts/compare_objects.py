"""Compares two object files (cl /bigobj, x64) by name: the code and data of every function and variable, its size, alignment
and flags, what it points at, and the options for the linker (exports, libraries), whatever their order.

  py -3 -I -X utf8 scripts/compare_objects.py <before.obj> <after.obj>

cl orders the functions and data of a compile unit by its own count of names and files, so moving code into one more
include file can give a DLL with other bytes and the same code. This tells the two cases apart. Exit code 0: the same
bytes; 3: the same code and data in another order; 1: something differs (named); 2: not readable.

The order of the dynamic initializers counts as a difference. Not seen, among variables that share a section (each function
has its own): a size that changes by less than the padding after the variable, and one variable's alignment while another
in the section asks for as much. The preprocessed text (check-same-code.ps1) shows both.
"""
import bisect
import collections
import re
import struct
import sys

UNINITIALIZED = 0x80
MANY_RELOCATIONS = 0x01000000
SKIPPED = (b'.debug', b'.drectve', b'.chks64', b'.llvm')
Piece = collections.namedtuple('Piece', 'body fixes flags high next')  # high: up to the next one; next: its key, None at the end


def alignment(flags):
    """The section's, from its flags; without one the linker takes 16."""
    code = flags >> 20 & 15
    return 1 << code - 1 if code else 16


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
            if flags & MANY_RELOCATIONS and n == 0xFFFF:  # more than 65534: the first entry holds the count
                n, relocs = struct.unpack_from('<I', b, relocs)[0] - 1, relocs + 10
            self.sections.append((b[o:o + 8].rstrip(b'\0'), size, data, relocs, n, flags & ~MANY_RELOCATIONS))
        self.symbols = {}
        self.commons = collections.Counter()  # variables without a section of their own (C): (name, size)
        self.owners = collections.defaultdict(list)  # section -> its (offset, name), without labels and section names
        i = 0
        while i < symbols:
            o = table + 20 * i
            value, section, _, kind, extra = struct.unpack_from('<IiHBB', b, o + 8)
            name = name_at(o)
            self.symbols[i] = (name, value, section, kind)
            if section > 0 and kind in (2, 3) and not name.startswith((b'$LN', b'.')):
                self.owners[section - 1].append((value, name))
            if section == 0 and kind == 2 and value:
                self.commons[name, value] += 1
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

    def linker_options(self):
        """What the object asks of the linker: /EXPORT, /DEFAULTLIB, /INCLUDE ..., each once."""
        text = b' '.join(self.raw[data:data + size].removeprefix(b'\xef\xbb\xbf')
                         for sec, size, data, _, _, _ in self.sections if sec == b'.drectve')
        return set(re.findall(rb'(?:"[^"]*"|[^\s"\0])+', text))

    def read(self):
        """pieces: (section name, symbol name) -> its Piece, one for each of that name; shared: the flags of the sections with
        several; aligned: the most each place in such a section can be aligned to, by its offset."""
        self.pieces = collections.defaultdict(list)
        self.shared = collections.Counter()
        self.aligned = {}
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
            keys = [(sec, b' = '.join(sorted(names.get(at, [b'(start)'])))) for at in starts]
            alone = len(starts) == 1
            if not alone:
                self.shared[sec, flags] += 1
            for k, at in enumerate(starts):
                end = starts[k + 1] if k + 1 < len(starts) else size
                body = b'' if flags & UNINITIALIZED or not data else self.raw[data + at:data + end].rstrip(b'\0')
                self.pieces[keys[k]].append(Piece(body, tuple(sorted(fixes.get(at, []))), flags if alone else 0, end - at,
                                                  keys[k + 1] if k + 1 < len(starts) else None))
                if not alone:
                    most = min(at & -at, alignment(flags)) if at else alignment(flags)
                    self.aligned[keys[k]] = min(most, self.aligned.get(keys[k], most))
        return self

    def initializers(self):
        return [self.target(struct.unpack_from('<I', self.raw, relocs + 10 * k + 4)[0])
                for sec, _, _, relocs, n, _ in self.sections if sec.startswith(b'.CRT$XC') for k in range(n)]


def compare(a, b):
    """The number of functions and data, and what differs: [(section, name, how)]."""
    a.read(), b.read()

    def least(piece):  # its smallest possible size: the next one's alignment tells how much of it may be padding
        spare = min(o.aligned.get(piece.next, 1 << 30) for o in (a, b)) - 1 if piece.next else 0
        return max(piece.high - spare, len(piece.body))

    def how(x, y):
        if len(x) != len(y):
            return f'{len(x)} -> {len(y)} of them'
        for p, q in zip(sorted(x, key=lambda v: v[:4]), sorted(y, key=lambda v: v[:4])):
            if p.body != q.body:
                return 'contents'
            if p.fixes != q.fixes:
                return 'what it points at'
            if p.flags != q.flags:
                was, now = alignment(p.flags), alignment(q.flags)
                return f'alignment {was} -> {now}' if was != now else f'section flags {p.flags:#x} -> {q.flags:#x}'
            if p.high < least(q) or q.high < least(p):
                return f'size {p.high} -> {q.high}'
        return ''

    different = []
    for option in sorted(a.linker_options() ^ b.linker_options()):
        different.append((b'.drectve', option, 'only ' + ('before' if option in a.linker_options() else 'after')))
    for name, size in sorted((a.commons - b.commons) + (b.commons - a.commons)):
        different.append((b'(common)', name, f'size {size} on one side only'))
    for sec, flags in sorted((a.shared - b.shared) + (b.shared - a.shared)):
        side = 'before' if (a.shared - b.shared)[sec, flags] else 'after'
        different.append((sec, b'(the section of several variables)', f'{side}: alignment {alignment(flags)}, flags {flags:#x}'))
    for key in sorted(set(a.pieces) | set(b.pieces)):
        what = how(a.pieces.get(key, []), b.pieces.get(key, []))
        if what:
            different.append((*key, what))
    return sum(map(len, a.pieces.values())), different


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
        count, different = compare(a, b)
    except (OSError, ValueError, IndexError, struct.error) as e:
        print(e)
        return 2
    if different:
        print(f'DIFFERENT: {len(different)} of {count} functions and data')
        for sec, name, what in different[:40]:
            print(f'  {sec.decode()}  {name.decode(errors="replace")[:200]}  ({what})')
        return 1
    if a.initializers() != b.initializers():
        print('DIFFERENT: the dynamic initializers run in another order')
        return 1
    print(f'the same code and data in another order: {count} functions and data')
    return 3


if __name__ == '__main__':
    sys.exit(main(sys.argv))
