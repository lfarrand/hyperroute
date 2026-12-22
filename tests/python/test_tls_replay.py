#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/tls_replay.py (Step MC4 / Plan item 76)."""
from __future__ import annotations

import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import tls_replay as tr  # noqa: E402


def _meta(nl: int = 2, blk_nx: int = 16, blk_ny: int = 16) -> tr.TraceMeta:
    return tr.TraceMeta(
        nl=nl,
        nx=blk_nx * 8,
        ny=blk_ny * 8,
        blk_nx=blk_nx,
        blk_ny=blk_ny,
        exact_shift=3,
        grid_um=100.0,
        reach_cells=8,
        exact_reach_cells=6,
        routable_nets=10,
        total_nets=10,
        threads=1,
    )


def _ev(
    seq: int,
    net: int,
    exp: int,
    *,
    phase: str = "negotiate",
    pass_num: int = 2,
    changed: bool = True,
    r: tuple[tuple[int, int, int, int], ...] = (),
    w: tuple[tuple[int, int, int, int], ...] = (),
    wbox: tuple[int, int, int, int] = (0, 0, 10, 10),
    wnets: frozenset[int] | None = None,
    batch_id: int = 0,
    batch_size: int = 1,
    solo: bool = False,
    clipped_exp: int = 0,
) -> tr.TraceEvent:
    eff_wnets = wnets if wnets is not None else (frozenset({net}) if changed else frozenset())
    return tr.TraceEvent(
        seq=seq,
        phase=phase,
        pass_num=pass_num,
        net=net,
        name=f"N{net}",
        exp=exp,
        searches=1,
        changed=changed,
        batch_id=batch_id,
        batch_size=batch_size,
        solo=solo,
        clipped_exp=clipped_exp,
        wbox=wbox,
        wnets=eff_wnets,
        read_runs=r,
        write_runs=w,
    )


