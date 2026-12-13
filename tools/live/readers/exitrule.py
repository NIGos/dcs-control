"""exitrule.py (exit1, 2026-12-09): the shared EXIT rule of the live read-outs (readout_lrp.py, readout_block3.py exitcheck,
readout_block5.py, readout_water.py, readout_smoke.py, readout_refly.py). Read only; standard library (+ wevtutil for the WER
events) and readout_block1.py (rb) only.

CHANGED AFTER SEEING DATA (2026-12-09, run 20261209-1307 arm lrp_lrp_1209-1309_off): the old rule ("dcs.log does not end with
'=== Log closed.'" -> KILL / FAIL) judged the lrp verdict arm KILL although (a) the lever was set back to 0 at the "end" mark
before the close, (b) the rig logged "DCS closed normally" 27 s after the last mark, no crash file, no WER / Application Error
event, no CrashDumps entry, the payload quiesced cleanly, and (c) the same unclosed log happens without any lever: of the 38 arm
folders under fg-diag\\runs\\20261208-* / 20261209-* (35 with a dcs.log), 21 are open: 18 are the 2026-12-08 exit HANG ("rendering
thread is stopping unexpectedly long time", killed by the rig after 90 s: real evidence, still a KILL), 1 a VR start failure
closed in the cleanup, and 2 are "closed normally" with no evidence at all: factorial_factorial_1209-0959 (no lever) and
lrp_lrp_1209-1309 - both heavy_germany_f4.miz with frame generation off (the third such arm, submit_1209-1038, closed). Every
2026-12-09 arm on the ramp / low missions (9 normal exits) closed. The open log is therefore a DCS-side baseline on that
mission/regime, not evidence against a lever. The rule now (constants below):

  KILL (evidence)   any of: a crash file (dcs*.crash / *.dmp in the arm folder, or in the DCS log folder between the start and the
                    rig's close + EXIT_GRACE_S, rev3: or the next DCS start if earlier), a DCS.exe*.dmp in %LOCALAPPDATA%\\CrashDumps in that window, a WER / Application
                    Error / Application Hang event (Application log, ids 1000 / 1001 / 1002) naming DCS.exe in that window (rev3:
                    and the run.json pid), the rig killing DCS (run.json exitKilled or "did not close in 90 s: killed"; rev3:
                    cleanupKilled), a nonzero run.json exitCode with
                    exitKilled not true (rev1), or an exit HANG (the dcs.log line "rendering thread is stopping unexpectedly long
                    time", or more than EXIT_HANG_S from the start of the rig's close to its "closed normally" note; normal exits
                    took 26-35 s from the last mark on 2026-12-08/09, the killed ones 90-94 s). A crash with a closed log is a KILL
                    too (2026-12-08 11:39 a2_c: _nvngx.dll fault, log closed).
  KILL (baseline)   dcs.log not closed AND the lever engaged at exit (see lever_at_exit) AND at least CTL_MIN control arms of the
                    same mission and regime (frame generation off / on) close their dcs.log, none of them open, AND (rev3) no
                    UNRESOLVED reason below (else UNRESOLVED).
  UNRESOLVED (rev1) no evidence, but the absence of evidence is not shown: the rig's close is not noted "DCS closed normally" (no
                    note, a cleanup close, "not running at stop"), the WER query failed ("WER not readable"), or run.json has no
                    "started" (no window for the crash files / dumps / WER), or (rev3) the arm has no dcs.log. Never a KILL;
                    never a clean exit / PASS either.
  REPORT only       any other unclosed dcs.log: "dcs.log not closed (baseline on this mission: x of y control arms also open)",
                    no verdict change.
Controls: arm folders of OTHER runs under the runs root (the parent of the run folder, only folders named <yyyyMMdd-HHmm>...) that
started in the BASELINE_BEFORE_DAYS before this arm's start (rev1: the window ends at this start; the run's own arms are never its
controls), flew the same mission in the same regime, had the lever off at exit and a normal close note; arms with evidence of their
own (killed, hang line, crash file in the arm folder), with the lever engaged or unknown at exit, or without a normal close note
are counted apart, not as "open". DCSC_EXIT_SYSTEM=0 in the environment skips the machine-wide sources (CrashDumps, WER): the
synthetic tests set it.

REVIEW 1 (2026-12-09 evening, independent review of the exit readers; every item checked against the code and the real runs):
  hang basis    the hang was measured from the last mark, so a rig step after "end" (the in-flight watchdog's ETW export, ~80 s
                in 20261209-1849 issue34_i34_ni85_1, closed normally, exit code 0, log closed) read "exit hang 103 s" -> KILL. Now:
                from run.json "closeStarted" (the rig writes it, with the steps note "<run> closing DCS (rig close starts)", right
                before CloseMainWindow, from 2026-12-09 ~19:00 on); without it from that steps note; for older runs from the later
                of the last mark and the arm's last steps.log line before the close note (the rig works sequentially: that line
                is the last thing it did before it started closing DCS; resolution 1 s).
  PASS needs    a "DCS closed normally" note, a readable WER log and a start time; otherwise UNRESOLVED (above).
  WER           wevtutil /rd:true (newest first), no count limit inside the window (the old /c:50 returned the oldest 50
                events of any application), then filtered on DCS.exe; a failed query is "WER not readable", not "no event".
  exit code     a nonzero exitCode with exitKilled false is evidence.
  lever         with the reader's key given and no rig writes of it, the lever state comes from engine-ini-end.ini (else
                engine-ini-flown.ini; a key missing from an ini that exists = the default, off - rev3: only when the reader gives that
                default, see lever spec below); with no ini at all it is
                unknown: engaged for the judged arm (as before), and NOT a control in the baseline (before: a clean control).
  baseline      window ends at this arm's start (was + 1 day: later arms and the run's own controls were counted); the run's
                own arms are excluded.

REVIEW 2 (rev3, 2026-12-09 night; every item checked against the code and the 2026-12-09 runs before the change):
  window end    the crash-file / CrashDumps / WER window ended EXIT_GRACE_S (180 s) after the arm's close note: on 2026-12-09 it
                overlapped the NEXT DCS start in 23 arm pairs (18 inside one run, 5 across runs; 27-148 s), so a crash of the next
                arm could KILL this one. Now it ends at the earliest of the close + EXIT_GRACE_S and the run.json "started" of the
                next arm (the next later start among this run's arms and the arms of the other <yyyyMMdd-HHmm> runs under the
                same runs root: the rig runs one DCS at a time, so a later DCS start ends this DCS's window).
  WER pid       events 1000 (Application Error, "Faulting process id: 0x...") and 1002 (Application Hang, "Process ID: ...")
                are filtered on run.json "pid" when present (the DCS.exe name filter stays); an event whose pid cannot be read
                is kept (conservative).
  cleanupKilled run.json "cleanupKilled" true (the rig's cleanup killed DCS) is evidence (KILL), like exitKilled.
  no dcs.log    'nolog' is gone: an arm without a (non-empty) dcs.log reads 'unresolved' ("no dcs.log: the exit cannot be read"),
                so every reader treats it through its 'unresolved' path (never clean, never a KILL without evidence).
  baseline KILL an open dcs.log with the lever engaged while the controls close theirs is a KILL only when the exit is otherwise
                proven (no unresolved reason); with one it reads 'unresolved' (the docstring's "never a KILL" holds).
  lever spec    off = {'Section.Key': spec}; spec is the off value (str) or dict(off, on=None, ini='engine' | 'cheeky',
                absent=None). The ini fallback (no rig writes of the key) reads the lever's own ini: engine-ini-end.ini /
                engine-ini-flown.ini, or for 'cheeky' (default for the section CheekyFoveatedDLSS) cheeky-ini-end.ini (rev4: the
                rig's copy of the Cheeky ini as the flight left it, written at the end of each arm from 2026-12-09 night on; older
                arms do not have it) else cheeky-ini-flown.ini, which is the Cheeky ini at the START of the flight (before any
                live cheekyini write): it is read with the note "start state (no end copy)". A key missing from the ini takes
                spec['absent'] (the module default, given by the reader:
                e.g. vbpin BillboardPack absent = 0 = ON); with no 'absent' it is UNKNOWN, never 'off' (rev1 read it as off). The
                value equal to 'off' is off, any other value engaged. Unknown ('no writes') counts engaged for the judged arm and
                is never a clean control in the baseline.

REVIEW 3 (rev4, 2026-12-09 night; every item checked against the code and the 2026-12-09 runs before the change):
  rig errors    CRASH_ERR_RX / split_rig_errors: an arm whose only rig errors are "DCS crashed during the flight (...)", "DCS
                exited during the mission load" or "not running at stop" (run.json error / stopError) is not NO DATA by itself:
                the readers (readout_block5, readout_water, readout_refly; readout_lrp's exit check had it already) read its
                exit, and when the exit verdict is a KILL it stands (no "aborted" NO DATA, no mission-line NO DATA: a crash
                before loadMission leaves no mission line). Any other rig error (VRAM gate / guard, watchdog, awake, a rig
                exception) stays NO DATA.
  cheeky ini    see lever spec above: cheeky-ini-end.ini first, else cheeky-ini-flown.ini with the note "start state (no end
                copy)".
  WER date      wevtutil /f:text prints "Date:" in LOCAL time with a trailing Z (checked 2026-12-09: text 20:20:42.731Z = XML
                SystemTime 19:20:42.731Z, UTC+1): the evidence text drops the Z and says "local".
  WER 1001      the queued report (Windows Error Reporting, id 1001) carries no process id. It counts only when it names
                DCS.exe, falls inside the window (as before) and, when run.json has a pid, either an Application Error /
                Hang event (1000 / 1002) of that pid is in the window, or no other DCS start is in the window. Other DCS
                starts: the rig's own are already outside the window (rev3: it ends at the next run.json "started"); a DCS
                started outside the rig shows as a 1000 / 1002 event naming DCS.exe with another pid in the window. Without
                a pid a 1001 naming DCS.exe counts (as before).

REVIEW 4 (rev5, 2026-12-09 night; every item checked against the code and the rig's error strings in run-scenario-fgdiag.ps1
before the change). ONE crash-classification rule for every reader, so the verdict does not depend on when DCS died:
  rig errors    split_rig_errors(errs, dcs_logs): EXIT (passed, the exit verdict reads them): "DCS crashed during the flight (...)",
                "DCS exited during the mission load", "not running at stop" and (rev5) "DCS is gone during ... / while ..." (the
                rig's process checks: suite, crossing, restart, wait, schedule). HARD (passed ONLY with hard evidence, else
                blocking): "DCS frozen (...)" (+ awakeAbort / frozenWhy), the awake errors ("headset not awake / session not
                FOCUSED ...", "headset fell asleep / session left FOCUSED ...", "restart: not awake / FOCUSED ...") and "VR start
                failed (...)": hard evidence = a crash file (arm folder / DCS log folder / CrashDumps in the window), a WER
                Application Error (1000, rev6: not an Application Hang 1002) of the run.json pid, or run.json "crash" (hard_evidence). cleanupKilled / exitKilled / the exit code are NOT hard
                evidence here: the rig's own cleanup after a freeze or a failed VR start kills DCS. Any other error blocks
                (NO DATA / INVALID). readout_lrp's exit_errors is this same split (anchored).
  before lever  crashed_before_lever: a KILL whose crash came before the lever was switched on, with the lever off at the
                start, reads NO DATA "crashed before the lever was switched" (judge() j['before']; readers block5, water,
                refly, lrp). Its rule is REVIEW 7 now (rev5-rev7 widened it with timing proofs; superseded, see there).
  WER 1001      with a pid, a 1001 (no pid of its own) counts only alongside a 1000 / 1002 of that pid or a crash file in the
                window (rev4 also counted a lone 1001 when no other DCS pid was seen).

REVIEW 5 (rev6) and REVIEW 6 (rev7), 2026-12-09 night: the before-lever timing machinery (death proofs by crash-file mtime / WER
time / rig notes, "DCS took the write" and "alive after" log lines, "never on" signs, DST-safe proof times) is REMOVED in rev8,
see REVIEW 7; the full text is in exitrule.py.bak-rev8. What stays from them:
  HARD errors   hard_evidence (frozen / awake / VR start failed) does not accept an Application Hang (WER 1002): a hung DCS
                that the rig's cleanup kills logs a 1002 by itself. Hard = a crash file, run.json "crash", a WER 1000
                (Application Error) of the pid, or a 1001 alongside a 1000 of the pid or a crash file.
  WER XML       the WER query asks wevtutil for /f:RenderedXml first (SystemTime, UTC, kept in the text as "[SystemTime ...Z]");
                /f:text is the fallback (a failed or unparsable XML query).
  baseline note baseline_note finds the baseline note by its prefix (judge appends the before-lever note after it).

REVIEW 7 (rev8, 2026-12-09 late night; decision of the session lead after 7 review rounds):
  before lever  SIMPLIFIED to the one case that cannot be wrong. Each review found a new hole in the timing proofs (dcs.log's
                last line is not the moment of death; local wall times in the DST hour; module log lines that prove DCS alive;
                reloads / whole-file writes that switch the lever without a parsed on-write; a missing dcs.log), and the
                helper's only benefit is avoiding a conservative KILL, while a false "before" HIDES a lever crash. Now
                crashed_before_lever is True ONLY when (1) run.json "error" is exactly the rig's "DCS exited during the mission
                load" (no FLY: no scheduled live write can have happened), (2) the flown ini (engine-ini-flown.ini /
                cheeky-ini-flown.ini, per the lever spec) shows every lever key off at the start (a missing key = the spec's
                'absent'; no default = unknown = not off) and (3) live-writes.tsv has no line at all for the lever's ini
                (lever_ini_lines: by file name DcsQvCull.ini / CheekyFoveatedDLSS.ini, parsed or not, or a parsed line of a
                lever section in any file). Everything else -> not before: the exit verdict stands (KILL when evidence). A
                crash after FLY is never "before", whatever its timing. Removed: death_proof, alive_after, write_taken,
                on_signs, start_lines, module_logs, first_on_write, last_alive (their notes too).
  WER provider  (review 7 item 5) 1000 only from Provider 'Application Error', 1002 only from 'Application Hang', 1001 only from
                'Windows Error Reporting', in the XPath and in both parsers (RenderedXml and text): this machine logs
                1000 / 1001 / 1002 from ".NET Runtime" and CodexSandboxService.OpenAI.Codex too. DCS.exe must be the event's
                application / process field (1000 AppName / AppPath / "Faulting application name|path:", 1002 AppName /
                AppPath / "The program X version" / unnamed Data 1 and 6, 1001 P1 / unnamed Data 6), not any text in the XML.
  no SystemTime an XML event without TimeCreated SystemTime is kept ('<source> <id> at ? local (no SystemTime)'; wer_txt_facts
                reads the id without a time, so wer_hard still sees a 1000). The 1002 pid falls back to its 3rd unnamed Data
                value when there is no rendered "Process ID:" line and no named ProcessId.
  window end    the WER query's end t1 (naive local) is to_utc(t1, late=True): in the DST fall-back hour the LATER instant, so the
                window never ends early; t0 stays the earlier instant.

rev9 (2026-12-09 late night, review of rev8):
  WER text      the /f:text fallback raises WerUnreadable when the output has content but no event block could be parsed (was
                read as "no event"); a 1000 / 1002 from its own provider whose application field cannot be read at all is kept
                ('<source> [application field not readable] <id> at ...', conservative); one whose field reads another
                application is still dropped.
  WER 1000 pos  unnamed EventData of a 1000: AppName (0) and AppPath (10) are read (WER_APP_POS).
  before lever  the readers may pass start-only keys in judge(lever=) (readout_refly START_KEYS, readout_block5 START_KEYS): they
                count in crashed_before_lever only; lever_at_exit and the baseline use off= alone. Note label "before-lever
                check (exitrule rev8 rule)" (was "rev5 before-lever check").

rev10 (2026-12-09, review 9, cosmetic):
  lever_spec    an off of None stays None (was the string 'None'); lever_from_ini / lever_at_start read such a key as unknown,
                lever_at_exit takes its off from the marks / flown ini.
  judge         docstring: off (exit state) and lever (before-lever check only) spelled out.
  WER prefix    evidence quoting an event marked "[application field not readable]" no longer claims "for DCS.exe" (wer_prefix).
"""
import datetime as dt, glob, os, re, subprocess

