"""Tests for tools/check_levers_doc.py. Run: py -3 -I tools/test_check_levers_doc.py"""

import contextlib
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location('check_levers_doc', os.path.join(HERE, 'check_levers_doc.py'))
cld = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cld)


class DocumentedTest(unittest.TestCase):
    def test_section_keys_in_one_cell(self):
        pairs, words = cld.documented('| x | [Model] ShadowRecorder, ShadowRecorderScope; [Suite] BenchShadow | 1 |')
        self.assertIn(('model', 'shadowrecorder'), pairs)
        self.assertIn(('model', 'shadowrecorderscope'), pairs)
        self.assertIn(('suite', 'benchshadow'), pairs)
        self.assertNotIn(('model', 'benchshadow'), pairs)
        self.assertIn('benchshadow', words)

    def test_section_does_not_leak_across_cells(self):
        pairs, _ = cld.documented('| [Model] GBufferRecorder | Records the G-buffer |')
        self.assertNotIn(('model', 'records'), pairs)

    def test_dotted_form(self):
        pairs, _ = cld.documented('See Water.SkipHiddenWater for details.')
        self.assertIn(('water', 'skiphiddenwater'), pairs)


class MissingTest(unittest.TestCase):
    def _run(self, keys, doc):
        saved = cld.all_keys
        cld.all_keys = lambda root: keys
        try:
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, 'LEVERS.md')
                with open(path, 'w', encoding='utf-8') as f:
                    f.write(doc)
                return cld.missing_keys(d, path)
        finally:
            cld.all_keys = saved

    def test_qualified_key_needs_its_section(self):
        keys = {('DcsQvCull', 'Model', 'PassFlush', True)}
        self.assertEqual(self._run(keys, '| [Suite] PassFlush |'), [('DcsQvCull', 'Model', 'PassFlush', True)])
        self.assertEqual(self._run(keys, '| [Model] PassFlush |'), [])

    def test_name_only_key(self):
        keys = {('Ofxr', 'ofxr', 'busy_wait_us', False)}
        self.assertEqual(len(self._run(keys, 'nothing here')), 1)
        self.assertEqual(self._run(keys, '| busy_wait_us |'), [])

    def test_ignore_list(self):
        keys = {('Cheeky', 'Cheeky', 'SchemaVersion', True), ('AudioTest', 'AudioTest', 'Seed', True)}
        self.assertEqual(self._run(keys, ''), [])
        for reason in cld.IGNORED.values():
            self.assertTrue(reason.strip(), 'every ignored key needs a reason')

    def test_duplicates_collapse(self):
        keys = {('DcsQvCull', 'Model', 'X', True), ('App', 'Model', 'X', True)}
        self.assertEqual(len(self._run(keys, '')), 1)


class LinkTest(unittest.TestCase):
    MEAS = '# Ledger\n\n## Shipped GO\n\n| <a id="split-filter"></a>Split filter | x |\n'

    def test_row_and_heading_anchors_resolve(self):
        doc = '[a](MEASUREMENTS.md#split-filter) [b](MEASUREMENTS.md#shipped-go)'
        self.assertEqual(cld.broken_links(doc, self.MEAS), [])

    def test_unknown_anchor_is_reported_once(self):
        doc = '[a](MEASUREMENTS.md#gone) [b](MEASUREMENTS.md#gone) [c](MEASUREMENTS.md#split-filter)'
        self.assertEqual(cld.broken_links(doc, self.MEAS), ['gone'])

    def test_heading_anchor(self):
        self.assertEqual(cld.heading_anchor(' Not resolved / parked / invalid'), 'not-resolved--parked--invalid')
        self.assertEqual(cld.heading_anchor(' NO-GO (strong evidence)'), 'no-go-strong-evidence')


# ---- E1-E15: synthetic docs and a fake git, no dependency on the real repository ------------------------------------

class FakeGit:
    """Stands in for check_levers_doc.Git: commits / ancestors of HEAD, branches with their "+" counts."""

    def __init__(self, head='r12/integ', commits=(), ancestors=(), branches=None, plus=None):
        self.head = head
        self.commits = set(commits)
        self.ancestors = set(ancestors)
        self.plus = dict(plus or {})
        self.all = dict(branches or {})
        for b in self.plus:
            self.all.setdefault(b, 'f' * 40)
        self.all.setdefault('r12/integ', 'e' * 40)

    def run(self, *args):
        return 1, ''

    def head_branch(self):
        return self.head

    def resolve(self, rev):
        return rev if rev in self.commits or rev in self.all else None

    def is_ancestor(self, a, b):
        return a in self.ancestors

    def branches(self):
        return dict(self.all)

    def unmerged(self, integ):
        return [b for b, n in self.plus.items() if n is not None]

    def cherry_plus(self, integ, branch):
        return self.plus.get(branch, 0)


def table(heading, header, rows, level='##'):
    out = ['%s %s' % (level, heading), '', '| ' + ' | '.join(header) + ' |', '|' + '---|' * len(header)]
    out += ['| ' + ' | '.join(r) + ' |' for r in rows]
    return '\n'.join(out) + '\n\n'


MEAS_HEAD = ['Lever', 'ini key', 'Verdict', 'Date', 'DCS', 'Effect (CI)', 'Scene / aircraft', 'Evidence']
NR_HEAD = ['Lever', 'ini key', 'State', 'Date', 'DCS', 'Numbers so far', 'Evidence']
WEAK_HEAD = ['#', 'Lever / idea', 'ini key', 'Closed', 'DCS', 'Closed on', 'Best number', 'Evidence missing', 'Evidence']
QUEUE_HEAD = ['Q#', 'item', 'why open', 'run/reader', 'build/package', 'needs', 'estimate', 'blocks release', 'added',
              'state']
LEVERS_HEAD = ['Lever (UI name)', 'Keys', 'Default', 'What it does', 'Finds DCS', '2.9.33', 'Verdict', 'Status']
NOTATION = ('Notation: RT = render thread. DCS version by date: until 10-27 = 2.9.30; 10-28 to 12-01 = 2.9.31; '
            '12-02 to 12-09 = 2.9.32; from 12-09 evening = 2.9.33. "~" = inferred.\n\n')


