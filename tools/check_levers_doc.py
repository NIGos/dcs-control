"""Check that docs/LEVERS.md has a row for every ini key. Usage: py -3 -I tools/check_levers_doc.py [--root DIR] [--list]

Every ini key the app writes and every key the native components read must be named in docs/LEVERS.md, so no lever is
lost. The keys come from:
  app        scripts/written-keys.txt (writer, section, key: DcsVr.Tests makes it from ConfigurationWriters.cs over
             profiles that turn every optional block on) and the [AudioTest] section of src/DcsVr.Core/CockpitSpaceTest.cs.
  DcsQvCull  native/dcsqvcull/src (tests excluded): an L"<section>", L"<key>" pair as a call's first arguments (after an
             optional ini argument), a local lambda that names the section itself (clampKey), color_grade.h's
             [ColorFix] / [ColorEnhanced] keys (IniD / IniI with the section variable), the retired keys of
             main/config.inc (kRetiredKeys), and [Audio] from native/binaural/include/binaural_config.h's key table.
  OFXR       the added lines of patches/ofxr-djules75/*.patch and patches/ofxr/*.patch: read_ofxr_switch(dir, L"<key>"),
             GetPrivateProfile*W(L"<section>", L"<key>", ...), find(L"<key>") and the key lists of the live watcher.
  Cheeky     scripts/patch-cheeky.py and patches/cheeky: CHEEKY_SETTING("<key>", ...) and get_config_value(.., "<key>").
  Quad Views the added lines of patches/quadviews/*.patch: name == "<key>".
A key with a section must appear in LEVERS.md after its "[Section]" in the same table cell (or as `Section.Key`); a key
without one (OFXR, Cheeky, Quad Views, the colour keys) must appear as a word. IGNORED lists pure plumbing keys, each with
its reason. Every MEASUREMENTS.md#anchor link in LEVERS.md must name an anchor docs/MEASUREMENTS.md defines (an
<a id> tag or a heading). Exit 0: every key is documented and every link resolves; 1: the problems are listed.
Standard library only.
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE_EXT = ('.h', '.hpp', '.inc', '.cpp', '.c')

# Keys that are plumbing, not levers: (section or None, key) -> reason. Each needs a reason.
IGNORED = {
    ('Cheeky', 'SchemaVersion'): "Cheeky's ini format version, not a setting",
    ('AudioTest', 'Active'): 'listening-test state written by DcsVr.Cli audio-test, not a lever',
    ('AudioTest', 'Seed'): 'listening-test state written by DcsVr.Cli audio-test, not a lever',
    ('AudioTest', 'Trials'): 'listening-test state written by DcsVr.Cli audio-test, not a lever',
    ('AudioTest', 'Level'): 'listening-test state written by DcsVr.Cli audio-test, not a lever',
}


def read(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()


def source_files(folder):
    """Source files under folder, tests excluded (the same filter as scripts/check-written-keys.ps1)."""
    for dirpath, _, names in os.walk(folder):
        for name in names:
            full = os.path.join(dirpath, name)
            rel = full[len(folder):].replace('\\', '/')
            if not name.endswith(SOURCE_EXT):
                continue
            if re.search(r'(?i)/(tests?|third_party|external)/|test|harness|fake', rel):
                continue
            yield full


def added_lines(folder, suffix='.patch'):
    """The added lines of every patch in folder, joined (a call split over lines stays one text)."""
    out = []
    if not os.path.isdir(folder):
        return ''
    for name in sorted(os.listdir(folder)):
        if not name.endswith(suffix):
            continue
        for line in read(os.path.join(folder, name)).splitlines():
            if line.startswith('+') and not line.startswith('+++'):
                out.append(line[1:])
    return '\n'.join(out)


# ---- key sources ------------------------------------------------------------------------------------------------------

def app_keys(root):
    """(component, section, key) the app writes."""
    keys = set()
    listed = os.path.join(root, 'scripts', 'written-keys.txt')
    for line in read(listed).splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        parts = line.split('\t')
        if len(parts) >= 3:
            keys.add((parts[0], parts[1], parts[2]))
    # DcsCpuOpt.ini (dcs_cpu_opt.dll) is not in written-keys.txt: its raw string in ConfigurationWriters.cs.
    writers = os.path.join(root, 'src', 'DcsVr.Core', 'ConfigurationWriters.cs')
    if os.path.exists(writers):
        m = re.search(r'\[DcsCpuOpt\](.*?)"""', read(writers), re.S)
        if m:
            for k in re.findall(r'^\s*(\w+)=', m.group(1), re.M):
                keys.add(('CpuOpt', 'DcsCpuOpt', k))
    test = os.path.join(root, 'src', 'DcsVr.Core', 'CockpitSpaceTest.cs')
    if os.path.exists(test):
        text = read(test)
        if re.search(r'Section\s*=\s*"AudioTest"', text):
            for k in re.findall(r'\\n(\w+)=', text):
                keys.add(('DcsQvCull', 'AudioTest', k))
    return keys


