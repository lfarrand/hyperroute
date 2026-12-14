#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/meander_validation.py and saved Step D4 validation artifacts (no KiCad or network)."""

from __future__ import annotations

import cmath
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import math
from pathlib import Path
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import meander_validation as mv  # noqa: E402


def _ideal_uncoupled_delayed_pair(
    freqs_hz: list[float],
    tau_p_s: float,
    tau_n_s: float,
    atten: float = 0.96,
    port_convention: str = "1-2/3-4",
    include_labels: bool = True,
) -> mv.Touchstone4Port:
    """Build an exact analytical uncoupled 4-port with pure leg delays tau_p_s, tau_n_s."""
    matrices = []
    for f in freqs_hz:
        omega = 2.0 * math.pi * f
        sp = atten * cmath.exp(-1j * omega * tau_p_s)
        sn = atten * cmath.exp(-1j * omega * tau_n_s)
        mat = [[0j] * 4 for _ in range(4)]
        if port_convention == "1-2/3-4":
            mat[2][0] = mat[0][2] = sp
            mat[3][1] = mat[1][3] = sn
        else:
            mat[1][0] = mat[0][1] = sp
            mat[3][2] = mat[2][3] = sn
        matrices.append(mat)
    labels = {}
    if include_labels:
        if port_convention == "1-2/3-4":
            labels = {1: "P_near", 2: "N_near", 3: "P_far", 4: "N_far"}
        else:
            labels = {1: "P_near", 2: "P_far", 3: "N_near", 4: "N_far"}
    return mv.Touchstone4Port(
        freqs_hz=freqs_hz,
        matrices=matrices,
        z0_ohm=50.0,
        port_labels=labels,
        source_path=f"analytic://{port_convention}",
    )


class LinearAlgebraAndSignalProcessing(unittest.TestCase):
    def test_hermitian_eigenvalues_and_singular_values(self):
        zero = [[0j] * 4 for _ in range(4)]
        self.assertEqual(mv.hermitian_4x4_eigenvalues(zero), [0.0, 0.0, 0.0, 0.0])
        self.assertEqual(mv.max_singular_value_4x4(zero), 0.0)

        # Unitary 4x4 mixed-mode matrix has all singular values == 1.0.
        u = mv._mixed_mode_transform("1-2/3-4")
        self.assertAlmostEqual(mv.max_singular_value_4x4(u), 1.0, places=12)

        # Complex Hermitian matrix with known eigenvalues {1, 2, 3, 5}:
        # H = U_diag * diag(1,2,3,5) * U_diag^H with complex off-diagonals.
        phase = cmath.exp(1j * 0.7)
        s = [
            [1.0 + 0j, 0.5 * phase, 0j, 0j],
            [0.5 * phase.conjugate(), 2.0 + 0j, 0j, 0j],
            [0j, 0j, 3.0 + 0j, 0.4j],
            [0j, 0j, -0.4j, 1.5 + 0j],
        ]
        eigs = mv.hermitian_4x4_eigenvalues(s)
        # Analytic 2x2 eigenvalues:
        # Block 1: (3 +- sqrt(1 + 1))/2 = 1.5 +- sqrt(0.5) -> 0.7928932, 2.2071068
        # Block 2: (4.5 +- sqrt(2.25 + 0.64))/2 = 2.25 +- 0.85 -> 1.4, 3.1
        expected = sorted([1.5 - math.sqrt(0.5), 1.5 + math.sqrt(0.5), 1.4, 3.1])
        for got, exp in zip(eigs, expected):
            self.assertAlmostEqual(got, exp, places=11)

        # Scaled unitary matrix tests passivity margin detection.
        scaled = [[1.05 * v for v in row] for row in u]
        self.assertAlmostEqual(mv.max_singular_value_4x4(scaled), 1.05, places=12)

    def test_fft_roundtrip_and_edge_spectra(self):
        seq = [complex(math.sin(0.3 * k), math.cos(0.7 * k)) for k in range(32)]
        spec = mv.fft_radix2(seq, inverse=False)
        back = mv.fft_radix2(spec, inverse=True)
        for a, b in zip(seq, back):
            self.assertAlmostEqual(a.real, b.real, places=12)
            self.assertAlmostEqual(a.imag, b.imag, places=12)

        with self.assertRaises(ValueError):
            mv.fft_radix2([1.0, 2.0, 3.0])
        with self.assertRaises(ValueError):
            mv.irfft_from_positive_spectrum([1.0], 6)
        self.assertEqual(mv.irfft_from_positive_spectrum([], 8), [0.0] * 8)
        # Nyquist bin inclusion
        nyq = mv.irfft_from_positive_spectrum([1.0 + 0j, 0j, 0j, 0j, 1.0 + 0j], 8)
        self.assertEqual(len(nyq), 8)
        self.assertAlmostEqual(nyq[0], 0.25, places=12)

        # Raised cosine exact singular point 2*f*T == 1 -> pi / 4
        tr = 50e-12
        width_t = tr / mv.RAISED_COSINE_10_90_FACTOR
        f_sing = 1.0 / (2.0 * width_t)
        rc = mv.edge_filter_spectrum([0.0, f_sing, 10e9], tr, shape="raised_cosine")
        self.assertAlmostEqual(rc[0], 1.0, places=12)
        self.assertAlmostEqual(rc[1], math.pi / 4.0, places=12)

        g = mv.edge_filter_spectrum([0.0, 10e9], tr, shape="gaussian")
        self.assertAlmostEqual(g[0], 1.0, places=12)
        self.assertLess(g[1], 1.0)

        with self.assertRaises(ValueError):
            mv.edge_filter_spectrum([0.0], 0.0)
        with self.assertRaises(ValueError):
            mv.edge_filter_spectrum([0.0], tr, shape="triangle")


