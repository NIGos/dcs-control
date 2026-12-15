r"""Addresses of one of our own DLLs -> function, file and line, inline frames included, from a PDB (dbghelp through
ctypes, standard library only). For a payload flown without a PDB: build its commit again with /Zi and /DEBUG (code
unchanged), then same_code() proves that the built DLL's .text is the flown one's before any name is trusted.

  names(dll, rvas) -> {rva: [[function, file, line], ...]}   innermost inline frame first, the real function last
"""
import ctypes as C
import os
import struct


def sections(b):
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    n, opt = struct.unpack_from('<H', b, pe + 6)[0], struct.unpack_from('<H', b, pe + 20)[0]
    out = {}
    for i in range(n):
        o = pe + 24 + opt + 40 * i
        vs, va, rs, rp = struct.unpack_from('<IIII', b, o + 8)
        out[b[o:o + 8].rstrip(b'\0').decode()] = (va, vs, rp, rs)
    return out


def same_code(flown, built):
    """{'pdata': the two files have the same function table, 'longest': the longest run of differing .text bytes, 'diff', 'size'}.

    The .text of a rebuild differs from the flown one in RIP-relative displacements when .rdata or .data moved (paths,
    resources): runs of at most 4 bytes. The same code is: the same .pdata and no longer run."""
    a, b = open(flown, 'rb').read(), open(built, 'rb').read()
    sa, sb = sections(a), sections(b)

    def part(x, s, n):
        va, vs, p, rs = s[n]
        return va, x[p:p + min(vs, rs)]

    def starts(x, s):      # begin and end of every function (the unwind address moves with .rdata)
        raw = part(x, s, '.pdata')[1]
        return [struct.unpack_from('<II', raw, i) for i in range(0, len(raw) - 11, 12)]
    (va, x), (vb, y) = part(a, sa, '.text'), part(b, sb, '.text')
    out = {'pdata': va == vb and starts(a, sa) == starts(b, sb), 'size': len(x), 'diff': 0, 'longest': 0}
    if len(x) != len(y):
        return dict(out, pdata=False, longest=-1)
    run = 0
    for i in range(0, len(x), 4096):
        p, q = x[i:i + 4096], y[i:i + 4096]
        if p == q:
            run = 0
            continue
        for j in range(len(p)):
            run = run + 1 if p[j] != q[j] else 0
            out['diff'] += run > 0
            out['longest'] = max(out['longest'], run)
    return out


ANON = "`anonymous namespace'::"


class SYMBOL_INFO(C.Structure):
    _fields_ = [('SizeOfStruct', C.c_ulong), ('TypeIndex', C.c_ulong), ('Reserved', C.c_ulonglong * 2), ('Index', C.c_ulong),
                ('Size', C.c_ulong), ('ModBase', C.c_ulonglong), ('Flags', C.c_ulong), ('Value', C.c_ulonglong),
                ('Address', C.c_ulonglong), ('Register', C.c_ulong), ('Scope', C.c_ulong), ('Tag', C.c_ulong),
                ('NameLen', C.c_ulong), ('MaxNameLen', C.c_ulong), ('Name', C.c_char * 2048)]


class LINE64(C.Structure):
    _fields_ = [('SizeOfStruct', C.c_ulong), ('Key', C.c_void_p), ('LineNumber', C.c_ulong), ('FileName', C.c_char_p),
                ('Address', C.c_ulonglong)]


def names(dll, rvas):
    h = C.WinDLL('dbghelp')
    H, Q, D = C.c_void_p, C.c_ulonglong, C.c_ulong
    h.SymInitialize.argtypes = [H, C.c_char_p, C.c_int]
    h.SymLoadModuleEx.argtypes = [H, H, C.c_char_p, C.c_char_p, Q, D, H, D]
    h.SymLoadModuleEx.restype = Q
    h.SymAddrIncludeInlineTrace.argtypes = [H, Q]
    h.SymAddrIncludeInlineTrace.restype = D
    h.SymQueryInlineTrace.argtypes = [H, Q, D, Q, Q, C.POINTER(D), C.POINTER(D)]
    h.SymFromInlineContext.argtypes = [H, Q, D, C.POINTER(Q), C.POINTER(SYMBOL_INFO)]
    h.SymFromAddr.argtypes = [H, Q, C.POINTER(Q), C.POINTER(SYMBOL_INFO)]
    h.SymGetLineFromInlineContext.argtypes = [H, Q, D, Q, C.POINTER(D), C.POINTER(LINE64)]
    h.SymGetLineFromAddr64.argtypes = [H, Q, C.POINTER(D), C.POINTER(LINE64)]
    h.SymCleanup.argtypes = [H]
    proc = H(0x5751)
    h.SymSetOptions(0x2 | 0x10 | 0x200)      # undecorated names, lines, fail critical errors
    if not h.SymInitialize(proc, os.path.dirname(dll).encode('mbcs'), 0):
        raise OSError('SymInitialize')
    base = 0x180000000
    if not h.SymLoadModuleEx(proc, None, dll.encode('mbcs'), None, base, 0, None, 0):
        raise OSError(f'SymLoadModuleEx {dll}')

    def sym(addr, ctx):
        s, d = SYMBOL_INFO(), Q()
        s.SizeOfStruct, s.MaxNameLen = 88, 2047
        ok = h.SymFromInlineContext(proc, addr, ctx, C.byref(d), C.byref(s)) if ctx is not None else h.SymFromAddr(proc, addr, C.byref(d), C.byref(s))
        ln, dd = LINE64(), D()
        ln.SizeOfStruct = C.sizeof(LINE64)
        lk = (h.SymGetLineFromInlineContext(proc, addr, ctx, 0, C.byref(dd), C.byref(ln)) if ctx is not None
              else h.SymGetLineFromAddr64(proc, addr, C.byref(dd), C.byref(ln)))
        return [s.Name.decode('utf-8', 'replace').replace(ANON, '') if ok else '?',
                os.path.basename(ln.FileName.decode('mbcs')) if lk and ln.FileName else '', ln.LineNumber if lk else 0]
    out = {}
    for r in sorted(set(rvas)):
        a = base + r
        chain = []
        n = h.SymAddrIncludeInlineTrace(proc, a)
        if n:
            ctx, idx = D(), D()
            if h.SymQueryInlineTrace(proc, a, 0, a, a, C.byref(ctx), C.byref(idx)):
                chain = [sym(a, ctx.value + i) for i in range(n)]
        chain.append(sym(a, None))
        out[r] = chain
    h.SymCleanup(proc)
    return out