import readout_block1 as rb

EXIT_GRACE_S = 180
EXIT_HANG_S = 60                       # rig close start -> its "closed normally" note (normal ~25 s, the rig's kill 90 s)
HANG_LINE = 'rendering thread is stopping unexpectedly long time'
CLOSE_START_NOTE = 'closing DCS (rig close starts)'
CTL_MIN = 2
BASELINE_BEFORE_DAYS = 3               # rev1: the window ends at the judged arm's start (was + 1 day after it)
STAMP_RX = re.compile(r'^(\d{8})-\d{4}')
MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (.+)$')
SET_RX = re.compile(r'\[([^\]]+)\]\s*(.+)$')
DCS_LOGS = os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs')
CRASHDUMPS = os.path.join(os.path.expanduser('~'), 'AppData', 'Local', 'CrashDumps')
WER_IDS = (1000, 1001, 1002)
INI_FILES = ('engine-ini-end.ini', 'engine-ini-flown.ini')
LEVER_INI = {'engine': INI_FILES, 'cheeky': ('cheeky-ini-end.ini', 'cheeky-ini-flown.ini')}   # rev3: the ini file of a lever
CHEEKY_SECTION = 'CheekyFoveatedDLSS'
WER_PID_RX = re.compile(r'(?:Faulting process id|Process ID):\s*(?:0x)?([0-9A-Fa-f]+)', re.I)
# rev4 (review 3 item 1): the rig's errors that are an exit to judge, not an abort (run-scenario-fgdiag.ps1: "DCS crashed during the
# flight (<crash>)", "DCS exited during the mission load", stopError "not running at stop" / error "DCS not running at stop (...)")
CRASH_ERR_RX = re.compile(r'(?:stopError: )?(?:DCS crashed during the flight|DCS exited during the mission load|(?:DCS )?not running at stop'
                          r'|DCS is gone (?:during|while) )')    # rev5: + the rig's "DCS is gone during / while ..." process checks