def row(anchor, *cells):
    return ['<a id="%s"></a>%s' % (anchor, cells[0])] + list(cells[1:])


def queue(*entries):
    """entries: (qn, item, state)."""
    return table('Retest queue', QUEUE_HEAD,
                 [['<a id="%s"></a>%s' % (q.lower(), q), item, 'why', 'reader', 'r12', 'PC free', '5 min', 'no',
                   '12-11', state] for q, item, state in entries])


class Fixture:
    """A temporary root with docs/ files (and optional other files); builds a Context on it."""

    def __init__(self, test, docs=None, files=None, git=None, integ='r12/integ', keys=None, runs_dir=None):
        self._tmp = tempfile.TemporaryDirectory()
        test.addCleanup(self._tmp.cleanup)
        self.root = self._tmp.name
        os.makedirs(os.path.join(self.root, 'docs'))
        for name, text in (docs or {}).items():
            self.write(os.path.join('docs', name), text)
        for rel, text in (files or {}).items():
            self.write(rel, text)
        self.ctx = cld.Context(self.root, git=git or FakeGit(), integ=integ, keys=keys if keys is not None else set(),
                               runs_dir=runs_dir)

    def write(self, rel, text):
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)

    def run(self, fn):
        res = cld.Result()
        fn(self.ctx, res)
        self.ctx.results[fn.__name__.replace('check_', '').upper()] = res
        return res


GOOD_STATE = 'State: integration branch `r12/integ` (abc1234), 2026-12-11.\n\n'


class TablesTest(unittest.TestCase):
    def test_rows_columns_and_anchor(self):
        text = table('Shipped GO', MEAS_HEAD, [row('a-b', 'A b', '`K`', 'GO', '12-06', '2.9.32', 'RT -1', '-', 'e')])
        (t,) = cld.tables(text)
        self.assertEqual(t.heading, 'Shipped GO')
        r = t.rows[0]
        self.assertEqual(r.anchor, 'a-b')
        self.assertEqual(r.col('verdict'), 'GO')
        self.assertEqual(r.col('effect'), 'RT -1')
        self.assertEqual(r.name(), 'A b')

    def test_labels_skip_history(self):
        self.assertEqual(cld.labels('PASS non-inferior (was NOT RESOLVED 12-07)'), ['PASS'])
        self.assertEqual(cld.labels('NO-GO; GO-TO-BUILD ceiling'), ['NO-GO', 'GO'])
        self.assertEqual(cld.first_label('GO + PILOT CHECK'), 'GO')

    def test_interval_label(self):
        self.assertEqual(cld.interval_label(-0.5, -0.1), 'GO')
        self.assertEqual(cld.interval_label(-0.108, 0.095), 'PASS')
        self.assertEqual(cld.interval_label(0.29, 0.59), 'KILL')
        self.assertEqual(cld.interval_label(-0.046, 0.198), 'NOT RESOLVED')
        self.assertEqual(cld.fi_intervals('FI ON−OFF +0.076 ms, one-sided 95 % [−0.046, +0.198]'), [(-0.046, 0.198)])


class E1Test(unittest.TestCase):
    def _docs(self, levers=GOOD_STATE, meas=GOOD_STATE, parked=GOOD_STATE, robust=GOOD_STATE):
        return {'LEVERS.md': levers, 'MEASUREMENTS.md': meas, 'PARKED.md': parked, 'ROBUSTNESS.md': robust}

    def test_good_headers_pass(self):
        f = Fixture(self, self._docs(), git=FakeGit(commits={'abc1234'}, ancestors={'abc1234'}))
        res = f.run(cld.check_e1)
        self.assertEqual(res.fails, [])

    def test_wrong_branch_first_fails(self):
        robust = 'State: `robust/s7-dev` (S7 on top of `r12/integ` abc1234), DCS 2.9.33. More text.\n'
        f = Fixture(self, self._docs(robust=robust), git=FakeGit(commits={'abc1234'}, ancestors={'abc1234'}))
        res = f.run(cld.check_e1)
        self.assertEqual(len(res.fails), 1)
        self.assertIn('robust/s7-dev', res.fails[0])

    def test_no_branch_and_old_branch_fail(self):
        f = Fixture(self, self._docs(parked='State: 2026-12-10.\n', levers='State: `r12/integ`, also `r11/integ`.\n'),
                    git=FakeGit(commits={'abc1234'}, ancestors={'abc1234'}))
        res = f.run(cld.check_e1)
        self.assertTrue(any('PARKED' in x and 'names no branch' in x for x in res.fails))
        self.assertTrue(any('LEVERS' in x and 'r11/integ' in x for x in res.fails))

    def test_hash_must_be_an_ancestor(self):
        f = Fixture(self, self._docs(), git=FakeGit(commits={'abc1234'}, ancestors=()))
        res = f.run(cld.check_e1)
        self.assertEqual(len(res.fails), 4)
        self.assertIn('not an ancestor', res.fails[0])
        f = Fixture(self, self._docs(), git=FakeGit(commits=()))
        self.assertIn('not a commit', f.run(cld.check_e1).fails[0])

    def test_missing_state_line_fails(self):
        f = Fixture(self, self._docs(robust='# Robustness\n\nNo header.\n'),
                    git=FakeGit(commits={'abc1234'}, ancestors={'abc1234'}))
        self.assertEqual(f.run(cld.check_e1).fails, ['ROBUSTNESS.md has no "State:" line'])

    def test_old_date_warns(self):
        meas = GOOD_STATE + table('Shipped GO', MEAS_HEAD, [row('x', 'X', '-', 'GO', '12-12', '2.9.33', 'RT -1', '-', 'e')])
        f = Fixture(self, self._docs(meas=meas), git=FakeGit(commits={'abc1234'}, ancestors={'abc1234'}))
        res = f.run(cld.check_e1)
        self.assertEqual(res.fails, [])
        self.assertEqual(len(res.warns), 4)

    def test_skipped_without_integ(self):
        f = Fixture(self, self._docs(), integ=None)
        res = f.run(cld.check_e1)
        self.assertEqual(res.fails, [])
        self.assertTrue(res.notes and 'skipped' in res.notes[0])

    def test_integ_branch_choice(self):
        self.assertEqual(cld.integ_branch(FakeGit(head='r12/integ'), None), 'r12/integ')
        self.assertIsNone(cld.integ_branch(FakeGit(head='foveated-fg'), None))
        self.assertIsNone(cld.integ_branch(FakeGit(head=None), None))
        self.assertEqual(cld.integ_branch(FakeGit(head=None), 'r13/integ'), 'r13/integ')


