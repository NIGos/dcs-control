"""DXBC container reader and thin wrappers over the Windows d3dcompiler_47.dll (official, System32).

Pure Python for the container (chunks, version token, RDEF reflection, signatures, STAT counters), ctypes for
D3DDisassemble / D3DCompile. No ED material lives in this file or its tests: the tests compile our own HLSL.

Ids, the same ones the payload and the earlier rounds use:
  id        the container's own checksum, bytes 4..19 as hex (early_shaders.h creation record, fxo-sweep blobs/,
            gpu-review live\\shaders, gap\\shaders file names)
  shex_fnv  FNV-1a 64 of the SHEX/SHDR chunk payload (chain_fast.h ShexChunk + Fnv64: how the payload pins code)
"""
import ctypes
import hashlib
import struct

STAGES = {0: 'ps', 1: 'vs', 2: 'gs', 3: 'hs', 4: 'ds', 5: 'cs'}
# D3D_SHADER_INPUT_TYPE
RES_TYPES = {0: 'cbuffer', 1: 'tbuffer', 2: 'texture', 3: 'sampler', 4: 'uav_rwtyped', 5: 'structured',
             6: 'uav_rwstructured', 7: 'byteaddress', 8: 'uav_rwbyteaddress', 9: 'uav_append_structured',
             10: 'uav_consume_structured', 11: 'uav_rwstructured_with_counter', 12: 'rtaccel', 13: 'uav_feedback'}
# D3D_SRV_DIMENSION
RES_DIMS = {0: 'unknown', 1: 'buffer', 2: 'tex1d', 3: 'tex1darray', 4: 'tex2d', 5: 'tex2darray', 6: 'tex2dms',
            7: 'tex2dmsarray', 8: 'tex3d', 9: 'texcube', 10: 'texcubearray', 11: 'bufferex'}
COMP_TYPES = {0: 'unknown', 1: 'uint', 2: 'int', 3: 'float'}
# STAT chunk, in file order (Wine d3dcompiler reflection.c d3dcompiler_parse_stat); the first 22 dwords.
STAT_FIELDS = ['instr', 'temps', 'defs', 'dcls', 'float_ops', 'int_ops', 'uint_ops', 'static_flow', 'dyn_flow',
               'macro_ops', 'temp_arrays', 'array_ops', 'cut_ops', 'emit_ops', 'tex_normal', 'tex_load', 'tex_cmp',
               'tex_bias', 'tex_grad', 'mov_ops', 'movc_ops', 'conv_ops']


class DxbcError(ValueError):
    pass


def fnv64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def _cstr(buf, off):
    if off <= 0 or off >= len(buf):
        return ''
    end = buf.find(b'\0', off)
    if end < 0:
        end = len(buf)
    return buf[off:end].decode('latin1')


def chunks(blob):
    """{fourcc: payload bytes} of a DXBC container (first chunk of each fourcc)."""
    if len(blob) < 32 or blob[:4] != b'DXBC':
        raise DxbcError('not a DXBC container')
    total, count = struct.unpack_from('<II', blob, 24)
    if total > len(blob) or count > 64 or 32 + 4 * count > len(blob):
        raise DxbcError('bad container header')
    out = {}
    for i in range(count):
        (off,) = struct.unpack_from('<I', blob, 32 + 4 * i)
        if off + 8 > len(blob):
            raise DxbcError('chunk offset out of range')
        fourcc = blob[off:off + 4].decode('latin1')
        (size,) = struct.unpack_from('<I', blob, off + 4)
        if off + 8 + size > len(blob):
            raise DxbcError('chunk size out of range')
        out.setdefault(fourcc, blob[off + 8:off + 8 + size])
    return out


def shader_id(blob):
    return blob[4:20].hex()


def code_chunk(ch):
    return ch.get('SHEX') or ch.get('SHDR')


def version(code):
    (tok,) = struct.unpack_from('<I', code, 0)
    return STAGES.get(tok >> 16, '?%d' % (tok >> 16)), (tok >> 4) & 0xF, tok & 0xF