class TouchstoneIOAndPortConventions(unittest.TestCase):
    def test_s4p_roundtrip_all_formats_and_units(self):
        freqs = [0.0, 1.0e9, 2.0e9, 5.0e9]
        net = _ideal_uncoupled_delayed_pair(freqs, 100e-12, 108e-12, port_convention="1-2/3-4")
        with tempfile.TemporaryDirectory() as tmp:
            for fmt in ("RI", "MA", "DB"):
                for unit in ("HZ", "KHZ", "MHZ", "GHZ"):
                    p = Path(tmp) / f"test_{fmt}_{unit}.s4p"
                    mv.write_s4p(net, p, freq_unit=unit, data_format=fmt, port_convention="1-2/3-4")
                    loaded = mv.read_s4p(p)
                    self.assertEqual(len(loaded.freqs_hz), len(freqs))
                    self.assertEqual(loaded.port_labels, net.port_labels)
                    for f1, f2 in zip(freqs, loaded.freqs_hz):
                        self.assertAlmostEqual(f1, f2, delta=1e-3)
                    for m1, m2 in zip(net.matrices, loaded.matrices):
                        for r in range(4):
                            for c in range(4):
                                self.assertAlmostEqual(abs(m1[r][c] - m2[r][c]), 0.0, delta=1e-6)

            # Test write_s4p default labels when network.port_labels is empty
            unlabelled = _ideal_uncoupled_delayed_pair(freqs, 100e-12, 105e-12, port_convention="1-3/2-4", include_labels=False)
            p_13 = Path(tmp) / "unlabelled_13.s4p"
            mv.write_s4p(unlabelled, p_13, port_convention="1-3/2-4")
            self.assertEqual(mv.read_s4p(p_13).port_labels, {1: "P_near", 2: "P_far", 3: "N_near", 4: "N_far"})

            p_12 = Path(tmp) / "unlabelled_12.s4p"
            mv.write_s4p(unlabelled, p_12, port_convention="1-2/3-4")
            self.assertEqual(mv.read_s4p(p_12).port_labels, {1: "P_near", 2: "N_near", 3: "P_far", 4: "N_far"})

            with self.assertRaises(ValueError):
                mv.write_s4p(net, p_12, freq_unit="THZ")
            with self.assertRaises(ValueError):
                mv.write_s4p(net, p_12, data_format="XY")

    def test_s4p_inline_ports_touchstone2_and_errors(self):
        # Inline !ports comment + Touchstone 2.0 keyword line
        row = " ".join(["0"] * 32)
        text = (
            "[Version] 2.0\n"
            "!ports 1 P_near 2 N_near 3 P_far 4 N_far\n"
            "# GHz S RI R 50\n"
            f"0.0 {row}\n"
            f"1.0 {row}\n"
        )
        net = mv.parse_s4p_text(text)
        self.assertEqual(net.port_labels, {1: "P_near", 2: "N_near", 3: "P_far", 4: "N_far"})
        self.assertEqual(mv.infer_port_convention_from_labels(net.port_labels), "1-2/3-4")

        # Ambiguous or incomplete labels return None
        self.assertIsNone(mv.infer_port_convention_from_labels({1: "A", 2: "B"}))
        self.assertIsNone(mv.infer_port_convention_from_labels({1: "X1", 2: "X2", 3: "X3", 4: "X4"}))
        self.assertIsNone(
            mv.infer_port_convention_from_labels({1: "P_near", 2: "P_near", 3: "N_far", 4: "N_far"})
        )

        # Parse error cases
        bad_inputs = [
            "# GHz S RI\n# MHz S RI\n0 " + row,  # duplicate option line
            "# GHz S RI R\n0 " + row,  # missing R value
            "# GHz S RI BOGUS\n0 " + row,  # unknown token
            "# GHz Y RI\n0 " + row,  # non-S parameter
            "# GHz S RI\n! empty\n",  # no numeric data
            "# GHz S RI\n0.0 1.0 2.0\n",  # not multiple of 33
            "# GHz S RI\n0.0 nan " + " ".join(["0"] * 31),  # non-finite
            f"# GHz S RI\n1.0 {row}\n1.0 {row}\n",  # non-ascending freq
            f"# GHz S RI R 0\n0.0 {row}\n",  # non-positive z0
        ]
        for bad in bad_inputs:
            with self.assertRaises(ValueError):
                mv.parse_s4p_text(bad)

        with self.assertRaises(ValueError):
            mv.Touchstone4Port(freqs_hz=[0.0, 1.0], matrices=[[[0j] * 4 for _ in range(4)]])
        with self.assertRaises(ValueError):
            mv.Touchstone4Port(freqs_hz=[], matrices=[])

    def test_port_convention_equivalence_and_mismatch_detection(self):
        freqs = [k * 100e6 for k in range(201)]  # 0..20 GHz
        net_12 = mv.synthesize_coupled_pair_s4p(
            freqs, length_p_mm=20.0, length_n_mm=21.2, port_convention="1-2/3-4"
        )
        net_13 = mv.synthesize_coupled_pair_s4p(
            freqs, length_p_mm=20.0, length_n_mm=21.2, port_convention="1-3/2-4"
        )

        a12 = mv.analyze_s4p(net_12, port_convention="1-2/3-4", rise_times_ps=(35.0, 50.0, 100.0), n_fft=8192)
        a13 = mv.analyze_s4p(net_13, port_convention="1-3/2-4", rise_times_ps=(35.0, 50.0, 100.0), n_fft=8192)

        self.assertTrue(a12["port_check"]["metadata_verified"])
        self.assertTrue(a13["port_check"]["metadata_verified"])
        self.assertAlmostEqual(a12["timing_gaussian"]["50ps"]["skew_ps"], a13["timing_gaussian"]["50ps"]["skew_ps"], places=6)
        self.assertAlmostEqual(a12["bands"]["0.1-20GHz"]["scd21_rms_db"], a13["bands"]["0.1-20GHz"]["scd21_rms_db"], places=6)
        self.assertAlmostEqual(a12["bands"]["0.1-20GHz"]["sdd11_max_db"], a13["bands"]["0.1-20GHz"]["sdd11_max_db"], places=6)
        self.assertAlmostEqual(a12["tdr"]["z_diff_max_ohm"], a13["tdr"]["z_diff_max_ohm"], places=5)

        # Metadata conflict must raise ValueError
        with self.assertRaises(ValueError):
            mv.validate_port_convention(net_12, "1-3/2-4")
        with self.assertRaises(ValueError):
            mv.validate_port_convention(net_13, "1-2/3-4")
        with self.assertRaises(ValueError):
            mv.validate_port_convention(net_12, "invalid")
        with self.assertRaises(ValueError):
            mv._mixed_mode_transform("invalid")
        with self.assertRaises(ValueError):
            mv.synthesize_coupled_pair_s4p(freqs, 20.0, 20.0, port_convention="invalid")

        # Low-frequency thru physics check must catch swapped convention even without port comments
        unlabelled_12 = _ideal_uncoupled_delayed_pair(freqs[:5], 100e-12, 105e-12, port_convention="1-2/3-4", include_labels=False)
        with self.assertRaises(ValueError):
            mv.validate_port_convention(unlabelled_12, "1-3/2-4", check_thru_physics=True)
        # Disabling thru check allows diagnostic inspection
        chk = mv.validate_port_convention(unlabelled_12, "1-3/2-4", check_thru_physics=False)
        self.assertFalse(chk["thru_physics_consistent"])