class E2Test(unittest.TestCase):
    def _meas(self, rows, q=(), weak=()):
        text = '# Ledger\n\n' + queue(*q)
        text += table('Not resolved / parked / invalid', NR_HEAD, rows)
        if weak:
            text += table('NO-GO weak (reopen candidates)', WEAK_HEAD, weak)
        return text

    def _run(self, meas):
        f = Fixture(self, {'MEASUREMENTS.md': meas})
        return f.run(cld.check_e2)

    def test_open_row_not_queued_fails(self):
        res = self._run(self._meas([row('split', 'Split', '-', 'NOT RESOLVED', '12-11', '2.9.33', '-', 'e')]))
        self.assertEqual(len(res.fails), 1)
        self.assertIn('Split', res.fails[0])

    def test_queue_names_the_row(self):
        res = self._run(self._meas([row('split', 'Split', '-', 'INVALID', '12-11', '2.9.33', '-', 'e')],
                                   q=[('Q1', '[Split](#split)', 'queued')]))
        self.assertEqual(res.fails, [])

    def test_row_links_its_queue_entry(self):
        res = self._run(self._meas([row('split', 'Split', '-', 'NO DATA; queue [Q1](#q1)', '12-11', '2.9.33', '-', 'e')],
                                   q=[('Q1', 'something else', 'queued')]))
        self.assertEqual(res.fails, [])

    def test_done_entry_no_longer_covers(self):
        res = self._run(self._meas([row('split', 'Split', '-', 'pending', '12-11', '2.9.33', '-', 'e')],
                                   q=[('Q1', '[Split](#split)', 'done 12-11')]))
        self.assertEqual(len(res.fails), 1)

    def test_no_retest_note(self):
        res = self._run(self._meas([row('s', 'S', '-', 'OPEN; no retest: superseded by X', '12-11', '2.9.33', '-', 'e')]))
        self.assertEqual(res.fails, [])

    def test_history_and_closed_rows_do_not_count(self):
        res = self._run(self._meas([row('p', 'P', '-', 'PASS (was NOT RESOLVED 12-07)', '12-09', '2.9.32', '-', 'e'),
                                    row('k', 'K', '-', 'KILL', '12-09', '2.9.32', '-', 'e')]))
        self.assertEqual(res.fails, [])

    def test_every_open_word(self):
        for word in ('NOT RESOLVED', 'INVALID', 'NO DATA', 'OPEN', 'PILOT CHECK', 'INCOMPLETE', 'never flown', 'pending'):
            res = self._run(self._meas([row('x', 'X', '-', word, '12-11', '2.9.33', '-', 'e')]))
            self.assertEqual(len(res.fails), 1, word)

    def test_weak_rows_need_an_entry(self):
        weak = [['<a id="w-3-trec"></a>W-3', 'Terrain recorder', '-', '12-05', '2.9.32', 'model', '-', 'FG read', 'e']]
        res = self._run(self._meas([], weak=weak))
        self.assertEqual(len(res.fails), 1)
        self.assertIn('weak', res.fails[0])
        res = self._run(self._meas([], weak=weak, q=[('Q2', '[W-3](#w-3-trec)', 'queued')]))
        self.assertEqual(res.fails, [])

    def test_queue_anchor_must_exist(self):
        res = self._run(self._meas([], q=[('Q1', '[Gone](#gone)', 'queued')]))
        self.assertEqual(len(res.fails), 1)
        self.assertIn('#gone', res.fails[0])

    def test_missing_queue_fails(self):
        meas = table('Not resolved', NR_HEAD, [row('s', 'S', '-', 'PASS', '12-11', '2.9.33', '-', 'e')])
        res = self._run(meas)
        self.assertEqual(res.fails, ['MEASUREMENTS.md has no "## Retest queue" table'])

    @staticmethod
    def _parts(release, backlog, after=''):
        """A queue in two parts; entries: (label, anchor, item, blocks, state)."""
        def part(name, entries):
            return table(name, QUEUE_HEAD, [['<a id="%s"></a>%s' % (a, q), item, 'why', 'reader', 'r12', 'PC free', '5 min',
                                             blocks, '12-11', state] for q, a, item, blocks, state in entries], '###')
        return '# Ledger\n\n## Retest queue\n\nIntro.\n\n' + part('Release', release) + part('Backlog', backlog) + after

    def test_two_parts_cover(self):
        rows = table('Not resolved', NR_HEAD, [row('split', 'Split', '-', 'NO DATA', '12-11', '2.9.33', '-', 'e'),
                                               row('trim', 'Trim', '-', 'INVALID', '12-11', '2.9.33', '-', 'e')])
        meas = self._parts([('Q1', 'q1', '[Split](#split)', 'yes', 'queued')],
                           [('Q2', 'q2', '[Trim](#trim)', 'no', 'queued')], rows)
        res = self._run(meas)
        self.assertEqual((res.fails, res.warns), ([], []))
        # The queue's own State cells are never read as open rows, in either part.
        meas = self._parts([('Q1', 'q1', 'x', 'yes', 'NO DATA')], [('Q2', 'q2', 'y', 'no', 'INVALID')])
        self.assertEqual(self._run(meas).fails, [])

    def test_backlog_row_still_covers_and_a_later_section_does_not(self):
        rows = table('Not resolved', NR_HEAD, [row('trim', 'Trim', '-', 'INVALID', '12-11', '2.9.33', '-', 'e')])
        meas = self._parts([], [('Q2', 'q2', 'none', 'no', 'queued')], rows)
        self.assertEqual(len(self._run(meas).fails), 1)

    def test_branch_entry_warns(self):
        rows = table('Not resolved', NR_HEAD, [row('trim', 'Trim', '-', 'INVALID; queue [Q?](#q-new-perf-x)', '12-11',
                                                   '2.9.33', '-', 'e')])
        meas = self._parts([], [('Q?', 'q-new-perf-x', 'trim', 'no', 'queued')], rows)
        res = self._run(meas)
        self.assertEqual(res.fails, [])
        self.assertEqual(len(res.warns), 1)
        self.assertIn('q-new-perf-x', res.warns[0])

    def test_queue_id_failures_and_part_warnings(self):
        meas = self._parts([('Q1', 'q1', 'a', 'yes', 'queued'), ('Q2', 'q2', 'b', 'no', 'queued')],
                           [('Q1', 'q1x', 'c', 'no', 'queued'), ('Q2', 'q2', 'd', 'no', 'queued'),
                            ('Q?', 'q7', 'e', 'no', 'queued'), ('Q3', 'q3', 'f', 'yes', 'queued')])
        res = self._run(meas)
        self.assertEqual(len(res.fails), 3, res.fails)
        self.assertTrue(any('anchor q1x' in f for f in res.fails))
        self.assertTrue(any('Q2: number already used' in f for f in res.fails))
        self.assertTrue(any('q-new-<branch>' in f for f in res.fails))
        self.assertEqual(len(res.warns), 2, res.warns)
        self.assertTrue(any('Q2: in Release' in w for w in res.warns))
        self.assertTrue(any('Q3: blocks the release' in w for w in res.warns))

    def test_queue_row_with_a_wrong_number_of_cells_fails(self):
        good = self._parts([('Q1', 'q1', 'a', 'yes', 'queued')], [('Q2', 'q2', 'b', 'no', 'queued')])
        for bad, count in ((good.replace('| yes |', '|'), 9), (good.replace('| yes |', '| yes | no |'), 11)):
            self.assertNotEqual(bad, good)
            res = self._run(bad)
            self.assertEqual(len(res.fails), 1, res.fails)
            self.assertIn('Q1: %d cells, its table has 10' % count, res.fails[0])