# rev5 (REVIEW 4): rig errors that pass only with hard evidence (crash file, WER Application Error of the pid, run.json crash): a
# freeze, the awake checks and a failed VR start end in the rig's own cleanup kill, so cleanupKilled is no evidence for them; rev6:
# nor is an Application Hang (1002), which the cleanup kill of a hung DCS logs by itself
HARD_ERR_RX = re.compile(r'(?:DCS frozen \(|awakeAbort: |frozenWhy: |headset not awake|headset fell asleep|restart: not awake|VR start failed)')
HARD_EVIDENCE = ('crash file(s): ', 'the rig saw a crash file: ')         # rev6: the WER part is rebuilt from x['wer_hard']
WER_PREFIX = 'WER / Application Error event(s) for DCS.exe: '
WER_UNREAD_MARK = '[application field not readable]'     # rev9: wer_filter's mark on a kept event whose application is unknown


def wer_prefix(texts):
    """rev10: the evidence prefix of wer_filter texts. WER_PREFIX says "for DCS.exe"; when a quoted event carries
    WER_UNREAD_MARK (kept conservatively, its application not shown to be DCS.exe) the prefix says so instead of claiming DCS."""
    if any(WER_UNREAD_MARK in t for t in texts):
        return 'WER / Application Error event(s) for DCS.exe or with the application field not readable (kept, conservative): '
    return WER_PREFIX
START_INI = {'engine': 'engine-ini-flown.ini', 'cheeky': 'cheeky-ini-flown.ini'}     # rev5: the ini as the flight starts with it
LEVER_INI_NAME = {'engine': 'dcsqvcull.ini', 'cheeky': 'cheekyfoveateddlss.ini'}   # rev7: the lever's ini file in live-writes.tsv
LOAD_ERR = 'DCS exited during the mission load'                                     # rev8: the rig's throw (run-scenario.ps1)
# rev8 (REVIEW 7 item 5): each WER id only from its own provider (1000 / 1002 also come from ".NET Runtime", CodexSandboxService...)
WER_PROVIDERS = {'1000': 'Application Error', '1001': 'Windows Error Reporting', '1002': 'Application Hang'}
ERR_PART_RX = re.compile(r'; (?=(?:stopError|awakeAbort|frozenWhy): )')     # rb.arm_errors joins error; stopError: ..; awakeAbort: ..


class WerUnreadable(Exception):
    """The WER / Application Error query failed: no evidence can be claimed either way."""


def system_sources():
    return os.environ.get('DCSC_EXIT_SYSTEM', '1') != '0'


# ---------------------------------------------------------------------------------------------------- small readers
def tail_lines(path, nbytes=16384):
    try:
        with open(path, 'rb') as fh:
            fh.seek(0, 2); n = fh.tell(); fh.seek(max(0, n - nbytes))
            return [l for l in fh.read().decode('utf-8', 'replace').splitlines() if l.strip()]
    except OSError:
        return []


def mission(arm):
    p = os.path.join(arm, 'dcs.log')
    try:
        with open(p, encoding='utf-8', errors='replace') as fh:
            for l in fh:
                m = MISSION_RX.search(l)
                if m:
                    return os.path.basename(m.group(1).strip().replace('\\', '/')).lower()
    except OSError:
        pass
    return ''


def regime(rj):
    o = str(rj.get('ofxrInstalledSha256') or '')
    if o.startswith('none'):
        return 'FG off'
    return 'FG on' if o else 'regime unknown'


def ini_text(path):
    """rev15: the text of an ini copy, BOM-aware (the rig's engine-ini-*.ini copies are UTF-16 LE with a BOM; the Cheeky ones
    UTF-8); None when the file cannot be read. Every reader of a flown / end ini copy decodes through this (or ini_values).
    rev16: the decode is the shared rb.decode_bom (rb2.cheeky_cut reads Cheeky's UTF-16 Loader log through it too)."""
    try:
        b = open(path, 'rb').read()
    except OSError:
        return None
    return rb.decode_bom(b)


def ini_values(path):
    s = ini_text(path)
    if s is None:
        return {}
    out, sec = {}, ''
    for l in s.splitlines():
        l = l.split(';')[0].strip()
        if l.startswith('[') and l.endswith(']'):
            sec = l[1:-1].strip()
        elif '=' in l and sec:
            k, v = l.split('=', 1); out[f'{sec}.{k.strip()}'] = v.strip()
    return out


def to_utc(t, late=False):
    """rev6: a datetime -> timezone-aware UTC (a naive one is local wall time). rev7 (REVIEW 6): a naive wall time in the DST
    fall-back hour exists twice; Python's default (fold 0) is the FIRST instant. late=True takes the LATER of the two (fold 0 /
    fold 1) - rev8: for the end of a window (the WER query's t1), so the window never ends earlier than it may."""
    if t is None:
        return None
    if t.tzinfo is not None or not late:
        return t.astimezone(dt.timezone.utc)
    return max(t.replace(fold=0).astimezone(dt.timezone.utc), t.replace(fold=1).astimezone(dt.timezone.utc))


def key_writes(arm, utc=False):
    """[(time, 'Section.Key', value)] of the rig's key writes (live-writes.tsv: time, file, "[Section] Key=Value[, Key=Value]").
    rev6: utc=True gives timezone-aware UTC times (rb.utc), else naive local (rb.naive)."""
    out = []
    for l in rb.lines(os.path.join(arm, 'live-writes.tsv')):
        p = l.split('\t')
        if len(p) < 3 or not p[0][:4].isdigit():
            continue
        try:
            t = rb.utc(p[0]) if utc else rb.naive(p[0])
        except ValueError:
            continue
        m = SET_RX.search(p[2].strip())
        if not m:
            continue
        for kv in m.group(2).split(', '):
            if '=' in kv:
                k, v = kv.split('=', 1); out.append((t, f'{m.group(1).strip()}.{k.strip()}', v.strip()))
    return sorted(out, key=lambda x: x[0])


def lever_spec(key, spec):
    """rev3: the reader's lever spec of one 'Section.Key' -> dict(off, on, ini, absent). A plain value is the off value; its ini
    is 'cheeky' for the Cheeky section, else 'engine'; absent unknown (None). rev10: an off of None stays None (was the string
    'None', which no ini value equals: the key read as engaged / on with "off None" printed); the callers treat it as unknown."""
    d = dict(spec) if isinstance(spec, dict) else dict(off=spec)
    d['off'] = None if d.get('off') is None else str(d['off'])
    d['on'] = None if d.get('on') is None else str(d['on'])
    d['absent'] = None if d.get('absent') is None else str(d['absent'])
    d['ini'] = d.get('ini') or ('cheeky' if key.split('.', 1)[0] == CHEEKY_SECTION else 'engine')
    return d


