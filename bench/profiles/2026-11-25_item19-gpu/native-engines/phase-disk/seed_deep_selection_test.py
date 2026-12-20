# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
from hashlib import sha256
from struct import pack
import unittest

from seed_deep_selection import Crossing, ROOT, crossings, fit, run, score, threshold, translated_digest


class DeepSelection(unittest.TestCase):
    def test_crossing_is_accepted_key_and_history_is_causal(self):
        counts = [8192, 9000, 0, 8193, 8193]
        xs = [0,1,0,0,2]
        ids = [('negotiate 1',(1,x,0,x,0,n)) for x,n in zip(xs,counts)]
        modes = [dict(phase=phase,family='negotiation',ordinal=i,net=1,count=key[-1],adaptive=0,
                      disk=1,neck=0,count_dom=0,hard=0,penalised=0,corr=0,forbid=0,cells=4)
                 for i,(phase,key) in enumerate(ids)]
        state = {i:dict(seen=4,pending=0,flags_only=0) for i in (1,3,4)}
        rows = list(crossings(ids,modes,[0]*5,state))
        self.assertEqual([(r.ordinal,r.prior) for r in rows], [(1,8192),(3,0),(4,8193)])
        self.assertFalse(threshold(rows[0], 'pending', 1))
        with self.assertRaisesRegex(ValueError, 'state'):
            list(crossings(ids,modes,[0]*5,{}))

    def test_fit_uses_even_nets_only_and_cut_is_inclusive(self):
        def row(i,net,cells):
            return Crossing(i,'second chance' if i>1 else 'negotiation',net,'hard open',1,cells,0,None,None,None)
        rows = [row(0,2,8),row(1,3,4),row(2,4,8),row(3,5,4)]
        self.assertEqual(fit(rows,[1,100,1,100],'cells'),8)
        self.assertTrue(threshold(rows[0],'cells',8))
        self.assertTrue(threshold(rows[0],'pending',8192))  # unobserved state passes the fallback

    def test_disjoint_savings_and_infeasible_speed(self):
        budget = dict(still_to_save_s=3,instant_prefix_floor_s=12,pre_split_s=2)
        a = score('whole',[0,2],[1_000_000_000,8_000_000_000,3_000_000_000],budget)
        self.assertEqual(a['selected_suffix_s'],4)
        self.assertEqual(a['required_suffix_x'],4)
        self.assertEqual(a['scalar_prefix_headroom_s'],-1)
        self.assertEqual(a['scalar_prefix_required_x'],float('inf'))

    def test_board_digest_includes_priority_bounds_and_layer(self):
        # local node 6 in a 2x2 window is layer 1, y=1, x=0.
        got = translated_digest([9<<32 | 6], (10,20,11,21), 100, 40)
        self.assertEqual(got,sha256(pack('<Q',9<<32 | 6110)).hexdigest())
        self.assertNotEqual(got,translated_digest([8<<32 | 6],(10,20,11,21),100,40))
        self.assertIsNone(translated_digest([16],(10,20,11,21),100,40))

    def test_archives_frozen_tables_and_held_out_rounds(self):
        scores, holdout, graphs, minima, examples = run()
        for suffix,rows in [('',scores),('_holdout',holdout),('_captures',graphs),('_examples',examples)]:
            with (ROOT/f'seed_deep_selection{suffix}.csv').open() as f:
                self.assertEqual(list(csv.DictReader(f)),[{k:'' if v is None else str(v) for k,v in r.items()} for r in rows])
        for label, size, count in [('instant prefixes',3,2),('scalar prefixes',4,1)]:
            answers = minima[label,'rounds 1-2']
            self.assertEqual(minima[label,'round 3'], answers)
            self.assertEqual(len(answers),count)
            self.assertTrue(all(len(a)==size for a in answers))
        self.assertEqual({r['ordinal'] for r in examples},{133,174,19232,19903})
        by_key = {(r['trial'],r['engine'],r['scope'],r['policy']):r for r in scores}
        modes = ('soft corridor','soft open','penalised forbid','hard open','hard corridor',
                 'penalised corridor and forbid','wide, necked or dominance-counted')
        for key,row in by_key.items():
            if key[-1] == 'every crossing':
                parts = [by_key[(*key[:-1],m)] for m in modes]
                self.assertEqual(sum(p['starts'] for p in parts),row['starts'])
                self.assertAlmostEqual(sum(p['selected_suffix_s'] for p in parts),row['selected_suffix_s'])
        self.assertEqual(len(graphs),194)
        self.assertEqual([r['ordinal'] for r in graphs if r['pops']>=8193],[1477,1517,1646,2412])
        for r in scores:
            if r['scope']=='whole' and r['policy']=='two specialised + both open':
                self.assertEqual((r['starts'],r['refills_at_480']),(6866,1145880))
                self.assertLess(r['scalar_prefix_charged_480_margin_s'],-203)


if __name__ == '__main__':
    unittest.main()