class E4E5Test(unittest.TestCase):
    def _run(self, fn, *rows, head=MEAS_HEAD, heading='Shipped GO'):
        f = Fixture(self, {'MEASUREMENTS.md': table(heading, head, list(rows))})
        return f.run(fn)

    def test_label_disagrees_with_interval(self):
        res = self._run(cld.check_e4, row('cum', 'cum_heavy', 'set', 'NOT RESOLVED: "exact, not slower"', '12-10', '2.9.33',
                                          'FI −0.006 [−0.108, +0.095]; RT +0.002', 'e'),
                        head=NR_HEAD, heading='Not resolved')
        self.assertEqual(len(res.fails), 1)
        self.assertIn('PASS', res.fails[0])

    def test_labels_that_agree(self):
        res = self._run(cld.check_e4,
                        row('a', 'A', '-', 'GO', '12-09', '2.9.32', 'FI −0.498 [−0.633, −0.363], 12/12', '-', 'e'),
                        row('b', 'B', '-', 'PASS non-inferior (was NOT RESOLVED)', '12-09', '2.9.32',
                            'FI −0.082 [−0.206, +0.042]', '-', 'e'),
                        row('c', 'C', '-', 'NO-GO at FG off', '12-09', '2.9.32', 'FI +0.439 [+0.290, +0.589]', '-', 'e'),
                        row('d', 'D', '-', 'INVALID', '12-09', '2.9.32', 'FI −0.5 [−0.9, −0.1]', '-', 'e'))
        self.assertEqual(res.fails, [])

    def test_interval_in_the_label_cell_first(self):
        res = self._run(cld.check_e4, row('s', 'Split', '-', 'NOT RESOLVED: FI ON−OFF +0.076 ms, one-sided 95 % '
                                          '[−0.046, +0.198]', '12-11', '2.9.33', 'own cost; FI −1 [−2, −1.5]', 'e'),
                        head=NR_HEAD, heading='Not resolved')
        self.assertEqual(res.fails, [])

    def test_too_few_pairs_may_stay_not_resolved(self):
        res = self._run(cld.check_e4, row('v', 'vbgate', '-', 'NOT RESOLVED: vg_cpu 5 judged pairs < 6', '12-11', '2.9.33',
                                          'vg_cpu FI −0.440 ms, one-sided 95 % [−0.685, −0.195]', 'e'),
                        head=NR_HEAD, heading='Not resolved')
        self.assertEqual(res.fails, [])

    def test_fg_on_gain_fails(self):
        res = self._run(cld.check_e5,
                        row('t', 'Trees', '`K`', 'GO', '12-09', '2.9.32', 'FI −0.089 [−0.142, −0.037]', 'pilot FG regime', 'e'),
                        row('c', 'cum_ramp', '-', 'GO (headroom under the FG cap)', '12-10', '2.9.33',
                            'RT −0.43; FI −0.028 (capped, 3X 100 %)', 'ramp', 'e'))
        self.assertEqual(len(res.fails), 2)

    def test_fg_off_and_report_pass(self):
        res = self._run(cld.check_e5,
                        row('a', 'A', '-', 'GO', '12-09', '2.9.32', 'FI −0.35 [−0.48, −0.21]', 'heavy, FG off', 'e'),
                        row('b', 'B', '-', 'REPORT: headroom', '12-10', '2.9.33', 'FI −0.028 (capped)', 'pilot FG', 'e'),
                        row('c', 'C', '-', 'GO', '10-07', '-', 'composition −15 %; 3X −3 %', 'bench', 'e'))
        self.assertEqual(res.fails, [])