def lever_from_ini(arm, off):
    """rev3: ('engaged' | 'off' | 'no writes', detail) of the reader's keys from the ini the arm closed with, per key its own ini
    (lever_spec: engine or Cheeky, the end ini else the flown one; rev4: a Cheeky key read from cheeky-ini-flown.ini says "start
    state (no end copy)": that copy is the ini at the start of the flight). A key missing from an existing ini takes the spec's 'absent'
    value (the module default the reader gives); without it, or without the ini, the key is unknown. Any key engaged ->
    'engaged'; else any unknown -> 'no writes' (unknown); else 'off'. None when no key's ini exists (the caller says unknown)."""
    eng, unk, parts, seen = False, False, [], False
    for k in sorted(off):
        sp = lever_spec(k, off[k])
        f = next((x for x in LEVER_INI.get(sp['ini'], INI_FILES) if os.path.exists(os.path.join(arm, x))), None)
        if not f:
            unk = True
            parts.append(f'{k}: no {" / ".join(LEVER_INI.get(sp["ini"], INI_FILES))} (unknown)')
            continue
        seen = True
        cur = ini_values(os.path.join(arm, f)).get(k)
        src = 'in ' + f
        if sp['ini'] == 'cheeky' and f == 'cheeky-ini-flown.ini':      # rev4: the flown copy is the start of the flight
            src += ', start state (no end copy)'
        if cur is None and sp['absent'] is not None:
            cur, src = sp['absent'], f'absent from {f} = module default {sp["absent"]}'
        if cur is None:
            unk = True
            parts.append(f'{k} absent from {f}, its default not given (unknown; off {sp["off"]})')
            continue
        if sp['off'] is None:      # rev10: no off value given: the state is unknown, not "engaged against 'None'"
            unk = True
            parts.append(f'{k}={cur} {src} (its off value not given: unknown)')
            continue
        if cur != sp['off']:
            eng = True
        parts.append(f'{k}={cur} {src} (off {sp["off"]}' + (f', on {sp["on"]}' if sp['on'] is not None else '') + ')')
    if not seen:
        return None
    return ('engaged' if eng else 'no writes' if unk else 'off'), 'no rig key writes; ' + '; '.join(parts) + (
        ' -> lever state unknown (counted as engaged at exit; never a clean control)' if unk and not eng else '')


def lever_at_exit(arm, off=None):
    """('engaged' | 'off' | 'no writes', detail). off = {'Section.Key': off value} (the reader's own key); without it every key
    the rig wrote is read and its off value is the value in effect at the first "block k off" mark (else "aa 1", else the
    flown engine ini, else its first write). 'no writes' = the state is unknown (judged arm: counted engaged; baseline: not a
    control). rev1: with off given and no writes of its key, the engine ini decides (lever_from_ini)."""
    w = key_writes(arm)
    if off:
        w = [x for x in w if x[1] in off]
    if not w:
        if off:
            r = lever_from_ini(arm, off)
            if r:
                return r
            files = sorted({f for k in off for f in LEVER_INI.get(lever_spec(k, off[k])['ini'], INI_FILES)})
            return 'no writes', (f'no rig key writes in live-writes.tsv and no ini of the lever ({" / ".join(files)}): lever state unknown '
                                 '(counted as engaged at exit)')
        return 'no writes', 'no rig key writes in live-writes.tsv (counted as engaged at exit)'
    mk = rb.marks(arm)
    ref_t = next((t for t, l in mk if re.match(r'^w?block \d+ off$', l)), None) or next((t for t, l in mk if l == 'aa 1'), None)
    flown = ini_values(os.path.join(arm, 'engine-ini-flown.ini'))
    eng, parts = False, []
    for k in sorted({x[1] for x in w}):
        kw = [x for x in w if x[1] == k]
        if off and k in off and lever_spec(k, off[k])['off'] is not None:   # rev10: an off of None -> the marks / flown ini
            ref = lever_spec(k, off[k])['off']
        else:
            before = [x for x in kw if ref_t and x[0] <= ref_t + dt.timedelta(seconds=1)]
            ref = before[-1][2] if before else flown.get(k, kw[0][2])
        last = kw[-1][2]
        if last != ref:
            eng = True
        parts.append(f'{k}={last} at exit (off {ref}, last write {kw[-1][0]:%H:%M:%S})')
    return ('engaged' if eng else 'off'), '; '.join(parts)


def steps_lines(rig):
    """The rig's notes: rig\\steps.log; when it is missing or empty, the run folder's runner-*.txt (the same notes)."""
    if not rig:
        return []
    ls = rb.lines(os.path.join(rig, 'steps.log'))
    if ls:
        return ls
    out = []
    for p in sorted(glob.glob(os.path.join(os.path.dirname(os.path.abspath(rig)), 'runner-*.txt'))):
        out += rb.lines(p)
    return out


def step_time(l):
    try:
        return dt.datetime.strptime(l[:19], '%Y-%m-%d %H:%M:%S')
    except ValueError:
        return None


def close_how(l):
    return ('killed' if 'did not close in 90 s: killed' in l else 'normal' if 'DCS closed normally' in l else
            'cleanup' if 'closed in the cleanup' in l else 'not running' if 'was not running at stop' in l else '')


def rig_close(arm, steps):
    """(time of the rig's close note, how) or (None, '')."""
    c = rig_close_facts(arm, steps)
    return c['t'], c['how']


def rig_close_facts(arm, steps):
    """The rig's close of one arm from its steps notes: dict(t = the close note's time, how, start = the "closing DCS (rig close
    starts)" note's time or None, before = the time of the arm's last note before the close note (that note excluded) or None)."""
    name = os.path.basename(arm)
    out = dict(t=None, how='', start=None, before=None)
    last = None
    for l in steps:
        if f' {name} ' not in l:
            continue
        how = close_how(l)
        t = step_time(l)
        if how:
            out.update(t=t, how=how, before=last)
            return out
        if CLOSE_START_NOTE in l:
            out['start'] = t
            continue
        if t:
            last = t
    return out


def wer_events(t0, t1, pid=None, crash=False):
    """WER / Application Error / Application Hang events naming DCS.exe between t0 and t1 (naive local); [] when the machine-wide
    sources are off (DCSC_EXIT_SYSTEM=0) or a time is missing. rev1: newest first (/rd:true), no count limit (the window is
    minutes), filtered on DCS.exe here; a failed query raises WerUnreadable (never read as "no event"). rev3: with pid (run.json
    "pid"), events 1000 / 1002 of another DCS process are dropped (an event whose pid cannot be read is kept). rev4: the date is
    local time (wevtutil's text "Z" is wrong, see REVIEW 3) and a 1001 counts only under the REVIEW 4 rule (wer_filter; crash = a
    crash file is in the window). rev8 (REVIEW 7): each id only from its provider (WER_PROVIDERS) in the XPath; the window end t1
    is the LATER instant of an ambiguous wall time (to_utc late: the DST fall-back hour), t0 the earlier."""
    if not system_sources() or not t0 or not t1:
        return []
    u = lambda t, late=False: to_utc(t, late=late).strftime('%Y-%m-%dT%H:%M:%S.000Z')
    ids = ' or '.join(f"(Provider[@Name='{WER_PROVIDERS[str(i)]}'] and EventID={i})" for i in WER_IDS)
    q = f"*[System[({ids}) and TimeCreated[@SystemTime>='{u(t0)}' and @SystemTime<='{u(t1, True)}']]]"
    err = ''
    for fmt in ('RenderedXml', 'text'):        # rev7 (REVIEW 6): the XML's SystemTime (UTC) first, the text output as the fallback
        try:
            p = subprocess.run(['wevtutil', 'qe', 'Application', f'/q:{q}', f'/f:{fmt}', '/rd:true'], capture_output=True, text=True,
                               encoding='utf-8', errors='replace', timeout=60, stdin=subprocess.DEVNULL)
        except (OSError, subprocess.SubprocessError) as e:
            err = f'{type(e).__name__}: {e}'[:160]; continue
        if p.returncode != 0:
            err = f'wevtutil exit {p.returncode}: {(p.stderr or p.stdout or "").strip()[:160]}'; continue
        out = p.stdout or ''
        if fmt == 'RenderedXml' and out.strip() and wer_xml_events(out) is None:
            err = 'RenderedXml output not parsable'; continue
        return wer_filter(out, pid, crash)
    raise WerUnreadable(err)


WER_ID_RX = re.compile(r' (\d{3,5}) at ')
WER_TXT_RX = re.compile(r' (\d{3,5}) at (\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) local(?: \[SystemTime (\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?)Z\])?$')