def parse_stat(stat):
    n = min(len(stat) // 4, len(STAT_FIELDS))
    vals = struct.unpack_from('<%dI' % n, stat, 0)
    return dict(zip(STAT_FIELDS, vals))


def parse_signature(data, fourcc):
    """Elements of ISGN/OSGN/PCSG (24 B), OSG5 (28 B), ISG1/OSG1/PSG1 (32 B)."""
    if len(data) < 8:
        return []
    count, _ = struct.unpack_from('<II', data, 0)
    size = 32 if fourcc.endswith('1') else 28 if fourcc == 'OSG5' else 24
    out = []
    for i in range(count):
        p = 8 + i * size
        if p + size > len(data):
            break
        stream = 0
        if size != 24:
            (stream,) = struct.unpack_from('<I', data, p)
            p += 4
        name_off, sem_idx, sysval, ctype, reg = struct.unpack_from('<5I', data, p)
        mask, rw = data[p + 20], data[p + 21]
        out.append({'semantic': _cstr(data, name_off), 'index': sem_idx, 'sysval': sysval,
                    'type': COMP_TYPES.get(ctype, str(ctype)), 'register': reg, 'mask': mask, 'rw_mask': rw,
                    'stream': stream})
    return out


def _parse_type(rdef, off):
    if off <= 0 or off + 16 > len(rdef):
        return {}
    cls, typ, rows, cols, elems, members = struct.unpack_from('<6H', rdef, off)
    return {'class': cls, 'type': typ, 'rows': rows, 'cols': cols, 'elements': elems, 'members': members}


def parse_rdef(rdef):
    """Constant buffers (with variables) and bound resources; {} when the chunk is stripped."""
    if len(rdef) < 28:
        return {'cbuffers': [], 'resources': [], 'creator': ''}
    cb_count, cb_off, res_count, res_off, ver, flags, creator = struct.unpack_from('<7I', rdef, 0)
    major = (ver >> 8) & 0xFF  # target version: minor in byte 0, major in byte 1, program type above
    minor = ver & 0xFF
    var_size = 24
    res_size = 40 if (major, minor) >= (5, 1) else 32
    if major >= 5 and len(rdef) >= 60 and rdef[28:32] == b'RD11':
        # RD11 header: magic, header size, cbuffer / resource / variable / type / member desc sizes
        _, _cb, rs, vs, _ty, _mem = struct.unpack_from('<6I', rdef, 32)
        var_size, res_size = vs or 40, rs or res_size
    cbs = []
    for i in range(cb_count):
        p = cb_off + 24 * i
        if p + 24 > len(rdef):
            break
        name, nvar, var_off, size, cflags, ctype = struct.unpack_from('<6I', rdef, p)
        variables = []
        for j in range(nvar):
            q = var_off + var_size * j
            if q + 24 > len(rdef):
                break
            vname, start, vsize, vflags, type_off, _default = struct.unpack_from('<6I', rdef, q)
            variables.append({'name': _cstr(rdef, vname), 'offset': start, 'size': vsize,
                              'used': bool(vflags & 2), 'type': _parse_type(rdef, type_off)})
        cbs.append({'name': _cstr(rdef, name), 'size': size, 'type': ctype, 'variables': variables})
    res = []
    for i in range(res_count):
        p = res_off + res_size * i
        if p + 32 > len(rdef):
            break
        name, itype, rtype, dim, samples, bind, count, rflags = struct.unpack_from('<8I', rdef, p)
        res.append({'name': _cstr(rdef, name), 'kind': RES_TYPES.get(itype, str(itype)),
                    'dim': RES_DIMS.get(dim, str(dim)), 'bind': bind, 'count': count})
    return {'cbuffers': cbs, 'resources': res, 'creator': _cstr(rdef, creator)}


def parse(blob):
    """Everything the catalog keeps about one container (no disassembly)."""
    ch = chunks(blob)
    code = code_chunk(ch)
    if code is None:
        raise DxbcError('no SHEX/SHDR chunk')
    stage, major, minor = version(code)
    info = {
        'id': shader_id(blob),
        'sha256': hashlib.sha256(blob).hexdigest(),
        'bytes': len(blob),
        'stage': stage,
        'sm': '%d.%d' % (major, minor),
        'shex_bytes': len(code),
        'shex_fnv': '%016x' % fnv64(code),
        'chunks': sorted(ch.keys()),
        'stat': parse_stat(ch['STAT']) if 'STAT' in ch else {},
        'rdef': parse_rdef(ch['RDEF']) if 'RDEF' in ch else {'cbuffers': [], 'resources': [], 'creator': ''},
    }
    for key, names in (('inputs', ('ISG1', 'ISGN')), ('outputs', ('OSG1', 'OSG5', 'OSGN')),
                       ('patch_consts', ('PSG1', 'PCSG'))):
        info[key] = []
        for n in names:
            if n in ch:
                info[key] = parse_signature(ch[n], n)
                break
    return info


# ---------------------------------------------------------------------------
# d3dcompiler_47 (Windows' own copy in System32)
# ---------------------------------------------------------------------------
_lib = None


def _d3dc():
    global _lib
    if _lib is None:
        _lib = ctypes.WinDLL('d3dcompiler_47.dll')
        _lib.D3DDisassemble.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint, ctypes.c_char_p,
                                        ctypes.POINTER(ctypes.c_void_p)]
        _lib.D3DDisassemble.restype = ctypes.c_long
        _lib.D3DCompile.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_void_p,
                                    ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint, ctypes.c_uint,
                                    ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_void_p)]
        _lib.D3DCompile.restype = ctypes.c_long
    return _lib


