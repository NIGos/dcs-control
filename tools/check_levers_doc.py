"""Check the lever registry and the tracking docs. Usage: py -3 -I tools/check_levers_doc.py [--root DIR] [--list]
[--integ BRANCH] [--only E2,E10] [--strict] [--local] [--verbose] [--write-branches]

Two checks from the start, plus E1-E16 (the docs audit of 2026-12-11, registry-audit.md section 6). Every check has a
name for --only: keys, links, E1 ... E16. Exit 0: no failure (warnings are printed); 1: the failures are listed.

keys  Every ini key the app writes and every key the native components read is named in docs/LEVERS.md, so no lever is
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
      A key with a section must appear in LEVERS.md after its "[Section]" in the same table cell (or as `Section.Key`);
      a key without one (OFXR, Cheeky, Quad Views, the colour keys) must appear as a word. IGNORED lists pure plumbing
      keys, each with its reason.
links Every MEASUREMENTS.md#anchor link in LEVERS.md names an anchor docs/MEASUREMENTS.md defines (an <a id> tag or a
      heading).

Hard checks (a failure exits 1):
E1  State headers. The "State:" sentence of LEVERS, MEASUREMENTS, PARKED and ROBUSTNESS names the integration branch
    first (the first branch named in it must be that branch, and no other rN/integ); every commit hash in it is an
    ancestor of HEAD. Warning: its date is older than the newest Date cell of MEASUREMENTS.
E2  Retest coverage. Every MEASUREMENTS row whose Verdict / State / Closed cell says NOT RESOLVED, INVALID, NO DATA,
    OPEN, PILOT CHECK, INCOMPLETE, never flown or pending ("was NOT RESOLVED" does not count), and every weak W-n row,
    has its anchor in a table of the "## Retest queue" section (its "### Release" and "### Backlog" parts, or one
    table; Q#, item, why open, run/reader, build/package, needs, estimate, blocks release, added, state; a queue row
    whose state starts with done / closed no longer covers) or a "no retest:" note in the row. Every anchor the queue
    names must exist. Q# is "Qn" with the anchor "qn", each number once; a branch's "Q?" with the anchor
    "q-new-<branch>" is a warning (numbered at merge). Warning: a Release row that does not block the release, or a
    Backlog row that does.
E4  Interval rule. An "FI ... [lo, hi]" in a row (the label cell first, else Effect / Numbers) is recomputed with the
    rule of "Measurement rules": hi < 0 GO; hi < +0.15 PASS; lo > 0 KILL (NO-GO accepted); else NOT RESOLVED. The
    row's first verdict word must agree. Not judged: INVALID, NO DATA, INERT, REPORT rows, and a NOT RESOLVED row that
    says it has too few pairs ("5 judged pairs < 6").
E5  FG-on gain guard. A GO / PASS row whose Scene or Effect says FG on, FG regime, pilot FG, capped or 3X and that
    reads FI fails: with frame generation on the frame interval is capped; label it REPORT / headroom.
E9  Status vs verdict (LEVERS). Status `shipped` with a NO-GO or KILL verdict needs "kept: <reason>" or
    "(option, off; <reason>)" in the Status cell; `dev-only` with a GO or PASS needs "dev-only: <reason>".
E10 Branch census (warnings only). PARKED.md's "Branches with unmerged work" rows are written from git by
    --write-branches: every local branch that `git cherry <integ> <branch>` shows with "+" commits, except the
    hand-written "Superseded branches" table's. Warnings: a row with a TODO (a new branch to describe by hand); a stale
    row (branch gone, no "+" commit, or a Head that is not git's tip); a branch with "+" commits in neither table.
    Branches already merged are skipped with one `git for-each-ref --no-merged`; cherry results are cached in the
    git common dir (check_levers_doc-cherry.json), keyed by both commit ids.
E11 Not in the integration branch. The keys of LEVERS' "Not in the integration branch" table are not read or written
    by anything in this tree (the keys scan), and its OFXR / Quad Views patch numbers have no file in patches/.
E12 Patch range. Every "0001-NNNN" in LEVERS and PARKED ends at the highest patch in patches/ofxr-djules75.
E14 README honesty. When E1, E2 or E10 fails, docs/README.md's "Needs update" section must not say "Nothing open".

Warnings (printed, exit 0; --strict makes them failures):
E3  GO has a gain: Shipped GO / GO-not-shipped rows with GO, PASS or KEEP give a number with a unit (ms, %, MB, us,
    fps, or an RT / FI / GPU figure) in Effect; rows dated 12-08 or later also give a CI "[a, b]".
E6  Strong NO-GO evidence: the strong NO-GO table's Effect has a number and no "instrument", "effort", "too much
    code", "below gate" or "estimate" without one; its Evidence is not only a PLAN.md.
E7  Date and version format: Date is MM-DD (or a list or range of them), never "-", a month name or a bare month; DCS
    is 2.9.3x[.build], ~2.9.3x, n.s. or bench. The DCS version agrees with the date map of the Notation paragraph,
    and the map has no gap or fuzzy bound.
E8  LEVERS and MEASUREMENTS agree: a LEVERS verdict other than "-" reads "WORD YYYY-MM-DD (2.9.x)"; for each
    MEASUREMENTS link with that form, the linked row's Date holds the date, its DCS the version and its verdict cell
    the word.
E13 Module defaults: a LEVERS row whose Default is a bare number matches the default of its first [Section] Key in
    native/dcsqvcull/src/main/config_load.inc (kConstants resolved from config.inc).
E15 (--local only) Run folders under artifacts/motion-study/fg-diag/runs (this tree, else the main checkout) newer
    than the newest run MEASUREMENTS cites that hold a readout file.
E16 Merge leftovers: no conflict marker line (<<<<<<<, |||||||, =======, >>>>>>>) in README, LEVERS, MEASUREMENTS or
    PARKED.

The integration branch is HEAD's branch when it is rN/integ, else --integ; without one E1 and E10 are skipped with a
notice. Git is read through subprocess at below-normal priority. Standard library only.

How to keep the docs green. Change the docs in the same commit as the thing they describe: a new key gets a LEVERS
row, a new flight gets its MEASUREMENTS row with Date, DCS and an "FI ... [lo, hi]" whose label follows the rule, and
anything left open (NOT RESOLVED, INVALID, pending, a weak row) gets a Retest queue entry or a "no retest: <reason>".
When a branch is made or merged, run --write-branches (it rewrites PARKED's unmerged table from git and says what it
removed: a merged branch goes to "Merged into" by hand) and describe any "TODO: describe" row; when the integration
branch moves, rewrite the State lines (branch first, then the tip hash and the date). Run this script before each commit; read its warnings, and run it with
--strict before a release.
"""
import argparse
import json
import os
import re
import subprocess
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


# ---- markdown tables -------------------------------------------------------------------------------------------------

class Row:
    """One table row: its line number, its cells by lower-case header, the whole line and its first <a id>."""

    def __init__(self, lineno, header, cells, line):
        self.lineno = lineno
        self.line = line
        self.cells = cells
        self.header = header
        m = ANCHOR_ID.search(line)
        self.anchor = m.group(1) if m else None

    def col(self, *prefixes):
        """The first cell whose header starts with one of prefixes (lower case), or ''."""
        for p in prefixes:
            for h, c in zip(self.header, self.cells):
                if h.startswith(p):
                    return c
        return ''

    def name(self):
        text = ANCHOR_TAG.sub('', self.cells[0] if self.cells else '').strip()
        if re.fullmatch(r'W-\d+', text) and len(self.cells) > 1:
            text += ' ' + self.cells[1].strip()
        return text[:70]


