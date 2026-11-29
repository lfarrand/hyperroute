# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from residency import MODES, SIZES, order, validate


class TestResidency(unittest.TestCase):
    def test_each_build_and_arm_once_per_round(self):
        jobs = order()
        for i in range(1,8):
            group = [(b,mode) for round_id,b,mode in jobs if round_id == i]
            self.assertCountEqual(group, [(b,m) for b in SIZES for m in MODES])
        self.assertEqual(jobs, order())

    def test_staged_and_resident_have_different_upload_costs(self):
        r = dict(mode='staged',device='AMD Radeon RX 9070 XT',count=122,setup_ns=500,
                 initial_upload_ns=0,wall_ns=400,batches=[dict(begin=0,count=122,wall_ns=397,
                 pack_ns=20,enqueue_ns=50,wait_ns=270,upload_ms=0.00002,kernel_ms=0.0001,download_ms=0.00002)])
        validate(r,'staged',161)
        r['batches'][0]['kernel_ms'] = -0.0087
        validate(r,'staged',161)
        r['batches'][0]['kernel_ms'] = float('nan')
        with self.assertRaises(ValueError):
            validate(r,'staged',161)
        r['batches'][0]['kernel_ms'] = 0.0001
        r.update(mode='resident',initial_upload_ns=200)
        with self.assertRaises(ValueError):
            validate(r,'resident',161)
        r['batches'][0].update(pack_ns=0,upload_ms=0)
        validate(r,'resident',161)
        r['batches'][0]['count'] -= 1
        with self.assertRaises(ValueError):
            validate(r,'resident',161)
