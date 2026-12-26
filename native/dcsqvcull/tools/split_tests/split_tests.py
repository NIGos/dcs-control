# Splits the suite's one main file, test_main.cpp as a commit has it, into the parts of the suite: test/part_<name>.cpp.
#   py -3 -I -X utf8 native/dcsqvcull/tools/split_tests/split_tests.py <commit>
# Groups, *_ONLY switches and includes move as they stand; the costs come from that commit's qv_shard.h, the test headers
# from the working tree. For a branch that still changed test_main.cpp: merge, run this with that side's commit, delete
# test_main.cpp again and look at the difference. It stops when a group would be lost or be there twice.
import glob
import os
import re
import subprocess
import sys

PARTS = {  # part: the headers whose groups it runs; every other header belongs to base
    'models': 'shadow_inst shadow_tex gb_inst shadow_batch shadow_plan par_upload direct_upload gb_batch deferred_rec shadow_rec '
              'gb_rec gb_rec_cockpit gb_rec_count fwd_rec_count fwd_split robustness long_session r133 dxgi_trim r59_inst_map r144',
    'resolve': 'dcs_install resolve_test resolve_report robust_s1 robust_s2 robust_s45 dcs2933 robust_s3 robust_w1b robust_w2 '
               'robust_wm robust_s6 robust_s7 srv_tail_trim vert_items prefetch_fix fx_skip',
    'terrain': 'terrain_census terrain_rec terrain_rec_q23 terrain_hold empty_item_skip empty_item_vert empty_item_late '
               'empty_item_skip_bench terrain_hold_ride empty_oracle empty_item_cascade empty_item_joint scope_counters '
               'terrain_slots terrain_own zero_tiles clip_watch clip_tiles empty_skip empty_skip_live empty_skip2',
    'view': 'fixation_depth r94 scene_cut far_depth r84 cockpit_mask cockpit_ipd eye_line perception_only three_views r95 r95_tone '
            'r95_pipe r95_hw r99 r101 r64 r126 overhead_audit periph_census periph_lod',
    'colour': 'night_tone color_grade color_mode vrfx r111 star_size view_fix small_exact2 rt_measure rt_lean small_rt2 '
              'hook_lean payload_lean r62_night_tone r62_vrfx_gap',
    'dlss': 'r122 focus_twin r130 r132 dlss_golden dlss_rig dlss_parts dlss_shader_bench dlss_repair_quality dlss_cost '
            'dlss_lifecycle dlss_validate dlss_repair_perf dlss_inject_perf per_eye_pass per_eye_live vrs_probe',
    'trees': 'early_shaders vb_spread vb_pin vb_pin_hw bb_pack bb_pack_flat shelved_build tree_cull_observe tree_cull '
             'tree_cull_perf shader_source terrain_plan',
    'cull': 'compute_cull_observe sps_terrain compute_cull compute_cull_lever all_levers',
    'device': 'split_filter r146 r61 ctx_guard chain_fast chain_derive shader_fast asub_grid gpu_pass_timing upload_capture '
              'w1_water water_merge cube_overlap late_run cascade_cache vram_count pass_flush pass_ident gap_attrib gap '
              'view_profile frame_start shcat cb_share',
    'audio': 'audio',
}
ORDER = ['base', 'resolve', 'models', 'terrain', 'view', 'colour', 'dlss', 'trees', 'cull', 'device', 'audio']
# Groups that share state in a process, or whose first name says nothing about their header.
FORCE = {'"vbpinhw"': 'trees', '"shadow tex pure"': 'models', '"shadow tex ngmodel"': 'models', '"gbbtest build"': 'models',
         '"gbbtest"': 'models', '"profiler"': 'base', '"allocator slabs"': 'base', '"diagtest"': 'base',
         'EarlyFixationTick': 'view', 'g_testHistoryGap': 'dlss'}