class Table:
    def __init__(self, heading, header, start):
        self.heading = heading      # the nearest heading above the table (## or ###), without the hashes
        self.header = header
        self.start = start
        self.rows = []


ANCHOR_TAG = re.compile(r'<a\s+id="[^"]*"\s*>\s*</a>')


def split_cells(line):
    s = line.strip()
    if s.startswith('|'):
        s = s[1:]
    if s.endswith('|') and not s.endswith('\\|'):
        s = s[:-1]
    return [c.strip() for c in re.split(r'(?<!\\)\|', s)]


def tables(text):
    """Every markdown table of text, with the heading it sits under."""
    out, heading, cur = [], '', None
    lines = text.splitlines()
    for i, line in enumerate(lines, 1):
        if line.startswith('#'):
            heading = line.lstrip('#').strip()
            cur = None
            continue
        if not line.lstrip().startswith('|'):
            cur = None
            continue
        if cur is None:
            nxt = lines[i] if i < len(lines) else ''
            if re.match(r'^\s*\|?\s*:?-{2,}', nxt):
                cur = Table(heading, [h.lower() for h in split_cells(line)], i)
                out.append(cur)
            continue
        if re.match(r'^\s*\|?\s*:?-{2,}', line):
            continue
        cur.rows.append(Row(i, cur.header, split_cells(line), line))
    return out


def tables_under(text, heading_pattern):
    return [t for t in tables(text) if re.search(heading_pattern, t.heading, re.I)]


# ---- verdict words and numbers ---------------------------------------------------------------------------------------

LABEL = re.compile(r'(?<![\w-])(NOT RESOLVED|NO-GO|NO DATA|NO CHANGE|KILL|PASS|GO(?:-TO-BUILD)?|INVALID|INERT|REPORT|KEEP|FAIL)'
                   r'(?![\w-])')
WAS = re.compile(r'\((?:was|earlier)\b[^)]*\)|\b(?:was|earlier)\s+(?:NOT RESOLVED|NO-GO|NO DATA|KILL|PASS|GO|INVALID)\b')


def labels(text):
    """The verdict words of a cell, in order; "(was NOT RESOLVED ...)" and "was GO" are history, not the label.
    GO-TO-BUILD counts as GO."""
    return [w if w != 'GO-TO-BUILD' else 'GO' for w in LABEL.findall(WAS.sub(' ', text))]


def first_label(text):
    found = labels(text)
    return found[0] if found else None


NUM = r'[−+\-]?\d+(?:\.\d+)?'
FI_INTERVAL = re.compile(r'\bFI\b[^\[\]|;]{0,80}?\[\s*(' + NUM + r')\s*,\s*(' + NUM + r')\s*\]')


def to_float(s):
    return float(s.replace('−', '-').replace('+', ''))


def fi_intervals(text):
    return [(to_float(a), to_float(b)) for a, b in FI_INTERVAL.findall(text)]


def interval_label(lo, hi):
    """The label the Measurement rules give a one-sided 95 % frame-interval CI (ON - OFF, ms)."""
    if hi < 0:
        return 'GO'
    if hi < 0.15:
        return 'PASS'
    if lo > 0:
        return 'KILL'
    return 'NOT RESOLVED'


# ---- git ---------------------------------------------------------------------------------------------------------------

class Git:
    """The few git reads the checks need. Runs git at below-normal priority; tests replace it with a fake."""

    def __init__(self, root):
        self.root = root
        self._cache = None
        self._cache_path = None
        self._dirty = False

    def run(self, *args):
        try:
            p = subprocess.run(['git', '-C', self.root] + list(args), capture_output=True, text=True,
                               encoding='utf-8', errors='replace',
                               creationflags=getattr(subprocess, 'BELOW_NORMAL_PRIORITY_CLASS', 0))
        except OSError:
            return 127, ''
        return p.returncode, p.stdout

    def head_branch(self):
        rc, out = self.run('symbolic-ref', '--quiet', '--short', 'HEAD')
        return out.strip() if rc == 0 and out.strip() else None

    def resolve(self, rev):
        rc, out = self.run('rev-parse', '--verify', '--quiet', rev + '^{commit}')
        return out.strip() if rc == 0 and out.strip() else None

    def is_ancestor(self, a, b):
        return self.run('merge-base', '--is-ancestor', a, b)[0] == 0

    def branches(self):
        """{branch: sha} of refs/heads."""
        rc, out = self.run('for-each-ref', 'refs/heads', '--format=%(refname:short)%09%(objectname)')
        return dict(line.split('\t', 1) for line in out.splitlines() if '\t' in line) if rc == 0 else {}

    def unmerged(self, integ):
        rc, out = self.run('for-each-ref', 'refs/heads', '--no-merged', integ, '--format=%(refname:short)')
        return [b for b in out.split() if b] if rc == 0 else []

    def _load_cache(self):
        if self._cache is not None:
            return
        self._cache = {}
        rc, out = self.run('rev-parse', '--git-common-dir')
        if rc != 0 or not out.strip():
            return
        common = out.strip()
        if not os.path.isabs(common):
            common = os.path.join(self.root, common)
        self._cache_path = os.path.join(common, 'check_levers_doc-cherry.json')
        try:
            with open(self._cache_path, encoding='utf-8') as f:
                self._cache = json.load(f)
        except (OSError, ValueError):
            self._cache = {}

    def cherry_plus(self, integ, branch):
        """Commits of branch that integ lacks, patch-equivalent copies excluded ("+" lines of git cherry)."""
        self._load_cache()
        key = '%s:%s' % (self.resolve(integ), self.resolve(branch))
        if key in self._cache:
            return self._cache[key]
        rc, out = self.run('cherry', integ, branch)
        n = sum(1 for line in out.splitlines() if line.startswith('+')) if rc == 0 else -1
        if n >= 0:
            self._cache[key] = n
            self._dirty = True
        return n

    def save(self):
        if self._dirty and self._cache_path:
            try:
                with open(self._cache_path, 'w', encoding='utf-8') as f:
                    json.dump(self._cache, f)
            except OSError:
                pass


# ---- the context the checks read -------------------------------------------------------------------------------------

DOCS = {'LEVERS': 'LEVERS.md', 'MEASUREMENTS': 'MEASUREMENTS.md', 'PARKED': 'PARKED.md', 'ROBUSTNESS': 'ROBUSTNESS.md',
        'README': 'README.md'}


class Context:
    def __init__(self, root, git=None, integ=None, docs_dir=None, keys=None, runs_dir=None):
        self.root = root
        self.git = git
        self.integ = integ
        self.docs_dir = docs_dir or os.path.join(root, 'docs')
        self._keys = keys
        self._texts = {}
        self.runs_dir = runs_dir
        self.results = {}

    def doc(self, name):
        if name not in self._texts:
            path = os.path.join(self.docs_dir, DOCS[name])
            self._texts[name] = read(path) if os.path.exists(path) else None
        return self._texts[name]

    def file(self, rel):
        path = os.path.join(self.root, rel)
        return read(path) if os.path.exists(path) else ''

    def keys(self):
        if self._keys is None:
            self._keys = all_keys(self.root)
        return self._keys