class E3E6E7Test(unittest.TestCase):
    def _run(self, fn, text):
        return Fixture(self, {'MEASUREMENTS.md': text}).run(fn)

    def test_e3_gain_and_ci(self):
        text = table('Shipped GO', MEAS_HEAD, [
            row('a', 'A', '-', 'GO', '12-03', '2.9.32', 'frame −0.4..−1.1', '-', 'e'),
            row('b', 'B', '-', 'GO', '12-09', '2.9.32', 'headline only', '-', 'e'),
            row('c', 'C', '-', 'KEEP 0.75', '12-10', '2.9.33', 'DLSSPass +0.148 ms GPU vs 0.2', '-', 'e'),
            row('d', 'D', '-', 'GO', '12-09', '2.9.32', 'FI −0.5 [−0.6, −0.4]', '-', 'e'),
            row('e', 'E', '-', 'shipped', 'Oct', '2.9.30', '-', '-', 'e')])
        res = self._run(cld.check_e3, text)
        self.assertEqual(len(res.warns), 2)
        self.assertIn('B', res.warns[0])
        self.assertIn('no CI', res.warns[1])

    def test_e6_strong_nogo(self):
        head = ['Lever / idea', 'ini key', 'Verdict', 'Date', 'DCS', 'Effect / evidence', 'Scene', 'Evidence']
        text = table('NO-GO (strong evidence)', head, [
            row('a', 'A', '-', 'NO-GO', '12-10', '2.9.33', 'it is work, not wait', '-', '`reopen/PLAN.md` §1'),
            row('b', 'B', '-', 'NO-GO', '12-10', '2.9.33', 'below gate', '-', '`x/readout.md`'),
            row('c', 'C', '-', 'KILL', '12-10', '2.9.33', '+42.1 µs [+27.7, +56.4]', '-', '`x/readout.md`')])
        res = self._run(cld.check_e6, text)
        self.assertEqual(len(res.warns), 3)

    def test_e7_formats(self):
        text = NOTATION + table('Shipped GO', MEAS_HEAD, [
            row('a', 'A', '-', 'GO', 'Oct', '2.9.30', '1 ms', '-', 'e'),
            row('b', 'B', '-', 'GO', '12-09 / 12-10', '2.9.32 / 2.9.33', '1 ms', '-', 'e'),
            row('c', 'C', '-', 'GO', '12-06', '—', '1 ms', '-', 'e'),
            row('d', 'D', '-', 'GO', '12-06', '~2.9.32', '1 ms', '-', 'e'),
            row('e', 'E', '-', 'GO', '12-06', 'n.s.', '1 ms', '-', 'e')])
        res = self._run(cld.check_e7, text)
        self.assertEqual(len(res.warns), 2, res.warns)

    def test_e7_version_against_the_map(self):
        text = NOTATION + table('Shipped GO', MEAS_HEAD, [
            row('a', 'A', '-', 'GO', '12-06', '2.9.31', '1 ms', '-', 'e'),
            row('b', 'B', '-', 'GO', '12-09', '2.9.33', '1 ms', '-', 'e'),
            row('c', 'C', '-', 'GO', '10-01', '2.9.30', '1 ms', '-', 'e')])
        res = self._run(cld.check_e7, text)
        self.assertEqual(len(res.warns), 1, res.warns)
        self.assertIn('2.9.32', res.warns[0])

    def test_e7_map_gap(self):
        gap = 'DCS version by date: until 10-27 = 2.9.30; 10-28 to mid-November = 2.9.31; 12-02 to 12-09 = 2.9.32. x\n'
        _, problems = cld.date_map(gap)
        self.assertTrue(any('fuzzy' in p for p in problems))
        self.assertTrue(any('gap' in p or 'no exact end' in p for p in problems))
        _, problems = cld.date_map(NOTATION)
        self.assertEqual(problems, [])


class E8Test(unittest.TestCase):
    def test_agreement(self):
        meas = table('Shipped GO', MEAS_HEAD, [row('vb', 'VB pin', '-', 'GO', '12-09', '2.9.32', 'FI −0.5', '-', 'e'),
                                               row('w', 'Water', '-', 'NO-GO', '12-11', '2.9.33', '1', '-', 'e')])
        levers = table('Core', LEVERS_HEAD, [
            ['VB pin', '[D3D] X', '0', 'x', 'd3d11', 'yes', '[GO 2026-12-09 (2.9.32): FI -0.5](MEASUREMENTS.md#vb)', 'x'],
            ['Water', '[W] M', '0', 'x', 'manifest', 'yes', '[NO-GO 2026-12-10 (2.9.33): not exact](MEASUREMENTS.md#w)', 'x'],
            ['Peer', '[S] P', '0', 'x', 'manifest', 'yes', '[peer: no gain (2.9.30)](MEASUREMENTS.md#vb)', 'x'],
            ['Q', '[S] Q', '0', 'x', 'manifest', 'yes', '-', 'x'],
            ['R', '[S] R', '0', 'x', 'manifest', 'yes', '[PASS non-inferior 2026-12-09 (2.9.32): x](MEASUREMENTS.md#vb)',
             'x']])
        res = Fixture(self, {'MEASUREMENTS.md': meas, 'LEVERS.md': levers}).run(cld.check_e8)
        self.assertEqual(len(res.warns), 3, res.warns)
        self.assertIn('date 12-10', res.warns[0])
        self.assertIn('not "WORD', res.warns[1])
        self.assertIn('PASS not in the verdict', res.warns[2])