# Headers a header takes something from without a namespace that says so.
NEEDS = {'r83_test.h': ['vrfx_test.h'], 'all_levers_test.h': ['upload_capture.h'], 'compute_cull_lever_test.h': ['upload_capture.h'],
         'compute_cull_observe_test.h': ['upload_capture.h'], 'empty_item_skip_test.h': ['upload_capture.h'],
         'w1_water_test.h': ['upload_capture.h']}
EXPORTS = 'Global scope: it exports functions of its own.'
GLOBAL = {'far_depth_test.h': EXPORTS, 'scene_cut_test.h': EXPORTS, 'r146_test.h': EXPORTS,
          'cockpit_ipd_test.h': 'Global scope: its stand-in DCS classes are recognised by their RTTI names, which an unnamed namespace changes.'}
TITLE = {
    'base': 'the small groups of the core: frustum, heap, allocator, log, ini, threads, governor',
    'resolve': 'finding places in the DCS modules', 'models': 'shadow and G-buffer instancing, their recorders',
    'terrain': 'terrain items and empty draws', 'view': 'depth, masks, the cockpit, symbology',
    'colour': 'colour and tone, stars, view fixes, the lean paths', 'dlss': 'DLSS and the per-eye passes',
    'trees': 'billboards and trees', 'cull': 'ComputeCull, StereoTerrain and every lever at once',
    'device': 'the device hooks: filters, chains, passes, gap analysis', 'audio': 'binaural audio'}
EARLY = {'base': '''int Early(int argc, char** argv) {
  if (const int rc = writerstest::Child(argc, argv); rc >= 0) return rc;  // a process patch_writers_test.h started
  r90::NoteRingAtLoad();  // R115 (L2): the async log ring before any test (checked in r90::AsyncLog)
  return -1;
}
''', 'resolve': '''int Early(int, char**) {
  // QV_RESOLVE_REPORT=1 (or a file path): the offline resolve report of the installed DCS (resolve_report.h); no test.
  const char* const out = getenv("QV_RESOLVE_REPORT");
  return out ? rreport::Main(out) : -1;
}
'''}

REV = sys.argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
os.chdir(os.path.join(HERE, '..', '..', 'test'))


def at(f):
    r = subprocess.run(['git', 'show', f'{REV}:./{f}'], capture_output=True, check=True)
    return r.stdout.decode('utf8').replace('\r\n', '\n')


def rd(f):
    with open(f, encoding='utf8', errors='replace') as h:
        return h.read()


def bare(s):  # without strings and comments
    s = re.sub(r'"(\\.|[^"\\])*"', '""', s)
    s = re.sub(r"'(\\.|[^'\\])'", "' '", s)
    return re.sub(r'//.*', '', s)


L = at('test_main.cpp').split('\n')


def line(what, a=0):
    return next(i for i in range(a, len(L)) if what in L[i])


INC = re.compile(r'#include "([\w./]+)"')
inc0 = line('#include "dcs_install.h"')
sw0 = line('getenv("QV_RESOLVE_ONLY")')
inc1 = max(i for i in range(inc0, sw0) if L[i].startswith('#include "')) + 1
if L[inc1].startswith('#endif'):
    inc1 += 1
groups0 = line('potest::EarlyFixationTick();')
end = line('  qvshard::Report();')

includes, cond, cur = {}, {}, None
for l in L[inc0:inc1]:
    if l.startswith('#if'):
        cur = l
    elif l.startswith('#endif'):
        cur = None
    elif INC.match(l):
        includes[INC.match(l)[1]] = l
        if cur:
            cond[INC.match(l)[1]] = cur
hdrs = list(includes)

part = {}
for p, hs in PARTS.items():
    for h in hs.split():
        for x in (h + '.h', h + '_test.h'):
            if x in includes:
                part.setdefault(x, p)
for h in hdrs:
    part.setdefault(h, 'base')

# Which header a namespace comes from, and which headers a header needs.
plain, own_sub = {}, {}
for h in hdrs:
    t = re.sub(r'//.*', '', rd(h))
    for m in re.findall(r'#include "(\w+\.h)"', t):
        if m in includes:
            own_sub.setdefault(h, []).append(m)
        elif os.path.exists(m):
            t += re.sub(r'//.*', '', rd(m))
    plain[h] = t