class Result:
    def __init__(self):
        self.fails = []
        self.warns = []
        self.notes = []


# ---- E1 state headers ------------------------------------------------------------------------------------------------

STATE_DOCS = ('LEVERS', 'MEASUREMENTS', 'PARKED', 'ROBUSTNESS')
BRANCH_TOKEN = re.compile(r'`([A-Za-z0-9._-]+/[A-Za-z0-9._/-]+)`|\b(r\d+/integ)\b')
HASH = re.compile(r'(?<![\w-])(?=[0-9a-f]*[a-f])[0-9a-f]{7,40}(?![\w-])')
DATE_FULL = re.compile(r'\b(20\d\d)-(\d\d)-(\d\d)\b')
DATE_MD = re.compile(r'(?<![\d-])(\d\d)-(\d\d)(?![\d-])')


def state_sentences(text):
    """The "State:" sentences of a document: from "State:" to the first ". " that ends it, or the paragraph end."""
    out = []
    flat = re.sub(r'(?<!\n)\n(?!\n)', ' ', text)
    for m in re.finditer(r'\bState:\s*', flat):
        rest = flat[m.end():]
        end = re.search(r'\.(?:\s|$)(?!\d)|\n\n', rest)
        out.append(rest[:end.start()] if end else rest[:300])
    return out


def newest_measurement_date(meas):
    best = None
    for t in tables(meas or ''):
        if 'date' not in t.header:
            continue
        for r in t.rows:
            for mo, d in DATE_MD.findall(r.col('date')):
                v = (int(mo), int(d))
                if 1 <= v[0] <= 12 and (best is None or v > best):
                    best = v
    return best


def check_e1(ctx, res):
    if not ctx.integ:
        res.notes.append('skipped: HEAD is not on an rN/integ branch and --integ was not given')
        return
    newest = newest_measurement_date(ctx.doc('MEASUREMENTS'))
    for name in STATE_DOCS:
        text = ctx.doc(name)
        if text is None:
            res.fails.append('%s.md is missing' % name)
            continue
        sentences = state_sentences(text)
        if not sentences:
            res.fails.append('%s.md has no "State:" line' % name)
            continue
        for s in sentences:
            shown = '%s.md "State: %s"' % (name, s.strip()[:90])
            named = [a or b for a, b in BRANCH_TOKEN.findall(s)]
            if not named:
                res.fails.append('%s names no branch (want `%s`)' % (shown, ctx.integ))
            elif named[0] != ctx.integ:
                res.fails.append('%s names `%s` first, not the integration branch `%s`' % (shown, named[0], ctx.integ))
            else:
                other = [b for b in named if re.fullmatch(r'r\d+/integ', b) and b != ctx.integ]
                if other:
                    res.fails.append('%s also names %s' % (shown, ', '.join(other)))
            for h in HASH.findall(s):
                if ctx.git.resolve(h) is None:
                    res.fails.append('%s: %s is not a commit here' % (shown, h))
                elif not ctx.git.is_ancestor(h, 'HEAD'):
                    res.fails.append('%s: %s is not an ancestor of HEAD' % (shown, h))
            dates = [(int(mo), int(d)) for _, mo, d in DATE_FULL.findall(s)]
            if newest and dates and max(dates) < newest:
                res.warns.append('%s: date %02d-%02d is older than the newest MEASUREMENTS row (%02d-%02d)'
                                 % (shown, max(dates)[0], max(dates)[1], newest[0], newest[1]))
            elif newest and not dates:
                res.warns.append('%s gives no YYYY-MM-DD date' % shown)


# ---- E2 retest coverage ----------------------------------------------------------------------------------------------

OPEN_CAPS = re.compile(r'(?<![\w-])(NOT RESOLVED|INVALID|NO DATA|OPEN|PILOT CHECK|INCOMPLETE)(?![\w-])')
OPEN_WORDS = re.compile(r'\b(never flown|pending)\b', re.I)
QUEUE_DONE = re.compile(r'^\s*(done|closed|removed)\b', re.I)
QUEUE_ANCHOR = re.compile(r'\]\((?:MEASUREMENTS\.md)?#([A-Za-z0-9][A-Za-z0-9_-]*)\)|`#([A-Za-z0-9][A-Za-z0-9_-]*)`')
ROW_LINK = re.compile(r'\]\((?:MEASUREMENTS\.md)?#([A-Za-z0-9][A-Za-z0-9_-]*)\)')


def queue_section(meas):
    """(first, last) 1-based lines of the "## Retest queue" section (to the next "# " or "## " heading), or None."""
    lines = meas.splitlines()
    start = next((i for i, l in enumerate(lines, 1) if re.fullmatch(r'##\s+retest queue\s*', l, re.I)), None)
    if start is None:
        return None
    end = next((i - 1 for i, l in enumerate(lines, 1) if i > start and re.match(r'#{1,2}\s', l)), len(lines))
    return start, end


def queue_tables(meas):
    """The Retest queue's tables: every table of its section (its "Release" and "Backlog" parts, or one table)."""
    sec = queue_section(meas)
    if sec is None:
        return []
    return [t for t in tables(meas) if sec[0] < t.start <= sec[1] and t.header and t.header[0].startswith('q')]


def queue_table(meas):
    """The first queue table (kept for callers that want one)."""
    found = queue_tables(meas)
    return found[0] if found else None


QUEUE_ID = re.compile(r'Q(\d+)')


def check_queue_ids(queues, res):
    """Q# cells: "Qn" with the anchor "qn", numbers unique; "Q?" with "q-new-<branch>" (a branch's entry, numbered at
    merge) is a warning; a queue row in a part whose name disagrees with its Blocks release cell is a warning."""
    seen = {}
    for t in queues:
        part = t.heading.strip().lower()
        for r in t.rows:
            label = ANCHOR_TAG.sub('', r.cells[0] if r.cells else '').strip()
            m = QUEUE_ID.fullmatch(label)
            if label == 'Q?':
                if r.anchor and r.anchor.startswith('q-new-'):
                    res.warns.append('line %d Q? (%s): give it the next free number at merge' % (r.lineno, r.anchor))
                else:
                    res.fails.append('line %d Q?: needs the anchor q-new-<branch> (has %s)' % (r.lineno, r.anchor or 'none'))
            elif not m:
                res.fails.append('line %d: queue entry "%s" is neither Qn nor Q?' % (r.lineno, label[:20]))
            elif r.anchor != 'q' + m.group(1):
                res.fails.append('line %d %s: anchor %s, want q%s' % (r.lineno, label, r.anchor or 'none', m.group(1)))
            elif label in seen:
                res.fails.append('line %d %s: number already used on line %d' % (r.lineno, label, seen[label]))
            else:
                seen[label] = r.lineno
            blocks = r.col('blocks').strip().lower()
            if part == 'release' and not blocks.startswith('yes'):
                res.warns.append('line %d %s: in Release, but Blocks release is "%s"' % (r.lineno, label, blocks[:20]))
            elif part == 'backlog' and blocks.startswith('yes'):
                res.warns.append('line %d %s: blocks the release: move it to Release' % (r.lineno, label))