class E9Test(unittest.TestCase):
    def _run(self, *rows):
        return Fixture(self, {'LEVERS.md': table('Core', LEVERS_HEAD, list(rows))}).run(cld.check_e9)

    def test_status_vs_verdict(self):
        res = self._run(
            ['A', '[S] A', 'app 1', 'x', 'y', 'yes', '[NO-GO 2026-12-05 (2.9.32): collect](MEASUREMENTS.md#a)', 'shipped'],
            ['B', '[S] B', 'app 1', 'x', 'y', 'yes', '[NO-GO 2026-12-05 (2.9.32)](MEASUREMENTS.md#a)',
             'shipped (kept: +2 % fps on 2.9.30)'],
            ['C', '[S] C', '0', 'x', 'y', 'yes', '[KILL 2026-12-10 (2.9.33)](MEASUREMENTS.md#a)', 'shipped (option, off)'],
            ['D', '[S] D', '0', 'x', 'y', 'yes', '[KILL 2026-12-10 (2.9.33)](MEASUREMENTS.md#a)',
             'shipped (option, off; kept for comparison)'],
            ['E', '[S] E', '0', 'x', 'y', 'yes', '[GO 2026-12-09 (2.9.32)](MEASUREMENTS.md#a)', 'dev-only'],
            ['F', '[S] F', '0', 'x', 'y', 'yes', '[GO 2026-12-09 (2.9.32)](MEASUREMENTS.md#a)',
             'dev-only: needs an across-start design'],
            ['G', '[S] G', '0', 'x', 'y', 'yes', '[NO-GO 2026-12-09 (2.9.32)](MEASUREMENTS.md#a)', 'dev-only'])
        self.assertEqual([f.split(' ')[2] for f in res.fails], ['A:', 'C:', 'E:'])


class E10Test(unittest.TestCase):
    PARKED = ('State: `r12/integ`.\n\n' + table('Branches with unmerged work', ['Branch', 'Head', 'Unique', 'What'], [
        ['`perf/a`', 'x', '1', 'a'], ['`perf/b`, `perf/c`', 'x', '1', 'b'], ['`perf/gone`', 'x', '1', 'g']])
        + 'Also `perf/listed-elsewhere`.\n')

    def test_census(self):
        # Warnings only: a new branch, a merged row, a deleted branch; a branch of the superseded table is not new.
        git = FakeGit(plus={'perf/a': 2, 'perf/b': 1, 'perf/c': 0, 'perf/new': 3, 'perf/old': 1, 'r12/integ': 0})
        parked = self.PARKED + table('Superseded branches', ['Branch', 'Head', 'Why'], [['`perf/old`', 'x', 'y']], '###')
        res = Fixture(self, {'PARKED.md': parked}, git=git).run(cld.check_e10)
        self.assertEqual(res.fails, [])
        self.assertTrue(any('perf/new' in w and '--write-branches' in w for w in res.warns), res.warns)
        self.assertTrue(any('perf/c' in w and 'no commit' in w for w in res.warns))
        self.assertTrue(any('perf/gone' in w and 'not a local branch' in w for w in res.warns))
        self.assertFalse(any('perf/old' in w for w in res.warns))

    def test_todo_and_head_warnings(self):
        parked = 'State: `r12/integ`.\n\n' + table('Branches with unmerged work', ['Branch', 'Head', 'Unique', 'What'], [
            ['`perf/a`', 'ffffffff', '1', 'TODO: describe'], ['`perf/b`', '12345678', '1', 'b']])
        git = FakeGit(plus={'perf/a': 1, 'perf/b': 1})
        res = Fixture(self, {'PARKED.md': parked}, git=git).run(cld.check_e10)
        self.assertEqual(res.fails, [])
        self.assertEqual(len(res.warns), 2, res.warns)
        self.assertTrue(any('perf/a' in w and 'TODO' in w for w in res.warns))
        self.assertTrue(any('perf/b' in w and 'head 12345678' in w for w in res.warns))

    def test_write_branches(self):
        head = ['Branch', 'Head', 'Unique', 'What', 'Last verdict', 'Recommendation']
        parked = ('# Parked\n\nState: `r12/integ`.\n\n'
                  + table('Branches with unmerged work', head, [
                      ['`perf/a`', 'old1', '1 (WIP)', 'a work', 'v', 'Keep'],
                      ['`arch/x`, `arch/y`, `arch/z`', 'o, o, o', '1 each', 'archives', '-', 'Keep'],
                      ['`perf/merged`', 'old2', '2', 'merged now', '-', 'Merge']])
                  + table('Superseded branches', ['Branch', 'Head', 'Why'], [['`perf/sup`', 'x', 'y']], '###')
                  + '## Planned\n\ntext\n')
        git = FakeGit(plus={'perf/a': 3, 'arch/x': 1, 'arch/y': 1, 'arch/z': 0, 'perf/merged': 0, 'perf/sup': 2,
                            'fix/new': 2},
                      branches={'perf/a': 'a' * 40, 'arch/x': 'b' * 40, 'arch/y': 'c' * 40, 'fix/new': 'd' * 40})
        f = Fixture(self, {'PARKED.md': parked}, git=git)
        text, notes = cld.write_branches(f.ctx)
        rows = {r.cells[0]: r.cells for t in cld.tables_under(text, cld.UNMERGED_HEADING) for r in t.rows}
        self.assertEqual(list(rows), ['`perf/a`', '`arch/x`, `arch/y`', '`fix/new`'])
        self.assertEqual(rows['`perf/a`'], ['`perf/a`', 'aaaaaaaa', '3 (WIP)', 'a work', 'v', 'Keep'])
        self.assertEqual(rows['`arch/x`, `arch/y`'][1:3], ['bbbbbbbb, cccccccc', '1 each'])
        self.assertEqual(rows['`fix/new`'], ['`fix/new`', 'dddddddd', '2', cld.TODO_DESC, '-', '-'])
        self.assertTrue(any('arch/z' in n for n in notes) and any('perf/merged' in n for n in notes), notes)
        self.assertTrue(any('fix/new' in n for n in notes))
        self.assertIn('`perf/sup`', text)
        self.assertTrue(text.endswith('## Planned\n\ntext\n'))
        # Written again from its own output: nothing changes; E10 then warns only for the TODO row.
        f2 = Fixture(self, {'PARKED.md': text}, git=git)
        self.assertEqual(cld.write_branches(f2.ctx)[0], text)
        res = f2.run(cld.check_e10)
        self.assertEqual(res.fails, [])
        self.assertEqual(len(res.warns), 1, res.warns)
        self.assertIn('TODO', res.warns[0])

    def test_unique_cell(self):
        self.assertEqual(cld.unique_cell('1 (partly applied)', [2]), '2 (partly applied)')
        self.assertEqual(cld.unique_cell('1 each', [1, 3]), '1, 3')
        self.assertEqual(cld.unique_cell('', [4, 4]), '4 each')
        self.assertEqual(cld.unique_cell('25', [26]), '26')

    def test_name_match_is_exact(self):
        self.assertTrue(cld.named_in('see `perf/a` here', 'perf/a'))
        self.assertFalse(cld.named_in('see `perf/ab` here', 'perf/a'))
        self.assertFalse(cld.named_in('see `x/perf/a` here', 'perf/a'))

    def test_skipped_without_integ(self):
        res = Fixture(self, {'PARKED.md': self.PARKED}, integ=None).run(cld.check_e10)
        self.assertEqual((res.fails, res.warns), ([], []))

    def test_cherry_cache_key(self):
        # The real Git caches by both commit ids: a second call with the same ids does not run git cherry.
        g = cld.Git('.')
        calls = []
        g.resolve = lambda rev: 'id-' + rev
        g._cache = {'id-i:id-b': 4}
        g.run = lambda *a: calls.append(a) or (0, '')
        self.assertEqual(g.cherry_plus('i', 'b'), 4)
        self.assertEqual(calls, [])