PAIR = re.compile(r'(?<![\w.])(?!WritePrivateProfile)(\w+)\(\s*(?:\w+(?:\.c_str\(\))?,\s*)?L"(\w+)",\s*L"(\w+)"')
LAMBDA = re.compile(r'auto\s+(\w+)\s*=\s*\[[^\]]*\]\s*\(\s*const\s+wchar_t\s*\*\s*(\w+)[^)]*\)\s*(?:->\s*[\w:<>]+\s*)?\{(.*?)\};', re.S)
RETIRED = re.compile(r'\{\s*L"(\w+)",\s*L"(\w+)",\s*kRet\w*')
GRADE = re.compile(r'\bIni[DI]\(\s*ini,\s*s,\s*L"(\w+)"')
AUDIO_TABLE = re.compile(r'\{\s*L"(\w+)",\s*KeyType::')


def engine_reads(root):
    """(section, key) the engine module reads; section None when the source names it through a variable."""
    reads = set()
    src = os.path.join(root, 'native', 'dcsqvcull', 'src')
    for path in source_files(src):
        text = read(path)
        for m in PAIR.finditer(text):
            reads.add((m.group(2), m.group(3)))
        defs = list(LAMBDA.finditer(text))
        for i, d in enumerate(defs):
            name, param = d.group(1), re.escape(d.group(2))
            sec = re.search(r'L"(\w+)",\s*' + param + r'\b', d.group(3))
            if not sec:
                continue
            end = len(text)
            for later in defs[i + 1:]:
                if later.group(1) == name:
                    end = later.start()
                    break
            for c in re.finditer(r'(?<![\w.])' + re.escape(name) + r'\(\s*L"(\w+)"', text[d.end():end]):
                reads.add((sec.group(1), c.group(1)))
        for m in RETIRED.finditer(text):
            reads.add((m.group(1), m.group(2)))
        if os.path.basename(path) == 'color_grade.h':
            for k in GRADE.findall(text):
                reads.add(('ColorFix', k))
                reads.add(('ColorEnhanced', k))
    audio = os.path.join(root, 'native', 'binaural', 'include', 'binaural_config.h')
    if os.path.exists(audio):
        for k in AUDIO_TABLE.findall(read(audio)):
            reads.add(('Audio', k))
    # Only real ini sections: a pair whose first literal is lower case is a log or file name, not a section.
    return {(s, k) for s, k in reads if s[:1].isupper()}


OFXR_SWITCH = re.compile(r'read_ofxr_\w+\(\s*\w+\s*,\s*L"(\w+)"')
OFXR_PROFILE = re.compile(r'GetPrivateProfile\w*W\(\s*L"(ofxr|overlay|diagnostics)"\s*,\s*L"(\w+)"')
OFXR_FIND = re.compile(r'(?<![\w.])find\(\s*L"(\w+)"\s*\)')
OFXR_LIST = re.compile(r'L"(\w+)"')
OFXR_VALUES = {'ofxr', 'overlay', 'diagnostics', 'off', 'on', 'upper_right', 'upper_left', 'lower_right', 'lower_left',
               'upper', 'lower', 'left', 'right', 'nvidia', 'fidelityfx', 'fast', 'medium', 'slow', 's', 'wb', 'rb',
               'fgdiag', 'position'}