class PhysicsAndQualityChecks(unittest.TestCase):
    def test_analytical_mixed_mode_identity_and_edge_delay(self):
        # Ideal uncoupled pair with exact 8.0 ps delay skew -> |Scd21/Sdd21| == |tan(pi*f*dt)|
        freqs = [k * 50e6 for k in range(601)]  # 0..30 GHz
        net = _ideal_uncoupled_delayed_pair(freqs, tau_p_s=150e-12, tau_n_s=158e-12, atten=0.95)
        mm, _ = mv.convert_mixed_mode(net, "1-2/3-4")
        s_mm0 = mv.se_to_mm_matrix(net.matrices[100], "1-2/3-4")
        self.assertAlmostEqual(abs(s_mm0[1][0] - mm.sdd21[100]), 0.0, places=12)
        self.assertAlmostEqual(mm.z0_diff_ohm, 100.0)
        self.assertAlmostEqual(mm.z0_comm_ohm, 25.0)

        fd = mv.extract_frequency_resolved_skew(mm, probe_freqs_ghz=(2.0, 5.0, 10.0, 20.0))
        for k, val in fd.items():
            self.assertAlmostEqual(val, 8.0, places=4, msg=f"freq {k}")

        # Edge-rate extraction recovers exact 8.0 ps skew for both Gaussian and raised-cosine edges
        tg = mv.extract_edge_timing(mm, rise_times_ps=(20.0, 35.0, 50.0, 100.0), edge_shape="gaussian", n_fft=16384)
        trc = mv.extract_edge_timing(mm, rise_times_ps=(35.0, 50.0, 100.0), edge_shape="raised_cosine", n_fft=16384)
        self.assertFalse(tg["20ps"]["in_band"])  # 43.8 GHz > 30 GHz
        self.assertTrue(tg["35ps"]["in_band"])   # 25.0 GHz <= 30 GHz
        for key in ("35ps", "50ps", "100ps"):
            self.assertAlmostEqual(tg[key]["skew_ps"], 8.0, delta=0.02)
            self.assertAlmostEqual(tg[key]["t50_p_ps"], 150.0, delta=0.05)
            self.assertAlmostEqual(tg[key]["t50_n_ps"], 158.0, delta=0.05)
            self.assertAlmostEqual(trc[key]["skew_ps"], 8.0, delta=0.03)

    def test_reciprocity_and_passivity_failure_detection(self):
        freqs = [0.0, 1e9, 5e9, 10e9]
        net = mv.synthesize_coupled_pair_s4p(freqs, 20.0, 20.5)
        q_ok = mv.check_quality(net)
        self.assertTrue(q_ok["quality_pass"])
        self.assertLess(q_ok["reciprocity_max_abs_diff"], 1e-12)
        self.assertLessEqual(q_ok["passivity_max_singular_value"], 1.0)
        self.assertEqual(q_ok["passivity_violation_margin"], 0.0)

        # Break reciprocity on (1, 2) at 5 GHz
        bad_recip_mats = [[list(r) for r in m] for m in net.matrices]
        bad_recip_mats[2][0][1] += 0.05
        q_rec = mv.check_quality(mv.Touchstone4Port(freqs, bad_recip_mats), reciprocity_tol=0.01)
        self.assertFalse(q_rec["reciprocity_pass"])
        self.assertFalse(q_rec["quality_pass"])
        self.assertEqual(q_rec["reciprocity_worst_pair"], [1, 2])
        self.assertEqual(q_rec["reciprocity_worst_frequency_hz"], 5e9)

        # Break passivity by scaling by 1.06 at 10 GHz
        bad_pass_mats = [[list(r) for r in m] for m in net.matrices]
        bad_pass_mats[3] = [[1.06 * v for v in r] for r in bad_pass_mats[3]]
        q_pass = mv.check_quality(mv.Touchstone4Port(freqs, bad_pass_mats), passivity_tol=1e-6)
        self.assertFalse(q_pass["passivity_pass"])
        self.assertFalse(q_pass["quality_pass"])
        self.assertGreater(q_pass["passivity_violation_margin"], 0.01)
        self.assertEqual(q_pass["passivity_worst_frequency_hz"], 10e9)

    def test_tdr_impedance_discontinuities_and_nonuniform_grid(self):
        # Non-DC, non-uniform frequency list exercises resampling in _uniform_frequency_grid
        freqs_nu = [100e6, 200e6, 400e6] + [k * 200e6 for k in range(3, 101)]
        net_bump = mv.synthesize_coupled_pair_s4p(
            freqs_nu,
            length_p_mm=25.0,
            length_n_mm=25.0,
            z_odd_ohm=50.0,
            uncoupled_bump_mm=4.0,
            uncoupled_z_odd_ohm=62.0,
        )
        an_bump = mv.analyze_s4p(
            net_bump, rise_times_ps=(50.0,), include_raised_cosine=True, n_fft=4096
        )
        self.assertGreater(an_bump["tdr"]["z_diff_max_ohm"], 112.0)

        # Capacitive via dip drops Z_diff_min below 92 ohm
        freqs_uni = [k * 100e6 for k in range(201)]
        net_via = mv.synthesize_coupled_pair_s4p(
            freqs_uni, length_p_mm=20.0, length_n_mm=20.0, z_odd_ohm=50.0, shunt_cap_pf=0.35
        )
        mm_via, _ = mv.convert_mixed_mode(net_via)
        tdr_via = mv.extract_tdr_impedance(mm_via, rise_time_ps=35.0, n_fft=4096, window_ps=(0.0, 400.0))
        self.assertLess(tdr_via["z_diff_min_ohm"], 92.0)

        # Edge cases for _uniform_frequency_grid and _crossing_50_time_s
        with self.assertRaises(ValueError):
            mv._uniform_frequency_grid([1e9], [1.0 + 0j])
        with self.assertRaises(ValueError):
            mv._crossing_50_time_s(1e-12, [0.0] * 100, 10e-12)
        with self.assertRaises(ValueError):
            mv._crossing_50_time_s(1e-12, [1.0] * 100, 10e-12)