class LayerKeysTest(unittest.TestCase):
    """The keys of the three patched layers come from their whole sources in native/."""

    FILES = {
        'native/ofxr/source/src/ini.cpp': 'x = read_ofxr_switch(dir,\n    L"new_switch");\n// old_switch is ignored\n',
        'native/ofxr/source/tests/ini_tests.cpp': 'read_ofxr_switch(dir, L"only_in_a_test");\n',
        'native/quadviews/source/openxr-api-layer/layer.cpp': 'if (name == "debug_keys") {\n',
        'native/quadviews/dcsvr_live.h': 'if (name == "dcsvr_own") {\n',
        'native/cheeky/source/uevr/settings_fields.inc': 'CHEEKY_SETTING("NrEnabled", nr_enabled)\n',
        'native/cheeky/source/src/addon.cpp': 'reshade::get_config_value(nullptr, config_section, "XOffset", x);\n'}

    def test_whole_files(self):
        root = Fixture(self, files=self.FILES).root
        self.assertEqual(cld.ofxr_keys(root), {('ofxr', 'new_switch')})
        self.assertEqual(cld.quadviews_keys(root), {('QuadViews', 'debug_keys'), ('QuadViews', 'dcsvr_own')})
        self.assertEqual(cld.cheeky_keys(root), {('Cheeky', 'NrEnabled'), ('Cheeky', 'XOffset')})
        self.assertEqual(cld.missing_layers(root), [])

    def test_a_missing_layer_fails(self):
        files = {name: text for name, text in self.FILES.items() if '/ofxr/source/src/' not in name}
        f = Fixture(self, {'LEVERS.md': 'debug_keys dcsvr_own NrEnabled XOffset\n'}, files=dict(files, **{'scripts/written-keys.txt': ''}))
        res = cld.Result()
        cld.check_keys(f.ctx, res, os.path.join(f.root, 'docs', 'LEVERS.md'))
        self.assertEqual(len(res.fails), 1, res.fails)
        self.assertIn('native/ofxr/source', res.fails[0])


class E11Test(unittest.TestCase):
    LEVERS = table('Not in the integration branch', ['Lever', 'Keys', 'Branch', 'State'], [
        ['VRAM', '[Dev] VramCensus, TexturesGcNow', '`perf/v`', 'x'],
        ['Free cadence switch', 'OFXR 0220, 0221', '`perf/f9`', 'WIP'],
        ['Terrain', '[TerrainRec] Observe; [TerrainCensus]', '`claude/t`', 'x'],
        ['RT', '[RtMeasure] QuadtreeWalk v2', '`diag/rt`', 'x']])

    def test_not_in_branch(self):
        keys = {('DcsQvCull', 'Dev', 'TexturesGcNow', True), ('DcsQvCull', 'TerrainCensus', 'Cells', True)}
        # 0221 is only in the text above the table: a number that is not here.
        history = 'Numbers not here: 0221.\n\n| No. | What | Date | Commit |\n|---|---|---|---|\n| 0220 | x | y | 1234567 |\n'
        f = Fixture(self, {'LEVERS.md': self.LEVERS}, keys=keys, files={'native/ofxr/HISTORY.md': history})
        res = f.run(cld.check_e11)
        self.assertEqual(len(res.fails), 3, res.fails)
        self.assertTrue(any('TexturesGcNow' in x for x in res.fails))
        self.assertTrue(any('0220' in x for x in res.fails))
        self.assertTrue(any('[TerrainCensus]' in x for x in res.fails))

    def test_clean(self):
        # The other layer's numbers are another series.
        res = Fixture(self, {'LEVERS.md': self.LEVERS}, files={'native/quadviews/HISTORY.md': '| 0220 | x | y | z |\n'}).run(cld.check_e11)
        self.assertEqual(res.fails, [])


class E13Test(unittest.TestCase):
    def test_defaults(self):
        load = ('  c.a = GetPrivateProfileIntW(L"Scene", L"PartitionBoost", 0, ini.c_str());\n'
                '  c.b = GetPrivateProfileIntW(L"D3D", L"RtLeanOff", kRtLeanOffDefault, ini.c_str()) & kMask;\n'
                '  c.c = GetPrivateProfileIntW(L"Prefetch", L"SpinCap", 600, ini.c_str());\n')
        const = 'constexpr uint32_t kRtLeanOffDefault = 512;\n'
        levers = table('Core', LEVERS_HEAD, [
            ['A', '[Scene] PartitionBoost; [Suite] BenchPartition', 'app 1', 'x', 'y', 'yes', '-', 'shipped'],
            ['B', '[D3D] RtLeanOff', '512', 'x', 'y', 'yes', '-', 'shipped'],
            ['C', '[Prefetch] SpinCap', '300', 'x', 'y', 'yes', '-', 'shipped'],
            ['D', '[Other] Unknown', '1', 'x', 'y', 'yes', '-', 'shipped']])
        f = Fixture(self, {'LEVERS.md': levers}, files={'native/dcsqvcull/src/main/config_load.inc': load,
                                                        'native/dcsqvcull/src/main/config.inc': const})
        res = f.run(cld.check_e13)
        self.assertEqual(len(res.warns), 1, res.warns)
        self.assertIn('SpinCap', res.warns[0])
        self.assertEqual(cld.module_defaults(load, const)[('d3d', 'rtleanoff')], {512})