SPACE = re.compile(r'^(?:inline )?namespace ([\w:]+)\s*\{', re.M)
src = ''.join(re.sub(r'//.*', '', rd(f)) for f in glob.glob('../src/**/*', recursive=True) if f.endswith(('.h', '.inc')))
src_spaces = set(re.findall(r'^\s*namespace (\w+)', src, re.M))
spaces, test_spaces = {}, {}
for h in hdrs:
    for m in SPACE.findall(plain[h]):
        for k in m.split('::'):
            spaces.setdefault(k, []).append(h)
    for m in re.findall(r'^\s*(?:inline )?namespace ([\w:]+)\s*\{', plain[h], re.M):
        for k in m.split('::'):
            if k not in src_spaces:
                test_spaces.setdefault(k, []).append(h)
harness = set(re.findall(r'^\s*namespace (\w+)', '\n'.join(L[:inc0]), re.M))
needs = {}
for i, h in enumerate(hdrs):
    t, d = plain[h], set()
    mine = {k for k, v in test_spaces.items() if h in v}
    alias = set(re.findall(r'namespace (\w+)\s*=', t))
    for n, x in set(re.findall(r'(?<![\w:])(\w+)::(\w+)', t)):
        if n not in test_spaces or n in alias:
            continue
        for g in test_spaces[n]:
            if g != h and hdrs.index(g) < i and re.search(r'\b' + x + r'\b', plain[g]) and not (
                    n in mine and re.search(r'\b' + x + r'\b', t.replace(n + '::' + x, ''))):
                d.add(g)
    for n in re.findall(r'using namespace (\w+)', t) + re.findall(r'namespace \w+\s*=\s*(\w+)', t):
        d.update(g for g in test_spaces.get(n, []) if g != h and hdrs.index(g) < i)
    for n in mine:  # a namespace opened again takes what the earlier header put there
        d.update(g for g in test_spaces[n] if g != h and hdrs.index(g) < i and re.search(r'^namespace ' + n, t, re.M)
                 and re.search(r'^namespace ' + n, plain[g], re.M))
    needs[h] = d | set(NEEDS.get(h, [])) | set(own_sub.get(h, []))


def close(hs):
    seen, q = set(), list(hs)
    while q:
        h = q.pop()
        if h not in seen and h in includes:
            seen.add(h)
            q += needs[h]
    return [h for h in hdrs if h in seen]


def statements(a, b):
    out, cur, depth, pp = [], [], 0, 0
    for i in range(a, b):
        s = bare(L[i])
        pp += s.startswith('#if')
        cur.append(L[i])
        depth += s.count('{') - s.count('}') + s.count('(') - s.count(')')
        pp -= s.startswith('#endif')
        t = s.strip()
        if depth or pp or not t or (t.startswith('if (') and t.endswith(')')) or not (t.endswith((';', '}')) or t.startswith('#endif')):
            continue
        if next((bare(L[j]).strip() for j in range(i + 1, b) if bare(L[j]).strip()), '').startswith('else'):
            continue
        out.append('\n'.join(cur))
        cur = []
    assert not bare('\n'.join(cur)).strip(), cur[:3]
    return out


def used(t):
    r = []
    for n in re.findall(r'(?<![\w:])(\w+)::', bare(t)):
        if n in spaces and n not in harness:
            r += [h for h in spaces[n] if h not in r]
    return r


def owner(t, names=()):
    u = used(t)
    for n in names if u else ():  # the namespace named like the group first
        k = n.split('::')[0].split()[0]
        if k in spaces:
            return part[spaces[k][0]]
    return part[u[0]] if u else 'base'


