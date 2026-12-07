"""Module-relative address -> name lookup over the per-build DCS symbol maps (standard library only, so the ETW tools
can import it under `py -3 -I`).

Maps live under <cache>\\dcs\\<build key>\\<module>.tsv with <cache>\\dcs\\index.json listing every build:
  cache = DCSC_SYMBOL_CACHE, else the main checkout's .cache\\symbols (the same cache etwcap.ps1 gives xperf).

    import symload
    sm = symload.SymbolMaps()                        # or SymbolMaps(r'...\\.cache\\symbols')
    sm.name('Scene.dll', 0x1e712)                    # 'DCSScene::collectRenderables+0x12' (None: unknown module)
    sm.name('scene.dll', 0x1e712, timestamp=0x6ae7224f)   # only the build whose module has this TimeDateStamp
    sm.frame('scene.dll+0x1e712')                    # 'scene.dll!DCSScene::collectRenderables+0x12'
    symload.symbolize_text(text, sm)                 # every 'module+0x<rva>' token in a text

Without a timestamp the lookup uses the only build that has the module, else the most recent build in the index (and
`ambiguous` counts it). Inside an excluded range (ED's protected code, see protected.json) the name is '<excluded>'.

TSV columns: rva  end  kind  name  source  note   (hex RVAs; kind func / frag / vtable / label / excluded; '#' lines
are comments, the first ones carry module, timestamp, size_of_image, sha256 and the build key).
"""
import bisect
import json
import os
import re

TOKEN = re.compile(r'\b([A-Za-z0-9_.\-]+\.(?:dll|exe))\+0x([0-9a-fA-F]+)\b', re.I)


def default_cache():
    env = os.environ.get('DCSC_SYMBOL_CACHE')
    if env:
        return env
    here = os.path.dirname(os.path.abspath(__file__))
    repo = os.path.dirname(os.path.dirname(here))
    norm = repo.replace('\\', '/')
    i = norm.lower().find('/.claude/worktrees/')
    if i >= 0:
        repo = repo[:i]
    return os.path.join(repo, '.cache', 'symbols')


class ModuleTable:
    def __init__(self, path):
        self.meta = {}
        rows = []
        with open(path, encoding='utf-8') as f:
            for line in f:
                if line.startswith('#'):
                    k, _, v = line[1:].strip().partition(' ')
                    if k and v:
                        self.meta[k] = v.strip()
                    continue
                p = line.rstrip('\n').split('\t')
                if len(p) < 5 or p[0] == 'rva':
                    continue
                rows.append((int(p[0], 16), int(p[1], 16), p[2], p[3], p[4]))
        # ranges: func / frag / excluded / vtable (with end); labels are exact points
        self.ranges = sorted(r for r in rows if r[2] != 'label')
        self.starts = [r[0] for r in self.ranges]
        self.labels = {r[0]: r[3] for r in rows if r[2] == 'label'}

    def lookup(self, rva):
        """(name, offset, kind) or None. Excluded wins over anything else covering the address."""
        i = bisect.bisect_right(self.starts, rva) - 1
        best = None
        j = i
        while j >= 0 and j > i - 64:  # nested ranges (a vtable inside nothing, fragments): look a little back
            s, e, kind, name, src = self.ranges[j]
            if s <= rva < e:
                if kind == 'excluded':
                    return '<excluded>', 0, 'excluded'
                if best is None:
                    best = (name, rva - s, kind)
            j -= 1
        if best is None and rva in self.labels:
            return self.labels[rva], 0, 'label'
        return best


class SymbolMaps:
    def __init__(self, cache=None):
        self.cache = cache or default_cache()
        self.index = {}
        p = os.path.join(self.cache, 'dcs', 'index.json')
        if os.path.isfile(p):
            with open(p, encoding='utf-8') as f:
                self.index = json.load(f).get('builds', {})
        self._tables = {}
        self.ambiguous = 0

    def builds_for(self, module):
        m = module.lower()
        out = []
        for key, b in self.index.items():
            for name, info in b.get('modules', {}).items():
                if name.lower() == m and info.get('tsv'):
                    out.append((b.get('created', ''), key, name, info))
        return sorted(out)

    def table(self, module, timestamp=None):
        cands = self.builds_for(module)
        if timestamp is not None:
            cands = [c for c in cands if int(c[3].get('timestamp', '0'), 16) == timestamp]
        if not cands:
            return None
        if len(cands) > 1 and timestamp is None:
            self.ambiguous += 1
        created, key, name, info = cands[-1]
        k = (key, name)
        if k not in self._tables:
            self._tables[k] = ModuleTable(os.path.join(self.cache, 'dcs', key, info['tsv']))
        return self._tables[k]

    def name(self, module, rva, timestamp=None):
        t = self.table(module, timestamp)
        if t is None:
            return None
        r = t.lookup(rva)
        if r is None:
            return None
        n, off, kind = r
        return n if off == 0 or kind == 'excluded' else f'{n}+0x{off:x}'

    def frame(self, text, timestamp=None):
        """'module+0x<rva>' -> 'module!name+0x<off>'; any other text unchanged."""
        m = TOKEN.fullmatch(text.strip())
        if not m:
            return text
        n = self.name(m.group(1), int(m.group(2), 16), timestamp)
        return f'{m.group(1)}!{n}' if n else text


def symbolize_text(text, sm, timestamps=None):
    """Replace every 'module+0x<rva>' in text with 'module!name+0x<off>' [module+0x<rva>]."""
    timestamps = timestamps or {}

    def rep(m):
        n = sm.name(m.group(1), int(m.group(2), 16), timestamps.get(m.group(1).lower()))
        return f'{m.group(1)}!{n} [{m.group(0)}]' if n else m.group(0)
    return TOKEN.sub(rep, text)