class E14Test(unittest.TestCase):
    README = '# Docs\n\n## Needs update\n\nNothing open. When a document falls behind, list it here.\n\n## Other\n'

    def test_nothing_open_while_failing(self):
        f = Fixture(self, {'README.md': self.README})
        bad = cld.Result()
        bad.fails.append('x')
        f.ctx.results['E2'] = bad
        res = f.run(cld.check_e14)
        self.assertEqual(len(res.fails), 1)
        self.assertIn('E2', res.fails[0])

    def test_nothing_open_while_green(self):
        f = Fixture(self, {'README.md': self.README})
        f.ctx.results['E2'] = cld.Result()
        self.assertEqual(f.run(cld.check_e14).fails, [])

    def test_listed_items(self):
        f = Fixture(self, {'README.md': '## Needs update\n\n- PARKED.md: re-census.\n'})
        bad = cld.Result()
        bad.fails.append('x')
        f.ctx.results['E10'] = bad
        self.assertEqual(f.run(cld.check_e14).fails, [])

    def test_runs_its_dependencies(self):
        # --only E14 still evaluates E1, E2 and E10 (unprinted) to decide.
        f = Fixture(self, {'README.md': self.README, 'MEASUREMENTS.md': '# no queue\n'}, integ=None)
        out = cld.run_checks(f.ctx, ['E14'], doc_path=os.path.join(f.root, 'docs', 'LEVERS.md'))
        self.assertEqual([n for n, _, _, _ in out], ['E14'])
        self.assertEqual(len(out[0][3].fails), 1)


class E15Test(unittest.TestCase):
    def test_uncited_runs(self):
        with tempfile.TemporaryDirectory() as runs:
            for name, readout in (('20261211-0642', True), ('20261211-1025', True), ('20261211-1100', False)):
                os.makedirs(os.path.join(runs, name))
                if readout:
                    open(os.path.join(runs, name, 'readout-stall.md'), 'w').close()
            meas = 'Evidence: `artifacts/motion-study/fg-diag/runs/20261211-0642/readout.md`\n'
            res = Fixture(self, {'MEASUREMENTS.md': meas}, runs_dir=runs).run(cld.check_e15)
            self.assertEqual(len(res.warns), 1)
            self.assertIn('20261211-1025', res.warns[0])


class E16Test(unittest.TestCase):
    def test_markers(self):
        left = '| a |\n||||||| 0de4b049\n| b |\n<<<<<<< HEAD\n=======\n>>>>>>> dev/x\n'
        res = Fixture(self, {'MEASUREMENTS.md': left}).run(cld.check_e16)
        self.assertEqual(len(res.fails), 4, res.fails)
        self.assertIn('MEASUREMENTS.md line 2', res.fails[0])

    def test_clean(self):
        res = Fixture(self, {'MEASUREMENTS.md': '| a |\nTitle\n==========\n|---|---|\n'}).run(cld.check_e16)
        self.assertEqual(res.fails, [])


class ReportTest(unittest.TestCase):
    def _results(self):
        hard, soft = cld.Result(), cld.Result()
        soft.fails.append('a soft finding')
        soft.warns.append('a warning')
        return [('E3', False, 'soft', soft)], [('E2', True, 'hard', hard)]

    def test_warnings_do_not_fail(self):
        soft, hard = self._results()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(cld.report(soft + hard), 0)

    def test_strict_fails_on_warnings(self):
        soft, hard = self._results()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(cld.report(soft + hard, strict=True), 1)

    def test_hard_failure(self):
        r = cld.Result()
        r.fails.append('x')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(cld.report([('E9', True, 't', r)]), 1)
        self.assertIn('FAIL x', out.getvalue())

    def test_only_and_default_selection(self):
        names = [c[0] for c in cld.CHECKS]
        self.assertEqual(names[:2], ['keys', 'links'])
        self.assertEqual(['E%d' % i for i in range(1, 17) if i != 12], names[2:])  # E12 is not used any more
        hard = {c[0] for c in cld.CHECKS if c[2]}
        self.assertEqual(hard, {'keys', 'links', 'E1', 'E2', 'E4', 'E5', 'E9', 'E10', 'E11', 'E14', 'E16'})


class RepoTest(unittest.TestCase):
    def test_extractors_find_keys(self):
        comps = {c for c, _, _, _ in cld.all_keys(cld.ROOT)}
        for c in ('DcsQvCull', 'Ofxr', 'Cheeky', 'QuadViews', 'PupilShift', 'CpuOpt'):
            self.assertIn(c, comps)
        # The app's own list alone names every component: each layer's sources must give keys too.
        for read_keys in (cld.engine_reads, cld.ofxr_keys, cld.cheeky_keys, cld.quadviews_keys):
            self.assertTrue(read_keys(cld.ROOT), read_keys.__name__)
        self.assertEqual(cld.missing_layers(cld.ROOT), [])
        self.assertTrue(cld.patch_numbers(cld.Context(cld.ROOT), 'ofxr') and cld.patch_numbers(cld.Context(cld.ROOT), 'quadviews'))

    def test_levers_doc_is_complete(self):
        doc = os.path.join(cld.ROOT, 'docs', 'LEVERS.md')
        self.assertEqual(cld.missing_keys(cld.ROOT, doc), [])

    def test_levers_verdict_links_resolve(self):
        docs = os.path.join(cld.ROOT, 'docs')
        self.assertEqual(cld.broken_links(cld.read(os.path.join(docs, 'LEVERS.md')),
                                          cld.read(os.path.join(docs, 'MEASUREMENTS.md'))), [])


if __name__ == '__main__':
    unittest.main()