def open_reason(row):
    """Why a MEASUREMENTS row is open (the matched words), or None."""
    cell = WAS.sub(' ', row.col('verdict', 'state', 'closed'))
    hits = OPEN_CAPS.findall(cell) + [w.lower() for w in OPEN_WORDS.findall(cell)]
    first = row.cells[0] if row.cells else ''
    if re.fullmatch(r'\s*W-\d+\s*', ANCHOR_TAG.sub('', first)) or (row.anchor and re.match(r'w-\d+-', row.anchor)):
        hits.append('weak')
    return ', '.join(dict.fromkeys(hits)) if hits else None


def check_e2(ctx, res):
    meas = ctx.doc('MEASUREMENTS')
    if meas is None:
        res.fails.append('MEASUREMENTS.md is missing')
        return
    queues = queue_tables(meas)
    covered, entries = set(), set()     # row anchors the queue names; the queue's own entry anchors (#qN, #q-new-*)
    have = measurement_anchors(meas)
    if not queues:
        res.fails.append('MEASUREMENTS.md has no "## Retest queue" table')
    check_queue_ids(queues, res)
    for queue in queues:
        for r in queue.rows:
            item = r.col('item') or (r.cells[1] if len(r.cells) > 1 else '')
            anchors = [a or b for a, b in QUEUE_ANCHOR.findall(item)]
            for a in anchors:
                if a not in have:
                    res.fails.append('Retest queue %s names #%s, which MEASUREMENTS.md does not define' % (r.name(), a))
            if not QUEUE_DONE.match(r.col('state')):
                covered.update(anchors)
                if r.anchor:
                    entries.add(r.anchor)
    queue_starts = {q.start for q in queues}
    for t in tables(meas):
        if t.start in queue_starts:
            continue    # the queue's own State column is not a verdict (tables() builds new objects per call)
        for r in t.rows:
            why = open_reason(r)
            if not why:
                continue
            if re.search(r'no retest:', r.line, re.I):
                continue
            if r.anchor and r.anchor in covered:
                continue
            if set(ROW_LINK.findall(r.line)) & entries:
                continue
            res.fails.append('line %d %s (%s): not in the Retest queue and no "no retest:" note%s'
                             % (r.lineno, r.name(), why, '' if r.anchor else ' (the row has no anchor)'))


# ---- E4 interval rule, E5 FG-on guard -------------------------------------------------------------------------------

TOO_FEW = re.compile(r'pairs?\s*<\s*\d+|too few (?:clean |judged )?pairs|fewer than \d+ (?:clean |judged )?pairs', re.I)
NOT_JUDGED = {'INVALID', 'NO DATA', 'INERT', 'REPORT', 'NO CHANGE'}


def check_e4(ctx, res):
    meas = ctx.doc('MEASUREMENTS') or ''
    for t in tables(meas):
        for r in t.rows:
            label_cell = r.col('verdict', 'state')
            if not label_cell:
                continue
            found = fi_intervals(label_cell) or fi_intervals(r.col('effect', 'numbers'))
            if not found:
                continue
            label = first_label(label_cell)
            if label is None or label in NOT_JUDGED or set(labels(label_cell)) & {'INVALID', 'INERT', 'NO DATA'}:
                continue
            lo, hi = found[0]
            want = interval_label(lo, hi)
            if label == want or (want == 'KILL' and label == 'NO-GO'):
                continue
            if label == 'NOT RESOLVED' and TOO_FEW.search(r.line):
                continue
            res.fails.append('line %d %s: FI [%+.3f, %+.3f] gives %s by the rule, the row says %s'
                             % (r.lineno, r.name(), lo, hi, want, label))


FG_ON = re.compile(r'\bFG on\b|\bFG regime\b|\bpilot FG\b|\bcapped\b|\b3X\b')
GAIN_WORD = re.compile(r'(?<![\w-])(GO|PASS)(?![\w-])')


def check_e5(ctx, res):
    meas = ctx.doc('MEASUREMENTS') or ''
    for t in tables(meas):
        for r in t.rows:
            verdict = r.col('verdict', 'state')
            if not verdict or not GAIN_WORD.search(WAS.sub(' ', verdict)):
                continue
            effect = r.col('effect', 'numbers')
            if not re.search(r'\bFI\b|frame interval', effect):
                continue
            where = r.col('scene') + ' ' + effect
            m = FG_ON.search(where)
            if m:
                res.fails.append('line %d %s: %s on an FI read with "%s" (FG capped): label it REPORT / headroom'
                                 % (r.lineno, r.name(), first_label(verdict), m.group(0)))


# ---- E9 status vs verdict --------------------------------------------------------------------------------------------

def check_e9(ctx, res):
    levers = ctx.doc('LEVERS') or ''
    for t in tables(levers):
        if 'verdict' not in t.header or 'status' not in t.header:
            continue
        for r in t.rows:
            verdict, status = r.col('verdict'), r.col('status')
            words = set(labels(verdict))
            st = status.strip().lower()
            if st.startswith('shipped') and words & {'NO-GO', 'KILL'}:
                if not re.search(r'kept:\s*\S|\(option, off;\s*\S', status):
                    res.fails.append('line %d %s: shipped with %s; the Status needs "kept: <reason>" or '
                                     '"(option, off; <reason>)"' % (r.lineno, r.name(), '/'.join(sorted(words & {'NO-GO', 'KILL'}))))
            if st.startswith('dev-only') and words & {'GO', 'PASS'}:
                if not re.search(r'dev-only:\s*\S', status):
                    res.fails.append('line %d %s: dev-only with %s; the Status needs "dev-only: <reason>"'
                                     % (r.lineno, r.name(), '/'.join(sorted(words & {'GO', 'PASS'}))))


# ---- E10 branch census -----------------------------------------------------------------------------------------------

def named_in(text, branch):
    return re.search(r'(?<![\w/.-])' + re.escape(branch) + r'(?![\w/-])', text) is not None


UNMERGED_HEADING = r'^branches with unmerged work'
SUPERSEDED_HEADING = r'^superseded branches'
TODO_DESC = 'TODO: describe'


def row_branches(row):
    return re.findall(r'`([^`]+)`', row.cells[0] if row.cells else '')


def parked_unmerged(parked):
    out = []
    for t in tables_under(parked, UNMERGED_HEADING):
        for r in t.rows:
            out.extend(row_branches(r))
    return out


def parked_superseded(parked):
    out = []
    for t in tables_under(parked, SUPERSEDED_HEADING):
        for r in t.rows:
            out.extend(row_branches(r))
    return out


def branch_census(ctx):
    """(unmerged {branch: "+" count}, existing {branch: sha}) against the integration branch; None when it does not
    resolve."""
    if ctx.git.resolve(ctx.integ) is None:
        return None, None
    plus = {b: ctx.git.cherry_plus(ctx.integ, b) for b in ctx.git.unmerged(ctx.integ) if b != ctx.integ}
    return plus, ctx.git.branches()