class ConvergenceAndRanking(unittest.TestCase):
    def test_roache_gci_monotonic_oscillatory_exact_and_errors(self):
        # Exact 2nd-order convergence: f(h) = 5.0 + 1e-3 * h^2
        levels = [(60.0, 5.0 + 1e-3 * 60.0**2), (40.0, 5.0 + 1e-3 * 40.0**2), (27.0, 5.0 + 1e-3 * 27.0**2)]
        g = mv.compute_gci(levels)
        self.assertTrue(g["monotonic"])
        self.assertEqual(g["method"], "roache_gci")
        self.assertAlmostEqual(g["observed_order"], 2.0, places=2)
        self.assertAlmostEqual(g["extrapolated"], 5.0, delta=0.05)
        b_med = mv.comparison_mesh_bound(g, levels[1][1])
        self.assertGreater(b_med, g["gci_finest"])

        # Super-convergent 4-mesh case (uses finest 3, caps order at 2.0)
        g4 = mv.compute_gci([(60.0, 4.45), (40.0, 5.16), (27.0, 4.88), (18.0, 4.84)])
        self.assertTrue(g4["monotonic"])
        self.assertEqual(g4["effective_order"], 2.0)
        self.assertLess(g4["gci_finest"], 0.1)

        # Oscillatory case -> 3x spread
        g_osc = mv.compute_gci([(60.0, 3.69), (40.0, 3.59), (27.0, 3.61)])
        self.assertFalse(g_osc["monotonic"])
        self.assertEqual(g_osc["method"], "oscillatory_3x_spread")
        self.assertAlmostEqual(g_osc["gci_finest"], 0.30, places=6)
        self.assertAlmostEqual(mv.comparison_mesh_bound(g_osc, 3.59), 0.30, places=6)

        # Identical values -> exact_match
        g_eq = mv.compute_gci([(60.0, 1.0), (40.0, 1.0), (27.0, 1.0)])
        self.assertEqual(g_eq["method"], "exact_match")
        self.assertEqual(g_eq["gci_finest"], 0.0)

        # Non-uniform ratio with r32 < r21 (10, 30, 40) where |eps32| < |eps21| yet exact 2nd-order
        nu = [(40.0, 5.0 + 1e-3 * 40.0**2), (30.0, 5.0 + 1e-3 * 30.0**2), (10.0, 5.0 + 1e-3 * 10.0**2)]
        g_nu = mv.compute_gci(nu)
        self.assertTrue(g_nu["monotonic"])
        self.assertAlmostEqual(g_nu["observed_order"], 2.0, places=5)
        self.assertAlmostEqual(g_nu["extrapolated"], 5.0, places=5)

        # Error cases
        with self.assertRaises(ValueError):
            mv.compute_gci([(40.0, 1.0), (27.0, 1.0)])
        with self.assertRaises(ValueError):
            mv.compute_gci([(0.0, 1.0), (20.0, 1.1), (40.0, 1.2)])
        with self.assertRaises(ValueError):
            mv.compute_gci([(40.0, 1.0), (40.0, 1.1), (27.0, 1.2)])

    def test_hammerstad_jensen_validation(self):
        hj = mv.hammerstad_jensen_microstrip(0.250, 0.200, 4.3)
        self.assertAlmostEqual(hj["eps_eff"], 3.1539, places=3)
        self.assertAlmostEqual(hj["z0_ohm"], 64.152, places=2)
        self.assertAlmostEqual(hj["delay_ps_per_mm"], 5.924, places=2)
        with self.assertRaises(ValueError):
            mv.hammerstad_jensen_microstrip(0.0, 0.2, 4.3)
        with self.assertRaises(ValueError):
            mv.hammerstad_jensen_microstrip(0.25, 0.2, 0.9)

    def test_synthetic_copperhead_directory_cli_and_guardrails(self):
        # Build a miniature deterministic 6-variant + 3-mesh synthetic study on disk
        freqs = [k * 100e6 for k in range(201)]  # 0..20 GHz
        # Skew lengths calibrated so A < F < C < C_far < D < B and F has highest Z_diff
        specs = {
            "A": (20.0, 20.0, 0.0, 50.0),
            "F": (20.0, 20.38, 4.0, 62.0),
            "C": (20.0, 20.62, 0.0, 50.0),
            "C_far": (20.0, 20.80, 0.0, 50.0),
            "D": (20.0, 21.02, 0.0, 50.0),
            "B": (20.0, 21.65, 0.0, 50.0),
            "F_sl": (20.0, 20.38, 0.0, 50.0),
            "C_sl": (20.0, 20.62, 0.0, 50.0),
            "D_sl": (20.0, 21.02, 0.0, 50.0),
            "B_sl": (20.0, 21.65, 0.0, 50.0),
        }
        with tempfile.TemporaryDirectory() as tmp:
            study = Path(tmp) / "study"
            for lvl in ("coarse", "medium", "fine"):
                (study / "build" / "sparams" / lvl).mkdir(parents=True)
            for name, (lp, ln, bump, zb) in specs.items():
                net = mv.synthesize_coupled_pair_s4p(
                    freqs, lp, ln, uncoupled_bump_mm=bump, uncoupled_z_odd_ohm=zb
                )
                mv.write_s4p(net, study / "build" / "sparams" / "medium" / f"{name}.s4p")
            for name in ("B", "C", "D"):
                lp, ln, bump, zb = specs[name]
                for lvl, delta in (("coarse", 0.04), ("fine", -0.008)):
                    net = mv.synthesize_coupled_pair_s4p(freqs, lp, ln + delta)
                    mv.write_s4p(net, study / "build" / "sparams" / lvl / f"{name}.s4p")

            out_json = Path(tmp) / "out" / "validation.json"
            out_md = Path(tmp) / "out" / "README.md"
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = mv.main(
                    [
                        "validate-copperhead",
                        "--study-dir",
                        str(study),
                        "--rise-times",
                        "20,35,50,100,200,300",
                        "--n-fft",
                        "4096",
                        "--out-json",
                        str(out_json),
                        "--out-md",
                        str(out_md),
                    ]
                )
            self.assertEqual(rc, 0, buf.getvalue())
            self.assertTrue(out_json.is_file())
            self.assertTrue(out_md.is_file())
            self.assertIn("microstrip ranking reproduced=True", buf.getvalue())

            # Test check-report CLI on generated report
            buf_chk = io.StringIO()
            with redirect_stdout(buf_chk):
                rc_chk = mv.main(["check-report", str(out_json)])
            self.assertEqual(rc_chk, 0, buf_chk.getvalue())

            # Test analyze-s4p CLI (stdout and --out-json)
            s4p_one = study / "build" / "sparams" / "medium" / "C.s4p"
            buf_an = io.StringIO()
            with redirect_stdout(buf_an):
                rc_an = mv.main(["analyze-s4p", str(s4p_one), "--n-fft", "4096"])
            self.assertEqual(rc_an, 0)
            self.assertIn("timing_gaussian", buf_an.getvalue())

            an_out = Path(tmp) / "c.json"
            self.assertEqual(mv.main(["analyze-s4p", str(s4p_one), "--n-fft", "4096", "--out-json", str(an_out)]), 0)
            self.assertTrue(an_out.is_file())

            # Test generate-cases CLI
            cases_out = Path(tmp) / "cases.json"
            buf_gen = io.StringIO()
            with redirect_stdout(buf_gen):
                rc_gen = mv.main(["generate-cases", "--out-json", str(cases_out), "--no-synthetic"])
            self.assertEqual(rc_gen, 0)
            suite = json.loads(cases_out.read_text(encoding="utf-8"))
            self.assertFalse(suite["hardware_calibrated"])
            self.assertTrue(suite["hardware_accuracy_claim_withheld"])
            self.assertTrue(suite["outside_astar"])
            self.assertFalse(suite["fieldcraft"]["can_solve_driven_pcb_diffpair_4port"])
            self.assertEqual(suite["fieldcraft"]["straight_pair_control_spec"]["reference_variant"], "A")

            # Test check_validation_report catches every violated guardrail
            good_report = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(mv.check_validation_report(good_report), [])

            tampered = json.loads(json.dumps(good_report))
            tampered["schema_version"] = 99
            tampered["hardware_calibrated"] = True
            tampered["hardware_accuracy_claim_withheld"] = False
            tampered["outside_astar"] = False
            tampered["all_s4p_quality_pass"] = False
            tampered["ranking_microstrip"]["skew_ranking_reproduced"] = False
            tampered["ranking_microstrip"]["mode_conversion_ranking_reproduced"] = False
            tampered["ranking_microstrip"]["all_adjacent_separated_beyond_uncertainty"] = False
            tampered["ranking_microstrip"]["surrogate_model_gate"]["hardware_calibrated"] = True
            tampered["offline_case_suite"].pop("independent_4layer_stackup")
            tampered["offline_case_suite"]["via_and_launch_cases"] = []
            tampered["offline_case_suite"]["fieldcraft"].pop("straight_pair_control_spec")
            errs = mv.check_validation_report(tampered)
            self.assertGreaterEqual(len(errs), 11)

            bad_json = Path(tmp) / "bad.json"
            bad_json.write_text(json.dumps(tampered), encoding="utf-8")
            err_buf = io.StringIO()
            with redirect_stderr(err_buf):
                rc_bad = mv.main(["check-report", str(bad_json)])
            self.assertEqual(rc_bad, 1)
            self.assertIn("FAIL:", err_buf.getvalue())

            # Error path: missing build/sparams
            with self.assertRaises(FileNotFoundError):
                mv.validate_copperhead_directory(Path(tmp) / "missing")
            (Path(tmp) / "empty_study" / "build" / "sparams").mkdir(parents=True)
            with self.assertRaises(FileNotFoundError):
                mv.validate_copperhead_directory(Path(tmp) / "empty_study")
            with self.assertRaises(ValueError):
                mv._parse_rise_times("-5,10")