def wer_txt_facts(txt):
    """rev6: (event id, aware UTC time or None) of one wer_filter text ('<source> <id> at YYYY-MM-DD HH:MM:SS local'). rev7: the
    event's SystemTime (UTC) when the text has it; else the local wall time, the LATER instant when ambiguous (to_utc late).
    rev8 (REVIEW 7 item 6): the id is read even when the time is missing ('<source> <id> at ? ...')."""
    i = WER_ID_RX.search(txt or '')
    m = WER_TXT_RX.search(txt or '')
    if not m:
        return (i.group(1) if i else None), None
    if m.group(3):
        try:
            s = m.group(3)
            if '.' in s:
                s = s[:s.index('.') + 7]                   # Python parses at most 6 fraction digits
            return m.group(1), dt.datetime.fromisoformat(s).replace(tzinfo=dt.timezone.utc)
        except ValueError:
            pass
    try:
        return m.group(1), to_utc(dt.datetime.strptime(m.group(2), '%Y-%m-%d %H:%M:%S'), late=True)
    except ValueError:
        return m.group(1), None


# rev8 (REVIEW 7 item 5): the application of an event, per id: rendered message lines, named EventData, unnamed positions
WER_APP_RX = {'1000': (r'^\s*Faulting application name:\s*([^,\r\n]+)', r'^\s*Faulting application path:\s*(.+?)\s*$'),
              '1002': (r'The program (\S+) version',),
              '1001': (r'^\s*P1:\s*(.+?)\s*$',)}
WER_APP_DATA = {'1000': ('AppName', 'AppPath'), '1002': ('AppName', 'AppPath'), '1001': ('P1',)}
WER_APP_POS = {'1000': (0, 10), '1002': (0, 5), '1001': (5,)}   # classic unnamed EventData: 1000 AppName (0) .. AppPath (10); 1002 AppName, ..., AppPath; 1001 P1


def wer_app_values(eid, msg, data=()):
    """rev9: [value] of the event's application / process fields (WER_APP_*: rendered message lines, named EventData, unnamed
    positions), blanks dropped; [] when none can be read."""
    vals = [m.group(1) for rx in WER_APP_RX.get(eid, ()) for m in re.finditer(rx, msg or '', re.M)]
    named = {n: v for n, v in data if n}
    vals += [named[n] for n in WER_APP_DATA.get(eid, ()) if n in named]
    if data and not named:
        vals += [data[i][1] for i in WER_APP_POS.get(eid, ()) if i < len(data)]
    return [v for v in vals if (v or '').strip()]


def wer_is_dcs(eid, msg, data=()):
    """rev8 (REVIEW 7 item 5): True when the event's application / process field (WER_APP_*) is DCS.exe (a file name or a path
    ending in it), not when DCS.exe appears anywhere else in the event."""
    return any(os.path.basename(v.strip().replace('\\', '/')).lower() == 'dcs.exe' for v in wer_app_values(eid, msg, data))


def _hex(s):
    try:
        return int(str(s).strip(), 16)
    except ValueError:
        return None


def wer_xml_events(text):
    """rev7 (REVIEW 6): wevtutil /f:RenderedXml output -> [dict(eid, src, systime 'YYYY-MM-DDTHH:MM:SS.fffffffZ' or '', msg,
    data [(name, value)])], or None when the text is not that XML (the caller falls back to the /f:text query / parser)."""
    import xml.etree.ElementTree as ET
    chunks = re.findall(r'<Event[\s>].*?</Event>', text or '', re.S)
    if not chunks:
        return None
    ns = {'e': 'http://schemas.microsoft.com/win/2004/08/events/event'}
    out = []
    for c in chunks:
        try:
            e = ET.fromstring(c)
        except ET.ParseError:
            return None
        prov, eid, tc, msg = (e.find(p, ns) for p in ('e:System/e:Provider', 'e:System/e:EventID', 'e:System/e:TimeCreated', 'e:RenderingInfo/e:Message'))
        out.append(dict(eid=(eid.text or '?').strip() if eid is not None else '?', src=prov.get('Name', '?') if prov is not None else '?',
                        systime=(tc.get('SystemTime') or '') if tc is not None else '', msg=msg.text if msg is not None and msg.text else '',
                        data=[(d.get('Name') or '', d.text or '') for d in e.iter('{%s}Data' % ns['e'])]))
    return out


def wer_pid(eid, msg, data=()):
    """rev8: the process id of a 1000 / 1002 event: the rendered "Faulting process id: 0x.." / "Process ID: .." line, else the
    named EventData ProcessId, else (1002, unnamed EventData, REVIEW 7 item 6) its 3rd value; None when not readable."""
    if eid not in ('1000', '1002'):
        return None
    m = WER_PID_RX.search(msg or '')
    if m:
        return _hex(m.group(1))
    named = {n.lower(): v for n, v in data if n}
    if 'processid' in named:
        return _hex(named['processid'])
    if eid == '1002' and data and not named and len(data) > 2:
        return _hex(data[2][1])
    return None


def wer_hard(we, crash=False):
    """rev6 (REVIEW 5): the WER texts (wer_filter, already pid-filtered) that are HARD evidence: Application Error 1000; a 1001
    only alongside a kept 1000 or a crash file; never an Application Hang 1002 (the rig's cleanup kill of a hung DCS logs one)."""
    ids = [wer_txt_facts(t)[0] for t in we]
    has1000 = '1000' in ids
    return [t for t, i in zip(we, ids) if i == '1000' or (i == '1001' and (has1000 or crash))]


def local_date(s):
    """rev4 (review 3 item 5): wevtutil /f:text "Date:" -> 'YYYY-MM-DD HH:MM:SS local' (the text is local time; its Z is dropped)."""
    if not s:
        return '?'
    d = s.strip().rstrip('Zz').replace('T', ' ')
    return d.split('.')[0] + ' local'


def wer_filter(text, pid=None, crash=False):
    """The events of wevtutil output (RenderedXml, else /f:text) that count for one DCS (wer_events' filter, split out for the
    tests). rev8 (REVIEW 7): only an id from its provider (1000 Application Error, 1002 Application Hang, 1001 Windows Error
    Reporting) whose application field is DCS.exe (wer_is_dcs). 1000 / 1002: with pid, one whose pid is readable and differs
    is dropped. 1001 (rev5, REVIEW 4): with pid, kept only when a kept 1000 / 1002 of that pid is in the same output (window) or
    a crash file is in the window (crash); without a pid every DCS.exe 1001 counts. An XML event without a SystemTime is kept
    ('<source> <id> at ? local (no SystemTime)')."""
    evs = []
    xev = wer_xml_events(text) if '<Event' in (text or '') else None     # rev7: RenderedXml (SystemTime, UTC) or the text format
    for x in xev or []:
        e = x['eid']
        if WER_PROVIDERS.get(e) != x['src'] or not wer_is_dcs(e, x['msg'], x['data']):
            continue
        st = x['systime'].rstrip('Zz')
        try:
            loc = dt.datetime.fromisoformat(st[:st.index('.') + 7] if '.' in st else st).replace(tzinfo=dt.timezone.utc).astimezone()
            when = f'{loc:%Y-%m-%d %H:%M:%S} local [SystemTime {st}Z]'
        except ValueError:
            when = '? local (no SystemTime)'
        evs.append(dict(eid=e, pid=wer_pid(e, x['msg'], x['data']), txt=f'{x["src"]} {e} at {when}'))
    chunks = [] if xev is not None else [c for c in re.split(r'(?m)^Event\[\d+\]', text or '') if re.search(r'Event ID:\s*\d+', c)]
    if xev is None and (text or '').strip() and not chunks:    # rev9: output with content but no event parsed: unreadable, not "no event"
        raise WerUnreadable(f'wevtutil output has {len(text.strip())} characters but no event could be parsed (starts "{text.strip()[:60]}")')
    for ev in chunks:
        date = re.search(r'Date:\s*(\S+)', ev); src = re.search(r'Source:\s*(.+)', ev); eid = re.search(r'Event ID:\s*(\d+)', ev)
        e, s = (eid.group(1) if eid else '?'), (src.group(1).strip() if src else '?')
        desc = ev.split('Description:', 1)[1] if 'Description:' in ev else ''
        if WER_PROVIDERS.get(e) != s:
            continue
        unread = e in ('1000', '1002') and not wer_app_values(e, desc)    # rev9: its application field cannot be read: kept (it may be DCS)
        if not unread and not wer_is_dcs(e, desc):
            continue
        evs.append(dict(eid=e, pid=wer_pid(e, desc), txt=f'{s} {WER_UNREAD_MARK + " " if unread else ""}{e} at '
                                                         f'{local_date(date.group(1) if date else "")}'))
    mine = [x for x in evs if x['eid'] in ('1000', '1002') and not (pid and x['pid'] is not None and x['pid'] != int(pid))]
    out = []
    for x in evs:
        if x['eid'] in ('1000', '1002'):
            if x in mine:
                out.append(x['txt'])
        elif x['eid'] == '1001' and pid and not mine and not crash:    # rev5: a pid-less 1001 needs this pid's 1000 / 1002 or a crash file
            continue
        else:
            out.append(x['txt'])
    return out