def check_e10(ctx, res):
    """Warnings only: the unmerged table is written from git by --write-branches; this says when to run it again."""
    if not ctx.integ:
        res.notes.append('skipped: HEAD is not on an rN/integ branch and --integ was not given')
        return
    parked = ctx.doc('PARKED')
    if parked is None:
        res.fails.append('PARKED.md is missing')
        return
    plus, existing = branch_census(ctx)
    if plus is None:
        res.fails.append('the integration branch %s does not resolve' % ctx.integ)
        return
    hint = ' (py -3 -I tools/check_levers_doc.py --write-branches)'
    listed = set()
    for t in tables_under(parked, UNMERGED_HEADING):
        for r in t.rows:
            names = row_branches(r)
            listed.update(names)
            if 'TODO' in r.line:
                res.warns.append('PARKED line %d %s: TODO in the row: describe the branch by hand'
                                 % (r.lineno, ', '.join(names) or r.name()))
            heads = [h.strip() for h in r.col('head').split(',')]
            for i, b in enumerate(names):
                if b not in existing:
                    res.warns.append('PARKED line %d: %s is not a local branch (stale row%s)' % (r.lineno, b, hint))
                elif plus.get(b, 0) <= 0:
                    res.warns.append('PARKED line %d: %s has no commit %s lacks (stale row: move it to merged by hand, '
                                     'then%s)' % (r.lineno, b, ctx.integ, hint))
                elif i < len(heads) and not existing[b].startswith(heads[i]):
                    res.warns.append('PARKED line %d: %s head %s, git %s (stale row%s)'
                                     % (r.lineno, b, heads[i] or '-', existing[b][:8], hint))
    superseded = set(parked_superseded(parked))
    for b in sorted(plus):
        if plus[b] > 0 and b not in listed and b not in superseded:
            res.warns.append('%s: %d commit(s) not in %s, not in PARKED\'s tables%s' % (b, plus[b], ctx.integ, hint))
    res.notes.append('%d branches, %d not merged into %s' % (len(existing), len(plus), ctx.integ))
    if hasattr(ctx.git, 'save'):
        ctx.git.save()


def unique_cell(old, counts):
    """The Unique cell for counts (one per branch of the row), keeping a hand-written tail such as " (WIP)"."""
    m = re.match(r'\s*\d+(?:\s*,\s*\d+)*(.*)$', old or '')
    tail = m.group(1) if m else ''
    if len(counts) > 1 and len(set(counts)) == 1:
        return '%d%s' % (counts[0], tail if 'each' in tail else ' each')
    if len(counts) > 1:
        tail = tail.replace(' each', '')
    return ', '.join(str(c) for c in counts) + tail


def write_branches(ctx):
    """PARKED.md with its "Branches with unmerged work" rows regenerated from git: every branch with commits the
    integration branch lacks ("+" of git cherry), except those of the hand-written superseded table. A listed row keeps
    its description and decision cells (Branch, Head and Unique are rewritten; a branch merged or deleted leaves its
    row); a new branch gets a row with "TODO: describe". -> (new text, notes)."""
    parked = ctx.doc('PARKED')
    if parked is None:
        raise ValueError('PARKED.md is missing')
    plus, existing = branch_census(ctx)
    if plus is None:
        raise ValueError('the integration branch %s does not resolve' % ctx.integ)
    found = tables_under(parked, UNMERGED_HEADING)
    if not found:
        raise ValueError('PARKED.md has no "Branches with unmerged work" table')
    table = found[0]
    header = table.header
    idx = {name: next((i for i, h in enumerate(header) if h.startswith(name)), None) for name in ('branch', 'head', 'unique')}
    if None in idx.values():
        raise ValueError('the unmerged table needs Branch, Head and Unique columns (has %s)' % ', '.join(header))
    want = {b for b, n in plus.items() if n > 0} - set(parked_superseded(parked))
    notes, rows, kept = [], [], set()
    for r in table.rows:
        names = row_branches(r)
        keep = [b for b in names if b in want]
        for b in names:
            if b not in want:
                notes.append('removed %s from the unmerged table (%s): add it to "Merged into" or the delete candidates '
                             'by hand' % (b, 'not a local branch' if b not in existing else 'no commit %s lacks' % ctx.integ))
        if not keep:
            continue
        cells = list(r.cells) + [''] * (len(header) - len(r.cells))
        cells[idx['branch']] = ', '.join('`%s`' % b for b in keep)
        cells[idx['head']] = ', '.join(existing[b][:8] for b in keep)
        cells[idx['unique']] = unique_cell(cells[idx['unique']], [plus[b] for b in keep])
        rows.append(cells)
        kept.update(keep)
    for b in sorted(want - kept):
        cells = ['-'] * len(header)
        cells[idx['branch']] = '`%s`' % b
        cells[idx['head']] = existing.get(b, '?')[:8]
        cells[idx['unique']] = str(plus[b])
        first_free = next(i for i in range(len(header)) if i not in idx.values())
        cells[first_free] = TODO_DESC
        rows.append(cells)
        notes.append('added %s (%d commit(s)): its row says "%s"' % (b, plus[b], TODO_DESC))
    lines = parked.split('\n')
    first = table.start + 1                    # 0-based index of the first row (table.start: the header, 1-based)
    last = table.rows[-1].lineno if table.rows else first
    new_rows = ['| ' + ' | '.join(c.replace('\n', ' ') for c in cells) + ' |' for cells in rows]
    lines[first:last] = new_rows
    return '\n'.join(lines), notes


# ---- E11 not in the integration branch, E12 patch range -------------------------------------------------------------

def patch_numbers(root, folders):
    out = set()
    for folder in folders:
        path = os.path.join(root, 'patches', folder)
        if not os.path.isdir(path):
            continue
        for name in os.listdir(path):
            m = re.match(r'(\d{4})-.*\.patch$', name)
            if m:
                out.add(m.group(1))
    return out


def check_e11(ctx, res):
    levers = ctx.doc('LEVERS') or ''
    keys = ctx.keys()
    pairs = {((s or '').lower(), k.lower()) for _, s, k, _ in keys}
    sections = {(s or '').lower() for _, s, _, _ in keys}
    for t in tables_under(levers, r'^not in the integration branch'):
        for r in t.rows:
            cell = r.col('keys')
            marks = list(SECTION.finditer(cell))
            for i, m in enumerate(marks):
                end = marks[i + 1].start() if i + 1 < len(marks) else len(cell)
                sec = m.group(1)
                words = [w for w in WORD.findall(re.sub(r'\([^)]*\)', ' ', cell[m.end():end]))
                         if not re.fullmatch(r'v\d+|and|or|values?', w)]
                if not words and sec.lower() in sections:
                    res.fails.append('line %d %s: [%s] is read in this tree' % (r.lineno, r.name(), sec))
                for w in words:
                    if (sec.lower(), w.lower()) in pairs:
                        res.fails.append('line %d %s: [%s] %s is in this tree' % (r.lineno, r.name(), sec, w))
            if re.search(r'\bOFXR\b', cell):
                folders = ('ofxr-djules75', 'ofxr')
            elif re.search(r'Quad ?Views', cell, re.I):
                folders = ('quadviews',)
            else:
                folders = None
            if folders:
                have = patch_numbers(ctx.root, folders)
                for n in re.findall(r'(?<![\w-])(\d{4})(?![\w-])', cell):
                    if n in have:
                        res.fails.append('line %d %s: patch %s is in patches/%s' % (r.lineno, r.name(), n, folders[0]))


def check_e12(ctx, res):
    have = patch_numbers(ctx.root, ('ofxr-djules75',))
    if not have:
        res.notes.append('no patches/ofxr-djules75 here')
        return
    top = max(have)
    for name in ('LEVERS', 'PARKED'):
        text = ctx.doc(name) or ''
        for i, line in enumerate(text.splitlines(), 1):
            for n in re.findall(r'(?<![\w-])0001[-–](\d{4})(?![\w-])', line):
                if n != top:
                    res.fails.append('%s.md line %d: "0001-%s", the series ends at %s' % (name, i, n, top))