class TileMaskAndGranularityTests(unittest.TestCase):
    def test_parse_runs_and_errors(self) -> None:
        self.assertEqual(tr.parse_runs([]), ())
        self.assertEqual(tr.parse_runs([0, 1, 2, 4, 1, 3, 5, 5]), ((0, 1, 2, 4), (1, 3, 5, 5)))
        with self.assertRaises(ValueError):
            tr.parse_runs([0, 1, 2])

    def test_build_tile_mask_3d_vs_2d_and_coarsening(self) -> None:
        # Same (bx, by) on different layers: disjoint in 3d_8x8, colliding in 2d_8x8.
        r_l0 = ((0, 2, 3, 3),)
        w_l1 = ((1, 2, 3, 3),)
        m_r3 = tr.build_tile_mask(r_l0, 16, 16, shift=0, use_layer=True)
        m_w3 = tr.build_tile_mask(w_l1, 16, 16, shift=0, use_layer=True)
        self.assertEqual(m_r3 & m_w3, 0)

        m_r2 = tr.build_tile_mask(r_l0, 16, 16, shift=0, use_layer=False)
        m_w2 = tr.build_tile_mask(w_l1, 16, 16, shift=0, use_layer=False)
        self.assertNotEqual(m_r2 & m_w2, 0)

        # Adjacent 8x8 tiles (bx=2 vs bx=3 on same layer): disjoint at 8x8, colliding at 16x16.
        a = ((0, 0, 2, 2),)
        b = ((0, 0, 3, 3),)
        self.assertEqual(
            tr.build_tile_mask(a, 16, 16, shift=0) & tr.build_tile_mask(b, 16, 16, shift=0),
            0,
        )
        self.assertNotEqual(
            tr.build_tile_mask(a, 16, 16, shift=1) & tr.build_tile_mask(b, 16, 16, shift=1),
            0,
        )
        # Disjoint at 16x16 (bx=0 vs bx=2), colliding at 32x32 (both >> 2 == 0).
        c = ((0, 0, 0, 0),)
        self.assertEqual(
            tr.build_tile_mask(c, 16, 16, shift=1) & tr.build_tile_mask(a, 16, 16, shift=1),
            0,
        )
        self.assertNotEqual(
            tr.build_tile_mask(c, 16, 16, shift=2) & tr.build_tile_mask(a, 16, 16, shift=2),
            0,
        )
        # Multi-byte span crossing byte boundaries matches naive bitmask exactly.
        wide_run = ((0, 0, 6, 17),)
        expected_wide = ((1 << 12) - 1) << 6
        self.assertEqual(tr.build_tile_mask(wide_run, 32, 16, shift=0), expected_wide)
        self.assertEqual(tr.build_tile_mask((), 16, 16), 0)

    def test_bbox_helpers_and_unknown_granularity(self) -> None:
        self.assertEqual(tr.runs_bbox(()), tr.EMPTY_BOX)
        self.assertEqual(tr.runs_bbox(((0, 5, 2, 4), (1, 1, 6, 8))), (2, 1, 8, 5))
        self.assertFalse(tr.boxes_overlap(tr.EMPTY_BOX, (0, 0, 5, 5)))
        self.assertTrue(tr.boxes_overlap((0, 0, 5, 5), (5, 5, 10, 10)))
        self.assertFalse(tr.boxes_overlap((0, 0, 4, 4), (5, 0, 10, 4)))
        with self.assertRaises(ValueError):
            tr.prepare_events([], _meta(), "invalid_gran")

    def test_unchanged_writer_never_conflicts(self) -> None:
        # Even with identical tiles and same net, changed=False means zero board mutation.
        e0 = _ev(0, net=1, exp=100, changed=False, r=((0, 1, 1, 2),), w=((0, 1, 1, 2),))
        e1 = _ev(1, net=1, exp=100, changed=True, r=((0, 1, 1, 2),), w=((0, 1, 1, 2),))
        for gran in tr.ALL_GRANULARITIES:
            pe = tr.prepare_events([e0, e1], _meta(), gran)
            is_bbox = tr.GRANULARITY_SPECS[gran][0] in ("bbox_rw", "bbox_window")
            self.assertFalse(tr.events_conflict(pe[0], pe[1], is_bbox=is_bbox), gran)

        # board_wide conflicts on any changed writer when later reads dynamic state.
        e2 = _ev(0, net=1, exp=100, changed=True, r=((0, 1, 1, 1),), w=((0, 1, 1, 1),))
        e3 = _ev(1, net=2, exp=100, changed=True, r=((0, 9, 9, 9),), w=((0, 9, 9, 9),))
        pe_bw = tr.prepare_events([e2, e3], _meta(), "board_wide")
        self.assertTrue(tr.events_conflict(pe_bw[0], pe_bw[1], is_bbox=False))
        pe_3d = tr.prepare_events([e2, e3], _meta(), "3d_8x8")
        self.assertFalse(tr.events_conflict(pe_3d[0], pe_3d[1], is_bbox=False))

    def test_same_net_or_written_net_always_conflicts_when_changed(self) -> None:
        # Multi-net write (e.g. repair/via_swap mutating blocker net 5) must conflict with later net 5
        # even if tile masks were empty.
        e0 = _ev(0, net=1, exp=100, changed=True, r=(), w=(), wnets=frozenset({1, 5}))
        e1 = _ev(1, net=5, exp=100, changed=True, r=(), w=())
        pe = tr.prepare_events([e0, e1], _meta(), "3d_8x8")
        self.assertTrue(tr.events_conflict(pe[0], pe[1], is_bbox=False))