def _blob_bytes(ptr):
    """Bytes of an ID3DBlob (vtable: QI, AddRef, Release, GetBufferPointer, GetBufferSize); releases it."""
    if not ptr:
        return b''
    vt = ctypes.cast(ctypes.cast(ptr, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    proto_p = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)
    proto_s = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)
    proto_r = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)
    p = proto_p(vt[3])(ptr)
    n = proto_s(vt[4])(ptr)
    data = ctypes.string_at(p, n)
    proto_r(vt[2])(ptr)
    return data


def disassemble(blob, flags=0):
    out = ctypes.c_void_p()
    buf = ctypes.create_string_buffer(bytes(blob), len(blob))
    hr = _d3dc().D3DDisassemble(buf, len(blob), flags, None, ctypes.byref(out))
    if hr < 0:
        raise DxbcError('D3DDisassemble failed 0x%08x' % (hr & 0xFFFFFFFF))
    return _blob_bytes(out).rstrip(b'\0').decode('latin1')


def compile_hlsl(src, entry, target, flags=0, defines=None):
    """D3DCompile; returns (bytecode, messages). Raises DxbcError on failure."""
    data = src.encode('utf-8')
    macro_arr = None
    if defines:
        class Macro(ctypes.Structure):
            _fields_ = [('Name', ctypes.c_char_p), ('Definition', ctypes.c_char_p)]
        items = [Macro(k.encode(), str(v).encode()) for k, v in defines.items()] + [Macro(None, None)]
        macro_arr = (Macro * len(items))(*items)
    code, err = ctypes.c_void_p(), ctypes.c_void_p()
    hr = _d3dc().D3DCompile(data, len(data), b'qv_src', ctypes.cast(macro_arr, ctypes.c_void_p) if macro_arr else None,
                            None, entry.encode(), target.encode(), flags, 0, ctypes.byref(code), ctypes.byref(err))
    msgs = _blob_bytes(err).rstrip(b'\0').decode('latin1', 'replace')
    if hr < 0:
        raise DxbcError('D3DCompile failed 0x%08x: %s' % (hr & 0xFFFFFFFF, msgs))
    return _blob_bytes(code), msgs


def asm_stats(asm_text):
    """Counts read from a disassembly: what the cost notes need (samples, discards, loops, branches)."""
    ops = []
    for ln in asm_text.splitlines():
        s = ln.strip()
        if not s or s.startswith('//') or not s[0].isalpha():
            continue
        op = s.split()[0].split('(')[0]
        if op.startswith('dcl_') or op[:3] in ('ps_', 'vs_', 'gs_', 'hs_', 'ds_', 'cs_'):
            continue
        ops.append(op)

    def count(pred):
        return sum(1 for o in ops if pred(o))
    return {
        'asm_ops': len(ops),
        'samples': count(lambda o: o.startswith('sample') or o.startswith('gather')),
        'loads': count(lambda o: o.startswith('ld')),
        'discards': count(lambda o: o.startswith('discard')),
        'loops': count(lambda o: o == 'loop'),
        'ifs': count(lambda o: o.startswith('if_')),
        'transc': count(lambda o: o in ('exp', 'log', 'sqrt', 'rsq', 'rcp', 'sincos', 'div')),
    }