# ---- E14 README honesty ----------------------------------------------------------------------------------------------

def needs_update_section(readme):
    m = re.search(r'^##\s+Needs update\s*$(.*?)(?=^##\s|\Z)', readme, re.M | re.S)
    return m.group(1) if m else None


def check_e14(ctx, res):
    readme = ctx.doc('README')
    if readme is None:
        res.notes.append('no docs/README.md')
        return
    section = needs_update_section(readme)
    if section is None or 'nothing open' not in section.lower():
        return
    failing = [n for n in ('E1', 'E2', 'E10') if ctx.results.get(n) and ctx.results[n].fails]
    if failing:
        res.fails.append('docs/README.md "Needs update" says "Nothing open" while %s fail' % ', '.join(failing))


# ---- E3 gain, E6 strong NO-GO, E7 dates and versions ----------------------------------------------------------------

UNIT = re.compile(r'\d\s*(?:ms|%|MB|GB|µs|us|fps)\b|\d\s*%|\b(?:RT|FI|GPU|frame|DrawPre)\b[^|;]{0,25}?[−+\-]?\d')
CI = re.compile(r'\[\s*' + NUM + r'\s*,\s*' + NUM + r'\s*\]')


def check_e3(ctx, res):
    meas = ctx.doc('MEASUREMENTS') or ''
    for t in tables(meas):
        if not re.match(r'shipped go|go, not yet shipped', t.heading, re.I):
            continue
        for r in t.rows:
            words = set(labels(r.col('verdict')))
            if not words & {'GO', 'PASS', 'KEEP'}:
                continue
            effect = r.col('effect')
            if not UNIT.search(effect):
                res.warns.append('line %d %s: GO without a gain figure in Effect' % (r.lineno, r.name()))
                continue
            dates = [(int(a), int(b)) for a, b in DATE_MD.findall(r.col('date'))]
            if dates and max(dates) >= (12, 8) and not CI.search(effect):
                res.warns.append('line %d %s: dated %02d-%02d but Effect gives no CI [a, b]'
                                 % (r.lineno, r.name(), max(dates)[0], max(dates)[1]))


SOFT = re.compile(r'\b(instrument|effort|too much code|below gate|estimate)\b', re.I)


def check_e6(ctx, res):
    meas = ctx.doc('MEASUREMENTS') or ''
    for t in tables_under(meas, r'^no-go \(strong'):
        for r in t.rows:
            effect = r.col('effect')         # "Effect / evidence"
            evidence = r.cells[-1] if r.cells else ''   # the last column, "Evidence"
            has_num = re.search(r'\d', effect) is not None
            m = SOFT.search(effect)
            if not has_num:
                res.warns.append('line %d %s: no number in Effect' % (r.lineno, r.name()))
            elif m and not re.search(r'\d', effect[max(0, m.start() - 40):m.end() + 40]):
                res.warns.append('line %d %s: "%s" without a number' % (r.lineno, r.name(), m.group(0)))
            cites = re.findall(r'`([^`]+)`', evidence)
            if cites and all(re.search(r'PLAN\.md', c) for c in cites):
                res.warns.append('line %d %s: the evidence is only a plan (%s)' % (r.lineno, r.name(), cites[0]))


DATE_CELL = re.compile(r'~?\d\d-\d\d(?:\s*(?:evening|morning|night))?(?:\s*(?:/|\.\.|to|–|,)\s*~?\d\d-\d\d(?:\s*(?:evening|morning|night))?)*')
DCS_PART = re.compile(r'~?2\.9\.3\d(?:\.\d+)?|n\.s\.|bench')

def doy(mo, d):
    return [0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334][mo - 1] + d


def date_map(meas):
    """(ranges, problems): ranges = [(start doy or None, end doy or None, version)] from the Notation paragraph's
    "DCS version by date: ...", problems = fuzzy bounds and gaps between ranges."""
    m = re.search(r'DCS version by date:(.*?)(?:\.\s|\Z)', re.sub(r'\s+', ' ', meas or ''))
    if not m:
        return [], ['the Notation paragraph has no "DCS version by date:" map']
    ranges, problems = [], []
    for part in m.group(1).split(';'):
        if '=' not in part:
            continue
        when, ver = part.rsplit('=', 1)
        ver = re.search(r'2\.9\.\d+', ver)
        if not ver:
            continue
        ver = ver.group(0)
        when = when.strip()
        ds = [(int(a), int(b)) for a, b in DATE_MD.findall(when)]
        if when.lower().startswith('until') and ds:
            ranges.append((None, doy(*ds[0]), ver))
        elif when.lower().startswith('from') and ds:
            ranges.append((doy(*ds[0]), None, ver))
        elif len(ds) == 2:
            ranges.append((doy(*ds[0]), doy(*ds[1]), ver))
        elif len(ds) == 1:
            problems.append('date map: "%s = %s" has a fuzzy bound' % (when, ver))
            ranges.append((doy(*ds[0]), None if re.search(r'\bto\b', when) else doy(*ds[0]), ver + '?'))
        else:
            problems.append('date map: "%s" has no date' % when)
    exact = sorted((s if s is not None else 0, e if e is not None else 999, v) for s, e, v in ranges)
    for (s1, e1, v1), (s2, e2, v2) in zip(exact, exact[1:]):
        if v1.endswith('?'):
            problems.append('date map: no exact end after %s, gap up to the %s range' % (v1[:-1], v2.rstrip('?')))
        elif s2 > e1 + 1:
            problems.append('date map: gap between %s and %s' % (v1, v2.rstrip('?')))
    return ranges, problems


def versions_on(ranges, day):
    out = set()
    for s, e, v in ranges:
        if v.endswith('?'):
            continue
        if (s is None or s <= day) and (e is None or day <= e):
            out.add(v)
    return out


def check_e7(ctx, res):
    meas = ctx.doc('MEASUREMENTS') or ''
    ranges, problems = date_map(meas)
    res.warns.extend(problems)
    for t in tables(meas):
        if 'date' not in t.header or 'dcs' not in t.header:
            continue
        for r in t.rows:
            date, dcs = r.col('date').strip(), r.col('dcs').strip()
            if not DATE_CELL.fullmatch(date):
                res.warns.append('line %d %s: Date "%s" is not MM-DD' % (r.lineno, r.name(), date))
            parts = [p.strip() for p in dcs.split('/')]
            if not all(DCS_PART.fullmatch(p) for p in parts):
                res.warns.append('line %d %s: DCS "%s" is not 2.9.3x, ~2.9.3x, n.s. or bench' % (r.lineno, r.name(), dcs))
                continue
            ds = DATE_MD.findall(date)
            if len(ds) != 1 or len(parts) != 1 or not re.match(r'~?2\.9', parts[0]):
                continue
            day = doy(int(ds[0][0]), int(ds[0][1]))
            want = versions_on(ranges, day)
            ver = re.match(r'~?(2\.9\.\d+)', parts[0]).group(1)
            if want and ver not in want:
                res.warns.append('line %d %s: %s on %s, the date map says %s'
                                 % (r.lineno, r.name(), parts[0], date, ' or '.join(sorted(want))))