def error_kind(e):
    """rev5 (REVIEW 4): 'exit' when every part of one rig error text (rb.arm_errors) is an exit error (CRASH_ERR_RX); 'hard' when
    every part is an exit error or a HARD_ERR_RX error (frozen, awake, VR start failed) and at least one is the latter; else
    'block'. Anchored: each part must start with the pattern."""
    parts = [p.strip() for p in ERR_PART_RX.split(e or '') if p.strip()]
    if not parts:
        return 'block'
    if all(CRASH_ERR_RX.match(p) for p in parts):
        return 'exit'
    if all(CRASH_ERR_RX.match(p) or HARD_ERR_RX.match(p) for p in parts):
        return 'hard'
    return 'block'


def is_exit_error(e):
    """rev4 (review 3 item 1): True when every part of one rig error text (rb.arm_errors) is a crash / not-running error (rev5: or
    "DCS is gone during / while ...")."""
    return error_kind(e) == 'exit'


def hard_evidence(arm, dcs_logs=None):
    """rev5 (REVIEW 4), rev6 (REVIEW 5): the hard crash evidence of one arm: crash files (arm folder; the DCS log folder and
    CrashDumps in the window), run.json "crash", a WER Application Error (1000) of its pid (a 1001 only alongside it or a crash
    file; wer_hard). Never an Application Hang (1002), the rig's kills, the exit code or an exit hang (the rig's cleanup after a
    freeze kills DCS, and a hung DCS killed logs a 1002 by itself). [] when the arm folder is missing."""
    if not arm or not os.path.isdir(arm):
        return []
    x = arm_exit(arm, None, dcs_logs)
    out = [e for e in x['evidence'] if e.startswith(HARD_EVIDENCE)]
    wh = wer_hard(x.get('wer') or [], crash=bool(out))
    if wh:
        out.append(wer_prefix(wh[:3]) + '; '.join(wh[:3]))
    return out


def split_rig_errors(errs, dcs_logs=None):
    """rev4 (review 3 item 1), rev5 (REVIEW 4): [(arm, error)] (rb.arm_errors) -> (blocking, passed). passed = exit errors (crash,
    mission-load exit, not running at stop, "DCS is gone ...") and the HARD errors (frozen, awake, VR start failed) of an arm
    with hard evidence (hard_evidence; its text is appended to the error); the exit verdict reads them (a KILL stands).
    blocking = any other error, and a HARD error without hard evidence: NO DATA / INVALID."""
    block, passed = [], []
    for a, e in errs:
        k = error_kind(e)
        if k == 'exit':
            passed.append((a, e))
        elif k == 'hard':
            ev = hard_evidence(a, dcs_logs)
            if ev:
                passed.append((a, f'{e} [rev5: hard evidence: {"; ".join(ev)[:200]}]'))
            else:
                block.append((a, f'{e} [rev5: no hard evidence (crash file, WER event of the pid, run.json crash); the rig\'s cleanup kill is none]'))
        else:
            block.append((a, e))
    return block, passed


# ---------------------------------------------------------------------------------------------------- rev8: crash before the lever
def lever_at_start(arm, lever):
    """rev5: ('off' | 'on' | 'unknown', detail) of the lever at the START of the flight, from the flown ini of each key
    (engine-ini-flown.ini / cheeky-ini-flown.ini; lever = {'Section.Key': spec}, lever_spec). A key missing from the ini takes
    the spec's 'absent' (the module default the reader gives); no ini, no default or another ini kind (ofxr) = unknown."""
    if not lever:
        return 'unknown', 'no lever spec'
    on, unk, parts = False, False, []
    for k in sorted(lever):
        sp = lever_spec(k, lever[k])
        f = START_INI.get(sp['ini'])
        if not f or not os.path.exists(os.path.join(arm, f)):
            unk = True; parts.append(f'{k}: no {f or sp["ini"] + " start ini"}'); continue
        cur = ini_values(os.path.join(arm, f)).get(k)
        src = f'in {f}'
        if cur is None and sp['absent'] is not None:
            cur, src = sp['absent'], f'absent from {f} = module default {sp["absent"]}'
        if cur is None:
            unk = True; parts.append(f'{k} absent from {f}, no default given'); continue
        if sp['off'] is None:      # rev10: no off value given: unknown (was "on" against the string 'None')
            unk = True; parts.append(f'{k}={cur} {src}, its off value not given'); continue
        if cur != sp['off']:
            on = True
        parts.append(f'{k}={cur} {src} (off {sp["off"]})')
    return ('on' if on else 'unknown' if unk else 'off'), '; '.join(parts)


def lever_ini_lines(arm, lever):
    """rev8 (REVIEW 7): [line] of live-writes.tsv that may touch the lever: a line for the lever's ini file (LEVER_INI_NAME by
    file name, parsed or not, e.g. "(whole file from live-apply ...)"), a parsed "[Section] ..." line of a lever key's section
    in any file, or a line whose file cannot be read. Only the header is skipped."""
    names = {LEVER_INI_NAME.get(lever_spec(k, lever[k])['ini']) for k in lever}
    secs = {k.split('.', 1)[0] for k in lever}
    out = []
    for l in rb.lines(os.path.join(arm, 'live-writes.tsv')):
        q = l.split('\t')
        if not l.strip() or q[0].strip().lower() == 'time':
            continue
        f = os.path.basename(q[1].strip().replace('\\', '/')).lower() if len(q) > 1 else None
        m = SET_RX.search(q[2].strip()) if len(q) > 2 else None
        if f is None or f in names or None in names or (m and m.group(1).strip() in secs):
            out.append(l.strip())
    return out


def crashed_before_lever(arm, lever, dcs_logs=None, x=None):
    """rev8 (REVIEW 7): (True, evidence) ONLY when (1) run.json "error" is the rig's "DCS exited during the mission load" (no
    FLY: no scheduled live write can have happened), (2) the flown ini shows every lever key off at the start (lever_at_start:
    a missing key = the spec's 'absent', no default = unknown = not off) and (3) live-writes.tsv has no line at all for the
    lever's ini (lever_ini_lines). Anything else -> (False, why): the exit verdict stands. dcs_logs / x are accepted for the
    callers and unused. The dcs.log mission line is printed as a note only."""
    if not lever:
        return False, 'no lever spec given: the crash is not placed against the lever'
    err = str(rb.run_json(arm).get('error') or '').strip()
    if err != LOAD_ERR:
        return False, (f'not a mission-load crash (run.json error: "{err[:120]}"; only "{LOAD_ERR}" is placed before the lever, '
                       'exitrule rev8)' if err else f'no run.json error "{LOAD_ERR}": only a mission-load crash is placed before the lever (exitrule rev8)')
    st, sd = lever_at_start(arm, lever)
    if st != 'off':
        return False, (f'the lever was already on at the start of the flight ({sd})' if st == 'on' else
                       f'the lever\'s start state is not shown off ({sd})')
    wl = lever_ini_lines(arm, lever)
    if wl:
        return False, (f'live-writes.tsv has {len(wl)} line(s) that may touch the lever\'s ini (first: "{wl[0][:160]}"): '
                       'not shown never switched (exitrule rev8)')
    p = os.path.join(arm, 'dcs.log')
    ml = ('' if not os.path.exists(p) else '; dcs.log has no "loadMission" line' if not mission(arm) else
          f'; dcs.log loadMission {mission(arm)}')
    return True, (f'lever off at the start ({sd}); DCS died during the mission load (the rig: "{LOAD_ERR}"); no live-writes.tsv '
                  f'line for the lever\'s ini' + ml + ' (notes)')


BEFORE_STATUS = 'NO DATA (crashed before the lever was switched)'


def before_note(txt):
    return f'crashed before the lever was switched: {txt} -> {BEFORE_STATUS}, not a KILL (exitrule rev8)'