GROUP = re.compile(r'Qv\w*Group(?:With)?\("([^"]+)"')
switches, groups = {p: [] for p in ORDER}, {p: [] for p in ORDER}
need, names = {p: set() for p in ORDER}, {p: [] for p in ORDER}
for t in statements(sw0, groups0):
    if 'getenv' not in bare(t):
        assert re.search(r'NoteRingAtLoad|StartTestLoad|gpuguard::Start', t), 'not a switch: ' + t[:200]
        continue
    p = owner(t)
    switches[p].append(t)
    need[p].update(used(t))
body = statements(groups0, end)
for t in body:
    if 'g_prewarmOn = false' in t:
        continue  # every part: qv_main.h
    n = GROUP.findall(t)
    p = next((v for k, v in FORCE.items() if k in t), None) or owner(t, n)
    groups[p].append(t)
    need[p].update(used(t))
    names[p] += n

shard = at('qv_shard.h')
cost_table = shard[shard.index('const Cost kCosts[]'):]
costs = {a: int(b) for a, b in re.findall(r'\{"([^"]+)", (\d+)\}', cost_table[:cost_table.index('};')])}


def table(items):
    rows, cur = [], '   '
    for i in items:
        if len(cur) + len(i) + 2 > 126:
            rows.append(cur)
            cur = '   '
        cur += ' ' + i + ','
    return '\n'.join(rows + [cur])


def include_block(hs):
    out, inside, guard = [], False, None
    for h in hs:
        if guard and cond.get(h) != guard:
            out.append('#endif')
            guard = None
        if h in GLOBAL:
            if inside:
                out.append('}  // namespace')
                inside = False
            out += ['// ' + GLOBAL[h], includes[h]]
            continue
        if not inside:
            out.append('namespace {')
            inside = True
        if h in cond and guard is None:
            guard = cond[h]
            out.append(guard)
        out.append(includes[h])
    if guard:
        out.append('#endif')
    return '\n'.join(out + ([''] if inside else ['', 'namespace {', '']))


for p in ORDER:
    hs = close(need[p] | {h for h in hdrs if part[h] == p and p != 'base'})
    t = f'// DcsQvCullTests, part {p}: {TITLE[p]}.\n// The parts and what they share: qv_test.h.\n#include "qv_test.h"\n\n'
    t += '// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.\n'
    t += include_block(hs) + '\n// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).\n'
    t += 'const qvshard::Cost kCosts[] = {\n' + table(f'{{"{n}", {costs[n]}}}' for n in names[p] if n in costs) + '\n};\n'
    sw = '\n'.join(switches[p])
    sw = re.sub(r'\n    PrintSummary\(\);\n    return g_fail \? 1 : 0;', '\n    return true;', sw)
    t += '\n' + EARLY.get(p, '') + '// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.\nbool Switches() {\n'
    t += sw + ('\n' if sw else '') + '  return false;\n}\n\nvoid Groups() {\n' + '\n'.join(groups[p]) + '\n}\n\n}  // namespace\n\n'
    t += 'int main(int argc, char** argv) {\n  qvmain::Part p;\n  p.Costs(kCosts);\n'
    t += '  p.early = &Early;\n' if p in EARLY else ''
    t += '  p.devices = false;  // no device of its own: the program does not import d3d11.dll\n' if p == 'audio' else ''
    t += '  p.switches = &Switches;\n  p.groups = &Groups;\n  return qvmain::Run(argc, argv, p);\n}\n'
    t = t.replace('strstr(line, "test_main.exe")', 'strstr(line, ExeNameA().c_str())')
    with open(f'part_{p}.cpp', 'w', encoding='utf8', newline='\r\n') as h:
        h.write(t)
    print(f'{p}: {len(names[p])} groups, {len(switches[p])} switches, {len(hs)} headers')

want = [n for t in body for n in GROUP.findall(t)]
got = [n for p in ORDER for n in names[p]]
assert sorted(want) == sorted(got) and len(set(got)) == len(got), 'groups lost or twice: ' + str(set(want) ^ set(got))
print(len(got), 'groups; costs that name no group:', sorted(set(costs) - set(got)))