def ofxr_keys(root):
    """(section or None, key) the OFXR patches read."""
    keys = set()
    text = added_lines(os.path.join(root, 'patches', 'ofxr-djules75')) + '\n' + added_lines(os.path.join(root, 'patches', 'ofxr'))
    for k in OFXR_SWITCH.findall(text):
        keys.add(('ofxr', k))
    for s, k in OFXR_PROFILE.findall(text):
        keys.add((s, k))
    for k in OFXR_FIND.findall(text):
        keys.add(('ofxr', k))
    # Key lists (the live watcher's start-only / live sets, the [diagnostics] reads by a section variable): a run of
    # two or more wide snake_case literals, each followed by a comma or a closing brace.
    for m in re.finditer(r'(?:L"[a-z][a-z0-9]*_[a-z0-9_]+"\s*[,}]\s*){2,}', text):
        for k in OFXR_LIST.findall(m.group(0)):
            keys.add(('ofxr', k))
    # Multi-line GetPrivateProfile calls: section and key on the lines after the call.
    for m in re.finditer(r'GetPrivateProfile\w*W\(\s*L"(ofxr|overlay|diagnostics)",\s*L"(\w+)"', text, re.S):
        keys.add((m.group(1), m.group(2)))
    for m in re.finditer(r'GetPrivateProfile\w*W\(\s*\w+\s*,\s*L"(\w+)"', text):
        keys.add(('ofxr', m.group(1)))
    # [diagnostics] keys read by a section variable: L"<key>" alone on a line of a GetPrivateProfile call's arguments.
    for m in re.finditer(r'GetPrivateProfile\w*W\(\s*\n\s*(\w+|L"\w+")\s*,\s*\n?\s*L"(\w+)"', text):
        keys.add(('ofxr', m.group(2)))
    return {(s, k) for s, k in keys if k not in OFXR_VALUES}


def cheeky_keys(root):
    keys = set()
    texts = []
    script = os.path.join(root, 'scripts', 'patch-cheeky.py')
    if os.path.exists(script):
        texts.append(read(script))
    folder = os.path.join(root, 'patches', 'cheeky')
    if os.path.isdir(folder):
        for name in sorted(os.listdir(folder)):
            if 'test' in name:
                continue
            texts.append(read(os.path.join(folder, name)))
    for text in texts:
        for k in re.findall(r'CHEEKY_SETTING\(\s*"(\w+)"', text):
            keys.add(('Cheeky', k))
        for k in re.findall(r'get_config_value\(\s*\w+\s*,\s*\w+\s*,\s*"(\w+)"', text):
            keys.add(('Cheeky', k))
    return keys


def quadviews_keys(root):
    text = added_lines(os.path.join(root, 'patches', 'quadviews'))
    return {('QuadViews', k) for k in re.findall(r'\bname\s*==\s*"(\w+)"', text)}


def all_keys(root):
    """Every key to document: (component, section or None, key, qualified). qualified: the section must name it."""
    out = set()
    for comp, sec, key in app_keys(root):
        out.add((comp, sec, key, True))
    for sec, key in engine_reads(root):
        out.add(('DcsQvCull', sec, key, sec not in ('ColorFix', 'ColorEnhanced')))
    for sec, key in ofxr_keys(root):
        out.add(('Ofxr', sec, key, False))
    for _, key in cheeky_keys(root):
        out.add(('Cheeky', 'CheekyFoveatedDLSS', key, False))
    for _, key in quadviews_keys(root):
        out.add(('QuadViews', 'exe:DCS', key, False))
    return out


# ---- the document -----------------------------------------------------------------------------------------------------

SECTION = re.compile(r'\[([A-Za-z][A-Za-z0-9_:]*)\]')
WORD = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')


def documented(doc_text):
    """(pairs, words): pairs = (section lower, key lower) named after "[Section]" in one table cell or as Section.Key;
    words = every identifier in the document (lower case)."""
    pairs, words = set(), set()
    for w in WORD.findall(doc_text):
        words.add(w.lower())
    for line in doc_text.splitlines():
        for cell in line.split('|'):
            marks = list(SECTION.finditer(cell))
            for i, m in enumerate(marks):
                end = marks[i + 1].start() if i + 1 < len(marks) else len(cell)
                for w in WORD.findall(cell[m.end():end]):
                    pairs.add((m.group(1).lower(), w.lower()))
        for s, k in re.findall(r'\b([A-Za-z][A-Za-z0-9]*)\.([A-Za-z_][A-Za-z0-9_]*)\b', line):
            pairs.add((s.lower(), k.lower()))
    return pairs, words