class SavedSweepArtifactValidation(unittest.TestCase):
    SWEEP_DIR = ROOT / "bench" / "sweeps" / "2026-12-13_d4-meander-validation"

    def test_saved_validation_json_and_readme_invariants(self):
        json_path = self.SWEEP_DIR / "validation.json"
        md_path = self.SWEEP_DIR / "README.md"
        self.assertTrue(json_path.is_file(), f"Missing {json_path}")
        self.assertTrue(md_path.is_file(), f"Missing {md_path}")

        report = json.loads(json_path.read_text(encoding="utf-8"))
        self.assertEqual(mv.check_validation_report(report), [])

        # Confirm exact Copperhead ranking reproduction and tight cross-check agreement
        self.assertEqual(report["provenance"]["validated_s4p_count"], 30)
        self.assertEqual(report["ranking_microstrip"]["observed_skew_order"], ["A", "F", "C", "C_far", "D", "B"])
        self.assertEqual(report["ranking_microstrip"]["observed_scd21_order"], ["A", "F", "C", "C_far", "D", "B"])
        self.assertTrue(report["ranking_microstrip"]["broad_impedance_tradeoff_confirmed"])
        self.assertTrue(report["ranking_stripline"]["reproduced"])

        # Cross-check against published Copperhead results.json within tight tolerances
        cc = report["published_crosscheck"]
        self.assertGreaterEqual(len(cc), 7)
        for name in ("A", "B", "C", "C_far", "D", "F", "E"):
            self.assertLess(abs(cc[name]["skew_50ps_diff"]), 0.02, name)
            self.assertLess(abs(cc[name]["sdd11_max_db_diff"]), 0.01, name)
            self.assertLess(abs(cc[name]["scd21_rms_db_diff"]), 0.01, name)
            self.assertLess(abs(cc[name]["z_diff_max_ohm_diff"]), 0.1, name)

        # Verify 20 ps is flagged out-of-band on 30 GHz data while 35 ps is in-band
        self.assertFalse(report["medium_variants"]["B"]["timing_gaussian"]["20ps"]["in_band"])
        self.assertTrue(report["medium_variants"]["B"]["timing_gaussian"]["35ps"]["in_band"])

        # Verify independent stackup, via/launch cases, and FieldCraft control spec
        suite = report["offline_case_suite"]
        ind_stack = suite["independent_4layer_stackup"]["stackup_kicad_d1"]
        self.assertEqual(len(ind_stack["copper_layers"]), 4)
        self.assertEqual(len(ind_stack["dielectrics"]), 3)
        self.assertGreaterEqual(len(suite["via_and_launch_cases"]), 5)
        for cid, sr in suite["analytical_mtl_synthetic_sanity"].items():
            self.assertTrue(sr["quality_pass"], cid)
            self.assertTrue(sr["not_3d_full_wave_em"], cid)

        fc = suite["fieldcraft"]
        self.assertEqual(fc["latest_stable_release"]["tag"], "v0.10.1")
        self.assertFalse(fc["can_solve_driven_pcb_diffpair_4port"])
        self.assertGreaterEqual(len(fc["blockers"]), 4)
        self.assertEqual(fc["straight_pair_control_spec"]["reference_variant"], "A")

        # Verify Markdown report regenerates cleanly and states hardware claim withholding
        md_text = md_path.read_text(encoding="utf-8")
        self.assertIn("hardware accuracy claims are explicitly withheld", md_text.lower())
        self.assertIn("A < F < C < C_far < D < B", md_text)
        self.assertEqual(md_text, mv.render_markdown_report(report))


if __name__ == "__main__":
    unittest.main()