def crash_files(arm, dcs_logs, t0, t1):
    """[text] of the crash files of one arm: arm folder (any time); the DCS log folder and CrashDumps: mtime in t0..t1 (naive
    local)."""
    out = [f'{os.path.basename(p)} (arm folder)' for p in
           glob.glob(os.path.join(arm, '**', 'dcs*.crash'), recursive=True) + glob.glob(os.path.join(arm, '**', '*.dmp'), recursive=True)]
    dirs = [(dcs_logs, ('dcs*.crash', '*.dmp'))] + ([(CRASHDUMPS, ('DCS.exe*.dmp',))] if system_sources() else [])
    for d, pats in dirs:
        if not d or not os.path.isdir(d) or not t0 or not t1:
            continue
        for pat in pats:
            for p in glob.glob(os.path.join(d, pat)):
                m = dt.datetime.fromtimestamp(os.path.getmtime(p))
                if t0 <= m <= t1:
                    out.append(f'{os.path.basename(p)} {m:%H:%M:%S}')
    return sorted(set(out))


def _naive_or_none(s):
    try:
        return rb.naive(s) if s else None
    except (ValueError, TypeError, AttributeError):
        return None


def next_start(arm, start):
    """rev3: the earliest run.json "started" later than start among the other arms of this run (rig folder) and of the other
    <yyyyMMdd-HHmm> runs under the same runs root, or None."""
    if not start:
        return None
    rig = os.path.dirname(os.path.abspath(arm))
    run = os.path.dirname(rig)
    pats = [os.path.join(rig, '*', 'run.json')]
    root = runs_root_of(run)
    if root:
        pats.append(os.path.join(root, '*', 'rig', '*', 'run.json'))
    me = os.path.normcase(os.path.abspath(arm))
    best = None
    for p in set(x for pat in pats for x in glob.glob(pat)):
        a = os.path.dirname(p)
        if os.path.normcase(os.path.abspath(a)) == me:
            continue
        if root and os.path.normcase(os.path.dirname(os.path.dirname(a))) != os.path.normcase(run) \
                and not STAMP_RX.match(os.path.basename(os.path.dirname(os.path.dirname(a)))):
            continue
        s = _naive_or_none(rb.run_json(a).get('started'))
        if s and s > start and (best is None or s < best[0]):
            best = (s, a)
    return best


# ---------------------------------------------------------------------------------------------------- one arm
def arm_exit(arm, rig=None, dcs_logs=None, with_system=True):
    """The exit facts of one arm: log closed, last line, evidence list, unresolved list (rev1), close note, exit_s (seconds from
    the close start to the close note) and its basis."""
    rig = rig or os.path.dirname(arm)
    rj = rb.run_json(arm)
    tl = tail_lines(os.path.join(arm, 'dcs.log'))
    start = _naive_or_none(rj.get('started'))
    mk = rb.marks(arm)
    last_mark = mk[-1][0] if mk else None
    cf_ = rig_close_facts(arm, steps_lines(rig))
    ct, how = cf_['t'], cf_['how']
    p = os.path.join(arm, 'dcs.log')
    cand = [t for t in (ct, last_mark, dt.datetime.fromtimestamp(os.path.getmtime(p)) if os.path.exists(p) else None) if t]
    end = max(cand) if cand else None
    t1 = end + dt.timedelta(seconds=EXIT_GRACE_S) if end else None
    t1_basis = f'the close + {EXIT_GRACE_S} s' if t1 else 'no end time'
    nx = next_start(arm, start) if with_system and t1 else None       # rev3: the window ends at the next DCS start
    if nx and nx[0] < t1:
        t1, t1_basis = nx[0], f'the next DCS start ({os.path.basename(os.path.dirname(os.path.dirname(nx[1])))}\\{os.path.basename(nx[1])} started {nx[0]:%H:%M:%S})'
    # the close start (rev1, review 1 item 3)
    cs = _naive_or_none(rj.get('closeStarted'))
    if cs:
        basis, basis_txt = cs, 'the rig\'s close start (run.json closeStarted)'
    elif cf_['start']:
        basis, basis_txt = cf_['start'], 'the rig\'s "closing DCS" note'
    else:
        c2 = [(t, w) for t, w in ((last_mark, 'the last mark'), (cf_['before'], 'the arm\'s last rig note before the close')) if t]
        basis, basis_txt = max(c2, key=lambda x: x[0]) if c2 else (None, '')
        if basis_txt:
            basis_txt += ' (no closeStarted: older rig)'
    exit_s = (ct - basis).total_seconds() if ct and basis else None
    ev, unres, we, pid = [], [], [], None
    cf = crash_files(arm, dcs_logs if with_system else None, start, t1) if with_system else \
        [f'{os.path.basename(x)} (arm folder)' for x in glob.glob(os.path.join(arm, '**', 'dcs*.crash'), recursive=True) + glob.glob(os.path.join(arm, '**', '*.dmp'), recursive=True)]
    if cf:
        ev.append('crash file(s): ' + ', '.join(cf[:4]))
    if rj.get('crash'):
        ev.append(f'the rig saw a crash file: {rj["crash"]}')
    if with_system:
        if system_sources() and not start:
            unres.append('run.json has no "started": the crash-file / dump / WER window cannot be set')
        pid = rj.get('pid') if isinstance(rj.get('pid'), int) and not isinstance(rj.get('pid'), bool) and rj.get('pid') > 0 else None
        try:
            we = (wer_events(start, t1, pid, crash=bool(cf) or bool(rj.get('crash'))) if pid else wer_events(start, t1))   # rev5: 1001 rule
        except WerUnreadable as e:
            we = []
            unres.append(f'WER not readable ({e})')
        if we:
            ev.append(wer_prefix(we[:3]) + '; '.join(we[:3]))
    killed = rj.get('exitKilled') is True or how == 'killed'
    if killed:
        ev.append('the rig killed DCS at the exit (did not close in 90 s)')
    if rj.get('cleanupKilled') is True:                                 # rev3 (review 2 item 8)
        ev.append('the rig\'s cleanup killed DCS (run.json cleanupKilled)')
        killed = True
    ec = rj.get('exitCode')
    if not killed and isinstance(ec, int) and not isinstance(ec, bool) and ec != 0:
        ev.append(f'DCS exit code {ec} (nonzero, not killed by the rig)')
    if any(HANG_LINE in l for l in tl):
        ev.append(f'exit hang: dcs.log "{HANG_LINE}"')
    if how == 'normal' and exit_s is not None and exit_s > EXIT_HANG_S:
        ev.append(f'exit hang: {exit_s:.0f} s from {basis_txt} to the rig\'s close note (limit {EXIT_HANG_S} s)')
    if not killed and how != 'normal':
        unres.append({'': 'no rig close note for this arm (the close cannot be shown normal)',
                      'cleanup': 'DCS closed in the rig\'s cleanup, not its normal close',
                      'not running': 'DCS was not running when the rig stopped the flight (it ended before the close; no crash file found)'}
                     .get(how, f'rig close "{how}"'))
    return dict(has_log=bool(tl), closed=bool(tl) and '=== Log closed' in tl[-1], last=(tl[-1].strip()[:160] if tl else ''), evidence=ev,
                unresolved=unres, close=ct, how=how, exit_s=exit_s, exit_basis=basis_txt, start=start, mission=mission(arm), regime=regime(rj),
                t1=t1, t1_basis=t1_basis, wer=list(we), pid=pid if with_system else None, dcs_logs=dcs_logs if with_system else None)


def exit_text(x):
    """One line of the exit facts (used by the readers' notes)."""
    return (f'dcs.log {"closed" if x["closed"] else "NOT closed (last: " + x["last"][:120] + ")" if x["has_log"] else "missing"}; rig close {x["how"] or "not noted"}'
            + (f' {x["exit_s"]:.0f} s after {x["exit_basis"]}' if x['exit_s'] is not None else '') + '; evidence: ' + ('; '.join(x['evidence']) or 'none')
            + ('; NOT RESOLVED: ' + '; '.join(x['unresolved']) if x.get('unresolved') and not x['evidence'] else ''))


def runs_root_of(run):
    """The runs root (fg-diag\\runs) of a run folder named <yyyyMMdd-HHmm>..., else None (no baseline)."""
    run = os.path.abspath(run)
    return os.path.dirname(run) if STAMP_RX.match(os.path.basename(run)) else None