# ---- E8 LEVERS and MEASUREMENTS agree --------------------------------------------------------------------------------

LEVER_VERDICT = re.compile(r'(?<![\w-])(NOT RESOLVED|PILOT CHECK|NO-GO|NO DATA|KILL|PASS|GO|INVALID|KEEP|REPORT|FAIL|OPEN)'
                           r'(?![\w-])[^\[\]():;]{0,40}?(20\d\d)-(\d\d)-(\d\d)\s*\((~?2\.9\.\d+)[^)]*\)')
LINK = re.compile(r'\[([^\]]*)\]\(MEASUREMENTS\.md#([A-Za-z0-9_-]+)\)')


def measurement_rows(meas):
    out = {}
    for t in tables(meas):
        for r in t.rows:
            if r.anchor:
                out.setdefault(r.anchor, r)
    return out


def check_e8(ctx, res):
    levers = ctx.doc('LEVERS') or ''
    rows = measurement_rows(ctx.doc('MEASUREMENTS') or '')
    for t in tables(levers):
        if 'verdict' not in t.header:
            continue
        for r in t.rows:
            cell = r.col('verdict').strip()
            if cell in ('', '-', '—'):
                continue
            if not LEVER_VERDICT.search(cell):
                res.warns.append('line %d %s: verdict "%s" is not "WORD YYYY-MM-DD (2.9.x)"'
                                 % (r.lineno, r.name(), re.sub(r'\]\([^)]*\)', ']', cell)[:60]))
                continue
            for text, anchor in LINK.findall(cell):
                m = LEVER_VERDICT.search(text)
                row = rows.get(anchor)
                if not m or row is None:
                    continue
                word, mo, d, ver = m.group(1), m.group(3), m.group(4), m.group(5).lstrip('~')
                date_cell = row.col('date', 'closed')
                dcs_cell = row.col('dcs')
                vcell = row.col('verdict', 'state', 'closed')
                problems = []
                if '%s-%s' % (mo, d) not in date_cell:
                    problems.append('date %s-%s not in "%s"' % (mo, d, date_cell[:30]))
                if ver not in dcs_cell:
                    problems.append('%s not in DCS "%s"' % (ver, dcs_cell[:30]))
                if word not in labels(vcell) and word not in vcell:
                    problems.append('%s not in the verdict "%s"' % (word, vcell[:40]))
                if problems:
                    res.warns.append('line %d %s -> #%s: %s' % (r.lineno, r.name(), anchor, '; '.join(problems)))


# ---- E13 module defaults ---------------------------------------------------------------------------------------------

INT_READ = re.compile(r'GetPrivateProfileIntW\(\s*L"(\w+)",\s*L"(\w+)",\s*([^,]+?)\s*,')


def module_defaults(load_text, const_text):
    consts = {}
    for name, val in re.findall(r'constexpr\s+[\w:]+\s+(k\w+)\s*=\s*(0x[0-9a-fA-F]+|-?\d+)[uUlL]*\s*;', const_text + '\n' + load_text):
        consts[name] = int(val, 0)
    out = {}
    for sec, key, expr in INT_READ.findall(load_text):
        expr = expr.strip()
        if re.fullmatch(r'-?\d+|0x[0-9a-fA-F]+', expr):
            v = int(expr, 0)
        elif expr in consts:
            v = consts[expr]
        else:
            continue
        out.setdefault((sec.lower(), key.lower()), set()).add(v)
    return out


def check_e13(ctx, res):
    load = ctx.file(os.path.join('native', 'dcsqvcull', 'src', 'main', 'config_load.inc'))
    if not load:
        res.notes.append('no config_load.inc here')
        return
    defaults = module_defaults(load, ctx.file(os.path.join('native', 'dcsqvcull', 'src', 'main', 'config.inc')))
    levers = ctx.doc('LEVERS') or ''
    for t in tables(levers):
        if 'default' not in t.header or 'keys' not in t.header:
            continue
        for r in t.rows:
            d = r.col('default').strip()
            if not re.fullmatch(r'-?\d+', d):
                continue
            cell = r.col('keys')
            m = SECTION.search(cell)
            if not m:
                continue
            w = WORD.search(cell[m.end():])
            if not w:
                continue
            have = defaults.get((m.group(1).lower(), w.group(0).lower()))
            if have and int(d) not in have:
                res.warns.append('line %d %s: Default %s, config_load.inc reads [%s] %s with %s'
                                 % (r.lineno, r.name(), d, m.group(1), w.group(0), '/'.join(str(x) for x in sorted(have))))


# ---- E15 uncited local runs ------------------------------------------------------------------------------------------

RUN_NAME = re.compile(r'^(20\d{6}-\d{4})')


def default_runs_dir(root, git):
    rel = os.path.join('artifacts', 'motion-study', 'fg-diag', 'runs')
    cands = [os.path.join(root, rel)]
    if git is not None:
        rc, out = git.run('rev-parse', '--git-common-dir')
        if rc == 0 and out.strip():
            common = out.strip()
            if not os.path.isabs(common):
                common = os.path.join(root, common)
            cands.append(os.path.join(os.path.dirname(os.path.normpath(common)), rel))
    for c in cands:
        if os.path.isdir(c):
            return c
    return None


def has_readout(folder):
    for dirpath, dirs, names in os.walk(folder):
        if any(n.lower().startswith('readout') for n in names):
            return True
        if dirpath.count(os.sep) - folder.count(os.sep) >= 1:
            dirs[:] = []
    return False


def check_e15(ctx, res):
    runs = ctx.runs_dir
    if not runs or not os.path.isdir(runs):
        res.notes.append('no local runs folder')
        return
    cited = re.findall(r'(?<!\d)(20\d{6}-\d{4})(?!\d)', ctx.doc('MEASUREMENTS') or '')
    newest = max(cited) if cited else ''
    for name in sorted(os.listdir(runs)):
        m = RUN_NAME.match(name)
        if m and m.group(1) > newest and has_readout(os.path.join(runs, name)):
            res.warns.append('%s has a readout and is newer than every run MEASUREMENTS cites (%s)' % (name, newest or '-'))


# ---- E16 merge leftovers ---------------------------------------------------------------------------------------------

MARKER = re.compile(r'^(?:<{7}|\|{7}|>{7})(?: .*)?$|^={7}$')


def check_e16(ctx, res):
    for name in ('README', 'LEVERS', 'MEASUREMENTS', 'PARKED'):
        for i, line in enumerate((ctx.doc(name) or '').splitlines(), 1):
            if MARKER.match(line):
                res.fails.append('docs/%s.md line %d is a merge conflict marker: %s' % (name, i, line[:40]))


# ---- the original two checks as named checks -------------------------------------------------------------------------

def check_keys(ctx, res, doc_path, list_keys=False):
    keys = ctx.keys()
    if list_keys:
        for comp, sec, key, q in sorted(keys, key=lambda t: (t[0], t[1] or '', t[2])):
            print('%s\t%s\t%s%s' % (comp, sec or '-', key, '' if q else '\t(name only)'))
    by = {}
    for comp, _, _, _ in keys:
        by[comp] = by.get(comp, 0) + 1
    res.notes.append('keys checked: ' + ', '.join('%s %d' % (c, by[c]) for c in sorted(by))
                     + '; ignored (plumbing): %d' % len(IGNORED))
    for comp, sec, key, qualified in missing_keys(ctx.root, doc_path):
        where = '[%s] %s' % (sec, key) if sec and qualified else key + (' (in [%s])' % sec if sec else '')
        res.fails.append('MISSING %s %s: add a row (or the key to an existing row) in docs/LEVERS.md' % (comp, where))