class SimulationModelTests(unittest.TestCase):
    def test_empty_and_width_one_invariants(self) -> None:
        m = _meta()
        self.assertEqual(tr.simulate_lockstep([], 4, is_bbox=False).speedup, 1.0)
        self.assertEqual(tr.simulate_pipelined([], 4, is_bbox=False).speedup, 1.0)
        self.assertIsNone(tr.simulate_lockstep([], 4, is_bbox=False).survival_rate)
        self.assertEqual(tr.simulate_lockstep([], 4, is_bbox=False).wasted_overhead, 0.0)

        evs = tr.prepare_events(
            [_ev(0, 0, 100, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)), _ev(1, 1, 200, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),))],
            m,
            "3d_8x8",
        )
        for sim in (tr.simulate_lockstep, tr.simulate_pipelined):
            st = sim(evs, 1, is_bbox=False)
            self.assertEqual(st.seq_exp, 300)
            self.assertEqual(st.crit_exp, 300)
            self.assertEqual(st.wasted_exp, 0)
            self.assertEqual(st.lookahead_attempts, 0)
            self.assertEqual(st.speedup, 1.0)
            with self.assertRaises(ValueError):
                sim(evs, 0, is_bbox=False)

    def test_disjoint_events_achieve_full_parallel_speedup(self) -> None:
        m = _meta()
        evs = tr.prepare_events(
            [
                _ev(i, net=i, exp=100, r=((0, i, 0, 0),), w=((0, i, 0, 0),))
                for i in range(4)
            ],
            m,
            "3d_8x8",
        )
        ls = tr.simulate_lockstep(evs, 4, is_bbox=False)
        pl = tr.simulate_pipelined(evs, 4, is_bbox=False)
        for st in (ls, pl):
            self.assertEqual(st.seq_exp, 400)
            self.assertEqual(st.crit_exp, 100)
            self.assertEqual(st.wasted_exp, 0)
            self.assertEqual(st.lookahead_attempts, 3)
            self.assertEqual(st.lookahead_survivors, 3)
            self.assertEqual(st.squashes, 0)
            self.assertAlmostEqual(st.speedup, 4.0)
            self.assertAlmostEqual(st.survival_rate, 1.0)

    def test_pipelined_preserves_independent_event_past_conflicting_middle(self) -> None:
        # e0 (100 exp) writes tile A; e1 (100 exp) reads tile A (conflicts with e0);
        # e2 (100 exp) reads tile B (disjoint from BOTH e0 and e1!).
        # Lockstep (W=3): wave 1 runs {e0, e1, e2} -> e0 commits (100), e1 & e2 squashed (200 wasted);
        #   wave 2 runs {e1, e2} -> both commit (100). Total crit=200, wasted=200, surv=1/3.
        # Pipelined (W=3): t=0 starts e0,e1,e2. At t=100 e0 commits, e1 squashes (100 wasted) &
        #   restarts non-speculatively [100..200], while e2 SURVIVES in reorder buffer!
        #   At t=200 e1 commits (disjoint from e2), e2 immediately cascades & commits!
        #   Total crit=200, wasted=100 (half of lockstep!), surv=1/2!
        m = _meta()
        raw = [
            _ev(0, net=0, exp=100, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(1, net=1, exp=100, r=((0, 0, 0, 0),), w=((0, 1, 0, 0),)),
            _ev(2, net=2, exp=100, r=((0, 5, 0, 0),), w=((0, 5, 0, 0),)),
        ]
        evs = tr.prepare_events(raw, m, "3d_8x8")
        ls = tr.simulate_lockstep(evs, 3, is_bbox=False)
        pl = tr.simulate_pipelined(evs, 3, is_bbox=False)

        self.assertEqual(ls.crit_exp, 200)
        self.assertEqual(ls.wasted_exp, 200)
        self.assertEqual(ls.lookahead_attempts, 3)
        self.assertEqual(ls.lookahead_survivors, 1)
        self.assertEqual(ls.squashes, 2)

        self.assertEqual(pl.crit_exp, 200)
        self.assertEqual(pl.wasted_exp, 100)
        self.assertEqual(pl.lookahead_attempts, 2)
        self.assertEqual(pl.lookahead_survivors, 1)
        self.assertEqual(pl.squashes, 1)
        self.assertEqual(pl.lookahead_survivors + pl.squashes, pl.lookahead_attempts)

    def test_pipelined_early_squash_saves_partial_work(self) -> None:
        # e0 finishes at t=20 and conflicts with e1 (exp=200).
        # Pipelined squashes e1 at t=20 (wasting only 20, not 200) and finishes at t=220!
        # Lockstep waits for max(20, 200) = 200, wastes 200, then reruns e1 -> crit=400!
        m = _meta()
        raw = [
            _ev(0, net=0, exp=20, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(1, net=1, exp=200, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
        ]
        evs = tr.prepare_events(raw, m, "3d_8x8")
        ls = tr.simulate_lockstep(evs, 2, is_bbox=False)
        pl = tr.simulate_pipelined(evs, 2, is_bbox=False)

        self.assertEqual(ls.crit_exp, 400)
        self.assertEqual(ls.wasted_exp, 200)
        self.assertEqual(pl.crit_exp, 220)
        self.assertEqual(pl.wasted_exp, 20)

    def test_pipelined_speculative_relaunch_and_zero_exp_commit(self) -> None:
        # e0 writes A (exp=50); e1 reads B (exp=100, survives e0);
        # e2 reads A (exp=80, squashed by e0 at t=50 while STILL speculative since k=2 > head=1!).
        # e3 has exp=0 and changed=True (e.g. endgame trim/remove).
        m = _meta()
        raw = [
            _ev(0, net=0, exp=50, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(1, net=1, exp=100, r=((0, 5, 0, 0),), w=((0, 5, 0, 0),)),
            _ev(2, net=2, exp=80, r=((0, 0, 0, 0),), w=((0, 6, 0, 0),)),
            _ev(3, net=3, exp=0, r=((0, 7, 0, 0),), w=((0, 7, 0, 0),)),
        ]
        evs = tr.prepare_events(raw, m, "3d_8x8")
        pl = tr.simulate_pipelined(evs, 3, is_bbox=False)
        # t=50: e0 commits -> e2 squashed (50 wasted) and relaunched speculatively [50..130]; e3 spawns [50..50].
        # t=100: e1 commits (e2 & e3 disjoint from e1).
        # t=130: e2 commits, e3 cascades immediately at t=130.
        self.assertEqual(pl.crit_exp, 130)
        self.assertEqual(pl.wasted_exp, 50)
        self.assertEqual(pl.squashes, 1)
        self.assertEqual(pl.lookahead_survivors + pl.squashes, pl.lookahead_attempts)

    def test_load_trace_without_summary_synthesizes_totals(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "no_summary.jsonl"
            p.write_text(
                json.dumps({"type": "meta", "nl": 2, "nx": 64, "ny": 64, "blk_nx": 8, "blk_ny": 8})
                + "\n"
                + json.dumps({"type": "ev", "seq": 0, "phase": "cleanup", "pass": 0, "net": 0, "exp": 42, "changed": False})
                + "\n",
                encoding="utf-8",
            )
            loaded = tr.load_trace(p)
            self.assertEqual(loaded.summary.expansions, 42)
            self.assertEqual(loaded.summary.events, 1)

    def test_bbox_mode_conflicts_where_tile_mode_survives(self) -> None:
        # L-shaped write bbox encloses tile (2, 2) which e1 reads, though actual tiles don't touch.
        m = _meta()
        raw = [
            _ev(0, net=0, exp=100, r=((0, 0, 0, 0),), w=((0, 0, 0, 0), (0, 4, 4, 4)), wbox=(0, 0, 40, 40)),
            _ev(1, net=1, exp=100, r=((0, 2, 2, 2),), w=((0, 2, 2, 2),), wbox=(16, 16, 24, 24)),
        ]
        tile_evs = tr.prepare_events(raw, m, "3d_8x8")
        bbox_evs = tr.prepare_events(raw, m, "bbox_rw")
        win_evs = tr.prepare_events(raw, m, "bbox_window")

        self.assertEqual(tr.simulate_lockstep(tile_evs, 2, is_bbox=False).crit_exp, 100)
        self.assertEqual(tr.simulate_lockstep(bbox_evs, 2, is_bbox=True).crit_exp, 200)
        self.assertEqual(tr.simulate_lockstep(win_evs, 2, is_bbox=True).crit_exp, 200)


class BaselineIoAndKillGateTests(unittest.TestCase):
    def test_default_batch_baseline_with_parallel_and_solo(self) -> None:
        evs = [
            # Pass 1 batch 0: 2 disjoint nets, net 1 deferred with 30 clipped + 70 solo.
            _ev(0, 0, 50, phase="negotiate", pass_num=1, batch_id=0, batch_size=2, solo=False),
            _ev(1, 1, 100, phase="negotiate", pass_num=1, batch_id=0, batch_size=2, solo=True, clipped_exp=30),
            # Pass 2 batch 0: serial net (batch_size=1).
            _ev(2, 2, 80, phase="negotiate", pass_num=2, batch_id=0, batch_size=1),
            # Endgame: always serial in default mode.
            _ev(3, 2, 40, phase="endgame", pass_num=0),
        ]
        base = tr.compute_default_batch_baseline(evs)
        # Batch 0 crit = max(50, 30) + 70 = 120; Batch 1 crit = 80; Endgame crit = 40.
        self.assertEqual(base["total_seq_exp"], 270)
        self.assertEqual(base["total_crit_exp"], 240)
        self.assertEqual(base["neg_batches"], 2)
        self.assertEqual(base["neg_nets"], 3)
        self.assertEqual(base["neg_solo_reroutes"], 1)
        self.assertAlmostEqual(base["neg_avg_batch_size"], 1.5)

    def test_phase_buckets_and_jsonl_roundtrip_and_cli(self) -> None:
        self.assertIn("negotiate_pass1", tr.phase_buckets_for_segment("negotiate", 1))
        self.assertIn("negotiate_early_2_5", tr.phase_buckets_for_segment("negotiate", 3))
        self.assertIn("negotiate_mid_6_15", tr.phase_buckets_for_segment("negotiate", 10))
        self.assertIn("negotiate_late_16plus", tr.phase_buckets_for_segment("negotiate", 20))
        self.assertIn("post_negotiate", tr.phase_buckets_for_segment("cleanup", 0))

        with tempfile.TemporaryDirectory() as td:
            trace_path = Path(td) / "trace_video.jsonl"
            records = [
                {
                    "type": "meta",
                    "nl": 2,
                    "nx": 128,
                    "ny": 128,
                    "blk_nx": 16,
                    "blk_ny": 16,
                    "exact_shift": 3,
                    "grid_um": 100.0,
                    "reach_cells": 8,
                    "exact_reach_cells": 6,
                    "routable_nets": 4,
                    "total_nets": 4,
                    "threads": 1,
                },
                # Pass 1: empty read sets -> full parallel speedup.
                {
                    "type": "ev",
                    "seq": 0,
                    "phase": "negotiate",
                    "pass": 1,
                    "net": 0,
                    "name": "A",
                    "exp": 100,
                    "searches": 1,
                    "changed": True,
                    "batch_id": 0,
                    "batch_size": 1,
                    "solo": False,
                    "clipped_exp": 0,
                    "wbox": [0, 0, 32, 32],
                    "wnets": [0],
                    "r": [],
                    "w": [0, 0, 0, 1],
                },
                {
                    "type": "ev",
                    "seq": 1,
                    "phase": "negotiate",
                    "pass": 1,
                    "net": 1,
                    "name": "B",
                    "exp": 100,
                    "searches": 1,
                    "changed": True,
                    "batch_id": 1,
                    "batch_size": 1,
                    "solo": False,
                    "clipped_exp": 0,
                    "wbox": [0, 0, 32, 32],
                    "wnets": [1],
                    "r": [],
                    "w": [0, 0, 0, 1],
                },
                # Cleanup: disjoint tiles -> full parallel speedup.
                {
                    "type": "ev",
                    "seq": 2,
                    "phase": "cleanup",
                    "pass": 0,
                    "net": 0,
                    "name": "A",
                    "exp": 100,
                    "searches": 1,
                    "changed": False,
                    "batch_id": -1,
                    "batch_size": 1,
                    "solo": False,
                    "clipped_exp": 0,
                    "wbox": [0, 0, 16, 16],
                    "wnets": [],
                    "r": [0, 0, 0, 1],
                    "w": [],
                },
                {
                    "type": "ev",
                    "seq": 3,
                    "phase": "cleanup",
                    "pass": 0,
                    "net": 1,
                    "name": "B",
                    "exp": 100,
                    "searches": 1,
                    "changed": False,
                    "batch_id": -1,
                    "batch_size": 1,
                    "solo": False,
                    "clipped_exp": 0,
                    "wbox": [0, 0, 16, 16],
                    "wnets": [],
                    "r": [0, 0, 0, 1],
                    "w": [],
                },
                {
                    "type": "summary",
                    "expansions": 400,
                    "searches": 4,
                    "connections": 2,
                    "connections_routed": 2,
                    "events": 4,
                    "long_tracks_seen": 0,
                },
            ]
            trace_path.write_text("\n".join(json.dumps(r) for r in records) + "\n", encoding="utf-8")

            json_out = Path(td) / "out.json"
            md_out = Path(td) / "out.md"
            rc = tr.main(
                [
                    "--trace",
                    str(trace_path),
                    "--widths",
                    "1,2,8,16",
                    "--granularities",
                    "3d_8x8,2d_8x8,bbox_rw,bbox_window",
                    "--json",
                    str(json_out),
                    "--markdown",
                    str(md_out),
                ]
            )
            self.assertEqual(rc, 0)
            data = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(data["schema"], "hyperroute.tls_replay.v1")
            self.assertEqual(data["kill_gate"]["verdict"], "GO")
            self.assertIn("video", data["boards"])
            self.assertEqual(data["boards"]["video"]["untraced_expansions"], 0)
            inv_all = data["boards"]["video"]["phase_inventory"]["all"]
            self.assertEqual(inv_all["events"], 4)
            self.assertGreater(inv_all["mean_read_tiles_3d_8x8"], 0.0)
            self.assertEqual(inv_all["lag_conflict_rate_3d_8x8"]["1"], 0.0)
            self.assertIn("Kill-Gate Verdict: **GO**", md_out.read_text(encoding="utf-8"))

            # Verify parse_trace_arg with explicit BOARD=PATH.
            bname, p = tr.parse_trace_arg(f"custom={trace_path}")
            self.assertEqual(bname, "custom")
            self.assertEqual(p, trace_path)

            # Verify error paths on invalid trace files.
            bad_kind = Path(td) / "bad_kind.jsonl"
            bad_kind.write_text('{"type":"bogus"}\n', encoding="utf-8")
            with self.assertRaises(ValueError):
                tr.load_trace(bad_kind)

            no_meta = Path(td) / "no_meta.jsonl"
            no_meta.write_text("\n", encoding="utf-8")
            with self.assertRaises(ValueError):
                tr.load_trace(no_meta)

    def test_kill_gate_conditional_and_no_go(self) -> None:
        m = _meta()
        # Board where negotiate conflicts completely (1.0x), but cleanup is unchanged (2.0x).
        raw_cond = [
            _ev(0, 0, 500, phase="negotiate", pass_num=2, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(1, 1, 500, phase="negotiate", pass_num=2, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(2, 0, 100, phase="cleanup", pass_num=0, changed=False, r=((0, 0, 0, 0),), w=()),
            _ev(3, 1, 100, phase="cleanup", pass_num=0, changed=False, r=((0, 0, 0, 0),), w=()),
        ]
        rep_cond = tr.analyze_trace(
            tr.ReplayTrace(m, tuple(raw_cond), tr.TraceSummary(1200, 4, 2, 2, 4, 0)),
            board_name="video",
            widths=(1, 8, 16),
            granularities=("3d_8x8",),
        )
        gate_cond = tr.evaluate_kill_gate({"video": rep_cond}, target_boards=("video",))
        self.assertEqual(gate_cond["verdict"], "CONDITIONAL-GO")
        self.assertIn("cleanup", gate_cond["passing_phases"])

        # Board where everything conflicts -> NO-GO.
        raw_nogo = [
            _ev(0, 0, 100, phase="negotiate", pass_num=2, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
            _ev(1, 1, 100, phase="negotiate", pass_num=2, r=((0, 0, 0, 0),), w=((0, 0, 0, 0),)),
        ]
        rep_nogo = tr.analyze_trace(
            tr.ReplayTrace(m, tuple(raw_nogo), tr.TraceSummary(200, 2, 2, 2, 2, 0)),
            board_name="video",
            widths=(1, 8, 16),
            granularities=("3d_8x8",),
        )
        gate_nogo = tr.evaluate_kill_gate({"video": rep_nogo}, target_boards=("video",))
        self.assertEqual(gate_nogo["verdict"], "NO-GO")
        self.assertEqual(gate_nogo["passing_phases"], [])


if __name__ == "__main__":
    unittest.main()