def baseline(arm, root, mis, reg, start, off=None):
    """Control arms of the same mission and regime started in the BASELINE_BEFORE_DAYS before this arm's start, other runs only:
    dict(closed, open, evidence, engaged, unknown) of names. off given: an arm with THIS lever engaged at exit is not a control;
    without it any lever engaged at exit excludes the arm. rev1: an arm whose lever state is unknown ('no writes') or whose close
    is not noted normal is counted under 'unknown', not as a control."""
    out = dict(closed=[], open=[], evidence=[], engaged=[], unknown=[])
    if not root or not os.path.isdir(root) or not mis:
        return out
    me = os.path.normcase(os.path.abspath(arm))
    my_run = os.path.normcase(os.path.dirname(os.path.dirname(os.path.abspath(arm))))
    hi = start or dt.datetime.now()
    lo = hi - dt.timedelta(days=BASELINE_BEFORE_DAYS)
    for run in sorted(os.listdir(root)):
        m = STAMP_RX.match(run)
        if not m:
            continue
        if os.path.normcase(os.path.abspath(os.path.join(root, run))) == my_run:
            continue
        try:
            day = dt.datetime.strptime(m.group(1), '%Y%m%d')
        except ValueError:
            continue
        if day < lo.replace(hour=0, minute=0, second=0, microsecond=0) or day > hi:
            continue
        rig = os.path.join(root, run, 'rig')
        for rjp in sorted(glob.glob(os.path.join(rig, '*', 'run.json'))):
            a = os.path.dirname(rjp)
            if os.path.normcase(os.path.abspath(a)) == me or not os.path.exists(os.path.join(a, 'dcs.log')):
                continue
            rj = rb.run_json(a)
            s = _naive_or_none(rj.get('started'))
            if not s or not (lo <= s < hi) or regime(rj) != reg or mission(a) != mis:
                continue
            x = arm_exit(a, rig, None, with_system=False)
            nm = f'{run}\\{os.path.basename(a)}'
            lev = lever_at_exit(a, off)[0]
            if x['evidence']:
                out['evidence'].append(nm)
            elif lev == 'engaged':
                out['engaged'].append(nm)
            elif lev == 'no writes' or x['how'] != 'normal':
                out['unknown'].append(nm)
            elif x['closed']:
                out['closed'].append(nm)
            elif x['has_log']:
                out['open'].append(nm)
    return out


def judge(arm, rig=None, dcs_logs=None, run=None, off=None, runs_root=None, lever=None):
    """The exit verdict of one arm: dict(verdict 'clean' | 'kill' | 'report' | 'unresolved', kill [reasons], unresolved
    [reasons], notes [lines], x, lever, base). run = the run folder (its parent is the runs root of the baseline).
    rev10 (the two lever arguments, spelled out):
      off    {'Section.Key': lever spec (lever_spec) or a plain off value}: the keys whose state AT EXIT is read (lever_at_exit,
             also for the baseline arms). None = every key the rig wrote, its off value taken at the first "block k off" mark.
      lever  the same shape, used ONLY by the before-lever check below (crashed_before_lever); it never changes the exit
             state. readout_block5 passes lever only (its exit state = every written key); with both given, lever is used
             for the before-check and off for the exit state.
    'unresolved' (rev1): no evidence, but its absence is not shown (no normal close note, WER not readable, no start time;
    rev3: no dcs.log, or a baseline KILL with one of those): never a KILL, never clean. rev3: 'nolog' is no longer returned
    (it is 'unresolved' with the reason "no dcs.log"). rev5: a 'kill' carries before = crashed_before_lever(arm, lever or off)
    (True, evidence) / (False, why); the readers turn before[0] into NO DATA "crashed before the lever was switched"."""
    r = _judge(arm, rig, dcs_logs, run, off, runs_root)
    if r['verdict'] == 'kill' and (lever or off):
        r['before'] = crashed_before_lever(arm, lever or off, dcs_logs, r['x'])
        r['notes'] = r['notes'] + [('before-lever check (exitrule rev8 rule): ' + (before_note(r['before'][1]) if r['before'][0] else 'not before the lever: ' + r['before'][1]))]
    else:
        r['before'] = (False, '')
    return r


BASELINE_NOTE_PREFIX = 'dcs.log not closed'


def baseline_note(j):
    """rev6 (REVIEW 5): the baseline note of a judge() result, found by its prefix (judge appends the before-lever note after it,
    so notes[-1] is not the baseline); '' when there is none."""
    return next((n for n in reversed(j.get('notes') or []) if str(n).startswith(BASELINE_NOTE_PREFIX)), '')


def _judge(arm, rig, dcs_logs, run, off, runs_root):
    x = arm_exit(arm, rig, dcs_logs)
    lev = lever_at_exit(arm, off)
    root = runs_root or (runs_root_of(run) if run else None)
    un = x['unresolved']
    notes = [f'exit: dcs.log {"closed" if x["closed"] else "NOT closed (last: " + x["last"] + ")" if x["has_log"] else "missing"}; rig close '
             f'{x["how"] or "not noted"}' + (f' {x["exit_s"]:.0f} s after {x["exit_basis"]}' if x['exit_s'] is not None else '')
             + f'; lever at exit: {lev[0]} ({lev[1]})'
             + (f'; crash / dump / WER window {x["start"]:%H:%M:%S}..{x["t1"]:%H:%M:%S} (ends at {x["t1_basis"]})' if x.get('start') and x.get('t1') else '')]
    un_note = ('exit NOT RESOLVED (no evidence, but its absence is not shown): ' + '; '.join(un) + ' (exitrule rev1: a clean or report-only '
               'exit needs the rig\'s "closed normally" note, a readable WER log and the start time)') if un else ''
    if x['evidence']:
        return dict(verdict='kill', kill=x['evidence'], unresolved=un, notes=notes + ['exit evidence: ' + '; '.join(x['evidence'])], x=x, lever=lev, base=None)
    if not x['has_log']:            # rev3: was 'nolog' (silently passed by readers without a 'nolog' branch)
        un = un + ['no dcs.log in the arm folder (missing or empty): the exit cannot be read']
        return dict(verdict='unresolved', kill=[], unresolved=un, notes=notes + ['exit NOT RESOLVED: ' + '; '.join(un)], x=x, lever=lev, base=None)
    if x['closed']:
        return dict(verdict='unresolved' if un else 'clean', kill=[], unresolved=un, notes=notes + ([un_note] if un else []), x=x, lever=lev, base=None)
    b = baseline(arm, root, x['mission'], x['regime'], x['start'], off)
    n_ctl = len(b['closed']) + len(b['open'])
    btxt = (f'baseline on this mission ({x["mission"] or "?"}, {x["regime"]}): {len(b["open"])} of {n_ctl} control arms also open'
            + (f'; {len(b["evidence"])} with exit evidence of their own not counted' if b['evidence'] else '')
            + (f'; {len(b["engaged"])} with a lever engaged at exit not counted' if b['engaged'] else '')
            + (f'; {len(b["unknown"])} with the lever state unknown or no normal close note not counted' if b['unknown'] else '')
            + (f' (open: {", ".join(b["open"][:4])})' if b['open'] else '') + ('' if root else ' (no runs root: the run folder is not named <yyyyMMdd-HHmm>)'))
    engaged = lev[0] in ('engaged', 'no writes')
    if engaged and n_ctl >= CTL_MIN and not b['open']:
        why = (f'dcs.log not closed with the lever engaged at exit while all {n_ctl} same-mission / same-regime control arms closed it '
               f'({", ".join(b["closed"][:4])}; {btxt})')
        if un:                      # rev3 (review 2 item 5): the exit is not proven: never a KILL without evidence
            return dict(verdict='unresolved', kill=[], unresolved=un, notes=notes + [un_note, why + ': a KILL by the baseline rule, but the exit is not '
                                                                                      'proven (above): unresolved (exitrule rev3)'], x=x, lever=lev, base=b)
        return dict(verdict='kill', kill=[why], unresolved=un, notes=notes + [why + ' -> KILL (exit1 rule)'], x=x, lever=lev, base=b)
    why = ('the lever was off at exit' if not engaged else f'only {n_ctl} control arm(s) (needs {CTL_MIN})' if n_ctl < CTL_MIN
           else 'same-mission control arms are open too')
    return dict(verdict='unresolved' if un else 'report', kill=[], unresolved=un,
                notes=notes + ([un_note] if un else []) + [f'dcs.log not closed ({btxt}): reported, no verdict change ({why}; exit1 rule 2026-12-09)'],
                x=x, lever=lev, base=b)