def ignored(comp, sec, key):
    return (sec, key) in IGNORED or (comp, key) in IGNORED


def missing_keys(root, doc_path):
    pairs, words = documented(read(doc_path))
    missing = []
    for comp, sec, key, qualified in sorted(all_keys(root), key=lambda t: (t[0], t[1] or '', t[2])):
        if ignored(comp, sec, key):
            continue
        if qualified and sec:
            ok = (sec.lower(), key.lower()) in pairs
        else:
            ok = key.lower() in words
        if not ok:
            missing.append((comp, sec, key, qualified))
    # Collapse duplicates of one key (the app's and the module's view of the same [Section] Key).
    seen, out = set(), []
    for comp, sec, key, qualified in missing:
        tag = ((sec or '').lower(), key.lower())
        if tag in seen:
            continue
        seen.add(tag)
        out.append((comp, sec, key, qualified))
    return out


ANCHOR_LINK = re.compile(r'MEASUREMENTS\.md#([A-Za-z0-9_-]+)')
ANCHOR_ID = re.compile(r'<a\s+id="([^"]+)"')


def heading_anchor(title):
    """GitHub's anchor for a markdown heading."""
    s = re.sub(r'[^\w\- ]', '', title.strip().lower())
    return s.replace(' ', '-')


def measurement_anchors(text):
    """Every anchor MEASUREMENTS.md defines: explicit <a id> tags and its headings."""
    out = set(ANCHOR_ID.findall(text))
    for line in text.splitlines():
        if line.startswith('#'):
            out.add(heading_anchor(line.lstrip('#')))
    return out


def broken_links(doc_text, measurements_text):
    """MEASUREMENTS.md#anchor links in the doc that MEASUREMENTS.md does not define, in order, without repeats."""
    have = measurement_anchors(measurements_text)
    out = []
    for a in ANCHOR_LINK.findall(doc_text):
        if a not in have and a not in out:
            out.append(a)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--root', default=ROOT)
    ap.add_argument('--doc', default=None, help='default: <root>/docs/LEVERS.md')
    ap.add_argument('--list', action='store_true', help='print every key found, then check')
    a = ap.parse_args(argv)
    doc = a.doc or os.path.join(a.root, 'docs', 'LEVERS.md')
    keys = all_keys(a.root)
    if a.list:
        for comp, sec, key, q in sorted(keys, key=lambda t: (t[0], t[1] or '', t[2])):
            print('%s\t%s\t%s%s' % (comp, sec or '-', key, '' if q else '\t(name only)'))
    if not os.path.exists(doc):
        print('PROBLEM: %s is missing' % doc)
        return 1
    missing = missing_keys(a.root, doc)
    by = {}
    for comp, _, _, _ in keys:
        by[comp] = by.get(comp, 0) + 1
    print('keys checked: ' + ', '.join('%s %d' % (c, by[c]) for c in sorted(by)) + '; ignored (plumbing): %d' % len(IGNORED))
    if missing:
        for comp, sec, key, qualified in missing:
            where = '[%s] %s' % (sec, key) if sec and qualified else key + (' (in [%s])' % sec if sec else '')
            print('MISSING %s %s' % (comp, where))
        print('%d keys are not in docs/LEVERS.md: add a row (or a key to an existing row) for each.' % len(missing))
        return 1
    meas = os.path.join(os.path.dirname(doc), 'MEASUREMENTS.md')
    if not os.path.exists(meas):
        print('PROBLEM: %s is missing' % meas)
        return 1
    broken = broken_links(read(doc), read(meas))
    for a in broken:
        print('BROKEN LINK MEASUREMENTS.md#%s' % a)
    if broken:
        print('%d verdict links in docs/LEVERS.md name no anchor in docs/MEASUREMENTS.md.' % len(broken))
        return 1
    print('docs/LEVERS.md: every key has a row, every verdict link resolves')
    return 0


if __name__ == '__main__':
    sys.exit(main())
