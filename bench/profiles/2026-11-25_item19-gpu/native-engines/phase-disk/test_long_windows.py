import unittest
from long_windows import read_windows, summarize


class LongWindows(unittest.TestCase):
    def test_counts_only_work_after_crossing_threshold(self):
        log = []
        phases = []
        for phase, ns in [('negotiate 1', [8, 9, 22]), ('second chance', [7])]:
            for n in ns:
                log += ['hr_window_phase\t' + phase + '\t0', 'hr_live_indexed 3 0 0 5 5 ' + str(n) + ' ' + 'ab'*32]
            phases.append(dict(phase=phase, expansions=sum(ns)+5, coarse_expansions=5))
        checked = summarize(read_windows(log, phases), (8,))
        self.assertEqual(checked['negotiation']['windows_for_half'], 1)
        self.assertEqual(checked['negotiation']['thresholds'][0], dict(after=8, windows=2, remaining_pops=15))
        self.assertEqual(checked['second chance']['thresholds'][0]['remaining_pops'], 0)
        with self.assertRaisesRegex(ValueError, 'unfinished window'):
            read_windows(log[:-1], phases)