def check_links(ctx, res, doc_path):
    meas = ctx.doc('MEASUREMENTS')
    if meas is None:
        res.fails.append('docs/MEASUREMENTS.md is missing')
        return
    for a in broken_links(read(doc_path), meas):
        res.fails.append('BROKEN LINK MEASUREMENTS.md#%s: no such anchor in docs/MEASUREMENTS.md' % a)


CHECKS = [
    # (name, function, hard, title)
    ('keys', None, True, 'every ini key has a LEVERS row'),
    ('links', None, True, 'every LEVERS verdict link resolves'),
    ('E1', check_e1, True, 'state headers name the integration branch'),
    ('E2', check_e2, True, 'open rows are in the Retest queue'),
    ('E3', check_e3, False, 'GO rows give a gain'),
    ('E4', check_e4, True, 'interval rule recomputed'),
    ('E5', check_e5, True, 'no GO / PASS on an FG-capped FI'),
    ('E6', check_e6, False, 'strong NO-GO evidence'),
    ('E7', check_e7, False, 'date and DCS version columns'),
    ('E8', check_e8, False, 'LEVERS and MEASUREMENTS agree'),
    ('E9', check_e9, True, 'status vs verdict'),
    ('E10', check_e10, True, 'branch census against PARKED.md'),
    ('E11', check_e11, True, '"Not in the integration branch" is really out'),
    ('E12', check_e12, True, 'OFXR patch range'),
    ('E13', check_e13, False, 'module defaults'),
    ('E14', check_e14, True, 'README "Needs update" honesty'),
    ('E15', check_e15, False, 'uncited local runs'),
    ('E16', check_e16, True, 'no merge conflict marker'),
]


def integ_branch(git, override):
    if override:
        return override
    head = git.head_branch()
    if head and re.fullmatch(r'r\d+/integ', head):
        return head
    return None


def run_checks(ctx, names, doc_path=None, list_keys=False):
    """Run the named checks in order; E14 also runs E1, E2 and E10 (unprinted) when they are not selected."""
    doc_path = doc_path or os.path.join(ctx.docs_dir, 'LEVERS.md')
    order = [c for c in CHECKS if c[0] in names]
    if 'E14' in names:
        for dep in ('E1', 'E2', 'E10'):
            if dep not in names:
                fn = dict((c[0], c[1]) for c in CHECKS)[dep]
                r = Result()
                fn(ctx, r)
                ctx.results[dep] = r
    out = []
    for name, fn, hard, title in order:
        r = Result()
        if name == 'keys':
            check_keys(ctx, r, doc_path, list_keys)
        elif name == 'links':
            check_links(ctx, r, doc_path)
        else:
            fn(ctx, r)
        ctx.results[name] = r
        out.append((name, hard, title, r))
    return out


def report(results, strict=False, verbose=False, limit=8):
    """Print the results; returns the exit code."""
    failed = False
    for name, hard, title, r in results:
        fails = list(r.fails)
        warns = list(r.warns)
        if not hard:
            # A warning-only check: its findings are warnings (failures under --strict).
            warns = fails + warns
            fails = []
        if strict:
            fails, warns = fails + warns, []
        if fails:
            state = 'FAIL'
        elif warns:
            state = 'WARN'
        else:
            state = 'ok'
        notes = ('; ' + '; '.join(r.notes)) if r.notes else ''
        counts = ''
        if fails or warns:
            counts = ' (%s)' % ', '.join(x for x in ('%d failures' % len(fails) if fails else '',
                                                     '%d warnings' % len(warns) if warns else '') if x)
        print('%-5s %-4s %s%s%s' % (name, state, title, counts, notes))
        for f in fails:
            print('      FAIL ' + f)
        shown = warns if verbose else warns[:limit]
        for w in shown:
            print('      warn ' + w)
        if len(warns) > len(shown):
            print('      ... %d more warnings (--verbose)' % (len(warns) - len(shown)))
        failed = failed or bool(fails)
    print('docs check: %s' % ('FAILED' if failed else 'passed'))
    return 1 if failed else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--root', default=ROOT)
    ap.add_argument('--doc', default=None, help='default: <root>/docs/LEVERS.md')
    ap.add_argument('--list', action='store_true', help='print every key found, then check')
    ap.add_argument('--integ', default=None, help='integration branch (default: HEAD\'s branch when it is rN/integ)')
    ap.add_argument('--only', default=None, help='comma list of checks: keys, links, E1 ... E16')
    ap.add_argument('--strict', action='store_true', help='warnings fail too')
    ap.add_argument('--local', action='store_true', help='also E15 (local run folders)')
    ap.add_argument('--runs', default=None, help='E15 runs folder (default: artifacts/motion-study/fg-diag/runs)')
    ap.add_argument('--verbose', action='store_true', help='print every warning')
    ap.add_argument('--write-branches', action='store_true',
                    help='rewrite PARKED.md\'s "Branches with unmerged work" rows from git, then exit')
    a = ap.parse_args(argv)
    if hasattr(sys.stdout, 'reconfigure') and not sys.stdout.isatty():
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    doc = a.doc or os.path.join(a.root, 'docs', 'LEVERS.md')
    if a.write_branches:
        git = Git(a.root)
        integ = integ_branch(git, a.integ)
        if not integ:
            print('--write-branches needs the integration branch: HEAD on rN/integ, or --integ')
            return 2
        ctx = Context(a.root, git=git, integ=integ, docs_dir=os.path.dirname(doc))
        try:
            text, notes = write_branches(ctx)
        except ValueError as e:
            print('PROBLEM: %s' % e)
            return 1
        path = os.path.join(ctx.docs_dir, DOCS['PARKED'])
        if text != ctx.doc('PARKED'):
            with open(path, 'rb') as f:
                eol = '\r\n' if b'\r\n' in f.read() else '\n'
            with open(path, 'w', encoding='utf-8', newline=eol) as f:
                f.write(text)
        git.save()
        for n in notes:
            print('  ' + n)
        print('%s: unmerged table %s (against %s)' % (path, 'rewritten' if text != ctx.doc('PARKED') else 'unchanged', integ))
        return 0
    if not os.path.exists(doc):
        print('PROBLEM: %s is missing' % doc)
        return 1
    known = [c[0] for c in CHECKS]
    if a.only:
        names = []
        for n in a.only.split(','):
            n = n.strip()
            match = [k for k in known if k.lower() == n.lower()]
            if not match:
                print('unknown check %r; known: %s' % (n, ', '.join(known)))
                return 2
            names.append(match[0])
    else:
        names = [k for k in known if k != 'E15' or a.local]
    git = Git(a.root)
    integ = integ_branch(git, a.integ)
    runs = a.runs or (default_runs_dir(a.root, git) if 'E15' in names else None)
    ctx = Context(a.root, git=git, integ=integ, docs_dir=os.path.dirname(doc), runs_dir=runs)
    if integ:
        print('integration branch: %s' % integ)
    return report(run_checks(ctx, names, doc, a.list), a.strict, a.verbose)


if __name__ == '__main__':
    sys.exit(main())
