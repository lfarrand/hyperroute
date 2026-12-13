#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline electromagnetic meander validation and four-port S-parameter analysis (Plan item 59 / Step D4).

Strictly offline: never imported or invoked from A* search.

Capabilities:
  * Touchstone 1.0/1.1 four-port (.s4p) parser and writer (RI, MA, DB; Hz..GHz).
  * Mixed-mode conversion (S_se -> S_dd, S_dc, S_cd, S_cc) supporting both
    port conventions ``1-2/3-4`` (P_near=1, N_near=2, P_far=3, N_far=4) and
    ``1-3/2-4`` (P_near=1, P_far=2, N_near=3, N_far=4), explicitly validated
    against Touchstone port metadata and low-frequency thru connectivity.
  * Physical and numerical validity checks: reciprocity, exact 4x4 passivity
    (largest singular value via complex Hermitian Jacobi), power balance, and
    Roache Grid Convergence Index (GCI) mesh-convergence uncertainty bounds.
  * Signal-integrity extraction: mode conversion (S_cd21, S_dc21), differential
    return/insertion loss (S_dd11, S_dd21), differential TDR impedance (Z_dd),
    frequency-resolved skew, and edge-rate-dependent delay and skew across
    Gaussian and raised-cosine step edges.
  * Published Copperhead meander ranking comparison with uncertainty intervals,
    surrogate-model readiness gate, and mandatory hardware-claim withholding.
  * Deterministic offline solver case specifications coupled with D1's
    KiCadStackup / DiffPairIntent schema (published microstrip/stripline,
    independent 4-layer stackup, paired-via and asymmetric pad-launch cases)
    plus the FieldCraft straight-pair control specification and blocker ledger.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import cmath
import hashlib
import json
import math
from pathlib import Path
import re
import sys
from typing import Any, Sequence

SCHEMA_VERSION = 1

C0_M_PER_S = 299_792_458.0
C0_MM_PER_PS = C0_M_PER_S * 1e-9  # 0.299792458 mm/ps

# 2 * sqrt(2) * erfinv(0.8): relates 10-90% rise time to Gaussian sigma.
GAUSSIAN_10_90_FACTOR = 2.5631031310892007

# (2 / pi) * arcsin(0.8): relates 10-90% rise time to raised-cosine ramp width T.
RAISED_COSINE_10_90_FACTOR = (2.0 / math.pi) * math.asin(0.8)

FREQ_UNIT_SCALE = {
    "HZ": 1.0,
    "KHZ": 1.0e3,
    "MHZ": 1.0e6,
    "GHZ": 1.0e9,
}

# Published Copperhead study reference provenance (no upstream licence stated;
# raw upstream files are validated out-of-tree and never vendored here).
COPPERHEAD_STUDY_REPO = "https://github.com/copperheadhq/copperhead-research"
COPPERHEAD_STUDY_COMMIT = "956fb2cbc589290783b6477a0fe05e879a86cc61"
COPPERHEAD_STUDY_SUBDIR = "diffpair-meanders"

# Published length-matched bend ranking (smallest to largest 50 ps residual skew
# and RMS |S_cd21|): straight < broad < sparse < remote < dense < untuned.
PUBLISHED_SKEW_RANKING = ["A", "F", "C", "C_far", "D", "B"]

# Canonical role names for the published study variants.
COPPERHEAD_VARIANT_ROLES = {
    "A": ("straight", "Straight coupled control pair (mean U-bend length)"),
    "B": ("untuned", "Untuned 180-degree U-bend (R=1.5 mm, pitch=0.508 mm)"),
    "F": ("broad", "Broad single-excursion trombone next to bend (N=1)"),
    "C": ("sparse", "Sparse two-excursion meander next to bend (N=2)"),
    "C_far": ("remote", "Remote two-excursion meander next to launch (N=2)"),
    "D": ("dense", "Dense four-excursion accordion next to bend (N=4)"),
    "E": ("pair_excursion", "Pair-level raised-cosine excursion control (both legs)"),
    "C_cal": ("sparse_em_sized", "EM-sized sparse meander (one correction step)"),
    "D_cal": ("dense_em_sized", "EM-sized dense accordion (one correction step)"),
    "F_cal": ("broad_em_sized", "EM-sized broad trombone (one correction step)"),
    "S_ref": ("serpentine_ref", "Straight reference for 6 mm serpentine experiment"),
    "S_loose": ("serpentine_loose", "6 mm serpentine with 1.00 mm (5h) fold spacing"),
    "S_tight": ("serpentine_tight", "6 mm serpentine with 0.15 mm fold spacing"),
    "B_sl": ("untuned_stripline", "Untuned U-bend in homogeneous stripline (0.70 mm)"),
    "C_sl": ("sparse_stripline", "Sparse meander in homogeneous stripline"),
    "D_sl": ("dense_stripline", "Dense accordion in homogeneous stripline"),
    "F_sl": ("broad_stripline", "Broad trombone in homogeneous stripline"),
}

COPPERHEAD_ADDED_LENGTH_MM = {
    "C": 1.5959088119426248,
    "C_far": 1.5959088119426248,
    "D": 1.5959088119426248,
    "F": 1.5959088119426248,
    "C_cal": 2.2132,
    "D_cal": 2.4835,
    "F_cal": 1.9905,
    "S_loose": 6.0,
    "S_tight": 6.0,
    "C_sl": 1.5959088119426248,
    "D_sl": 1.5959088119426248,
    "F_sl": 1.5959088119426248,
}

# Mesh finest-cell sizes (um) in the published study.
COPPERHEAD_MESH_UM = {
    "coarse": 60.0,
    "medium": 40.0,
    "fine": 27.0,
    "xfine": 18.0,
}

# Variant -> converged family whose medium bound is borrowed when not directly
# solved on three or more meshes (matches Copperhead Section "Verification").
COPPERHEAD_BORROWED_BOUND_MAP = {
    "A": "B",
    "E": "B",
    "C_far": "C",
    "F": "C",
    "C_cal": "C",
    "F_cal": "C",
    "D_cal": "D",
}

HARDWARE_DISCLAIMER = (
    "All S-parameters, skews, mode-conversion levels, impedances, and rankings in "
    "this report are simulated or analytical. No test coupon has been fabricated or "
    "measured on a calibrated VNA with IEEE Std 370 fixture de-embedding; hardware "
    "accuracy claims are explicitly withheld."
)

# ---------------------------------------------------------------------------
# Pure-Python linear algebra & FFT helpers (deterministic across platforms)
# ---------------------------------------------------------------------------


def matmul_4x4(a: Sequence[Sequence[complex]], b: Sequence[Sequence[complex]]) -> list[list[complex]]:
    """Multiply two 4x4 complex matrices."""
    out = [[0j] * 4 for _ in range(4)]
    for i in range(4):
        ai0, ai1, ai2, ai3 = a[i]
        for j in range(4):
            out[i][j] = ai0 * b[0][j] + ai1 * b[1][j] + ai2 * b[2][j] + ai3 * b[3][j]
    return out


def hermitian_gram_4x4(s: Sequence[Sequence[complex]]) -> list[list[complex]]:
    """Compute H = S^H S (4x4 Hermitian positive semi-definite matrix)."""
    h = [[0j] * 4 for _ in range(4)]
    for i in range(4):
        for j in range(i, 4):
            acc = 0j
            for k in range(4):
                acc += s[k][i].conjugate() * s[k][j]
            if i == j:
                h[i][i] = complex(acc.real, 0.0)
            else:
                h[i][j] = acc
                h[j][i] = acc.conjugate()
    return h


def hermitian_4x4_eigenvalues(h_in: Sequence[Sequence[complex]], max_sweeps: int = 30) -> list[float]:
    """Compute all eigenvalues of a 4x4 Hermitian matrix via Jacobi rotations."""
    a = [list(row) for row in h_in]
    scale = max(abs(a[i][j]) for i in range(4) for j in range(4))
    if scale == 0.0:
        return [0.0, 0.0, 0.0, 0.0]
    tol = 1e-14 * scale
    for _ in range(max_sweeps):
        max_off = 0.0
        for p in range(3):
            for q in range(p + 1, 4):
                apq = a[p][q]
                mag = abs(apq)
                if mag > max_off:
                    max_off = mag
                if mag <= tol:
                    continue
                # Phase factor so e^{-j*phi} * apq = |apq| (real positive).
                phase = apq / mag
                phase_conj = phase.conjugate()
                app = a[p][p].real
                aqq = a[q][q].real
                tau = (aqq - app) / (2.0 * mag)
                if tau >= 0.0:
                    t = 1.0 / (tau + math.hypot(1.0, tau))
                else:
                    t = -1.0 / (-tau + math.hypot(1.0, tau))
                c = 1.0 / math.hypot(1.0, t)
                s = t * c
                # Unitary Givens rotation U on (p, q):
                # U = [[c, s*phase], [-s*phase_conj, c]]
                # A' = U^H A U
                sp = s * phase
                sc = s * phase_conj
                for k in range(4):
                    if k == p or k == q:
                        continue
                    akp = a[k][p]
                    akq = a[k][q]
                    new_kp = c * akp - sc * akq
                    new_kq = sp * akp + c * akq
                    a[k][p] = new_kp
                    a[p][k] = new_kp.conjugate()
                    a[k][q] = new_kq
                    a[q][k] = new_kq.conjugate()
                a[p][p] = complex(app - t * mag, 0.0)
                a[q][q] = complex(aqq + t * mag, 0.0)
                a[p][q] = 0j
                a[q][p] = 0j
        if max_off <= tol:
            break
    return sorted(a[i][i].real for i in range(4))


def max_singular_value_4x4(s: Sequence[Sequence[complex]]) -> float:
    """Return sigma_max(S) = sqrt(lambda_max(S^H S)) for a 4x4 complex matrix."""
    eigs = hermitian_4x4_eigenvalues(hermitian_gram_4x4(s))
    return math.sqrt(max(0.0, eigs[-1]))


def fft_radix2(buf: Sequence[complex], inverse: bool = False) -> list[complex]:
    """Iterative radix-2 Cooley-Tukey FFT / IFFT (power-of-two length)."""
    n = len(buf)
    if n == 0 or (n & (n - 1)) != 0:
        raise ValueError(f"FFT length must be a positive power of two, got {n}")
    a = [complex(v) for v in buf]
    j = 0
    for i in range(1, n):
        bit = n >> 1
        while j & bit:
            j ^= bit
            bit >>= 1
        j ^= bit
        if i < j:
            a[i], a[j] = a[j], a[i]
    length = 2
    sign = 2.0 * math.pi if inverse else -2.0 * math.pi
    while length <= n:
        half = length >> 1
        ang = sign / length
        wlen = complex(math.cos(ang), math.sin(ang))
        for i in range(0, n, length):
            w = 1.0 + 0.0j
            for k in range(half):
                u = a[i + k]
                v = a[i + k + half] * w
                a[i + k] = u + v
                a[i + k + half] = u - v
                w *= wlen
        length <<= 1
    if inverse:
        inv_n = 1.0 / n
        for i in range(n):
            a[i] *= inv_n
    return a


def irfft_from_positive_spectrum(pos_spec: Sequence[complex], n_fft: int) -> list[float]:
    """Real inverse FFT from positive-frequency spectrum bins (0 .. N/2)."""
    if n_fft <= 0 or (n_fft & (n_fft - 1)) != 0:
        raise ValueError(f"n_fft must be a positive power of two, got {n_fft}")
    buf = [0j] * n_fft
    m = len(pos_spec)
    if m == 0:
        return [0.0] * n_fft
    buf[0] = complex(pos_spec[0].real, 0.0)
    half = n_fft // 2
    limit = min(m, half)
    for k in range(1, limit):
        val = pos_spec[k]
        buf[k] = val
        buf[n_fft - k] = val.conjugate()
    if m > half:
        buf[half] = complex(pos_spec[half].real, 0.0)
    out = fft_radix2(buf, inverse=True)
    return [v.real for v in out]


def edge_filter_spectrum(freqs_hz: Sequence[float], rise_time_s: float, shape: str = "gaussian") -> list[float]:
    """Return impulse spectrum G(f) for a unit step edge with 10-90% rise time ``rise_time_s``.

    Supported shapes:
      * ``gaussian``: G(f) = exp(-2 * (pi * f * sigma)^2), sigma = t_r / 2.563103131.
      * ``raised_cosine``: cosine impulse on [-T/2, T/2] with T = t_r / ((2/pi)*asin(0.8)),
        G(f) = cos(pi * f * T) / (1 - (2 * f * T)^2), continuous limit pi/4 at 2*f*T = 1.
    """
    if rise_time_s <= 0.0:
        raise ValueError(f"rise_time_s must be positive, got {rise_time_s}")
    if shape == "gaussian":
        sigma = rise_time_s / GAUSSIAN_10_90_FACTOR
        c = -2.0 * (math.pi * sigma) ** 2
        return [math.exp(c * (f * f)) for f in freqs_hz]
    if shape == "raised_cosine":
        width_t = rise_time_s / RAISED_COSINE_10_90_FACTOR
        out = []
        for f in freqs_hz:
            x = 2.0 * f * width_t
            if abs(abs(x) - 1.0) < 1e-9:
                out.append(math.pi / 4.0)
            else:
                out.append(math.cos(math.pi * f * width_t) / (1.0 - x * x))
        return out
    raise ValueError(f"Unsupported edge shape {shape!r}; expected 'gaussian' or 'raised_cosine'")


# ---------------------------------------------------------------------------
# Touchstone 4-port (.s4p) I/O and port-convention validation
# ---------------------------------------------------------------------------


@dataclass
class Touchstone4Port:
    """Four-port S-parameter network loaded from a Touchstone .s4p file."""

    freqs_hz: list[float]
    matrices: list[list[list[complex]]]  # [freq_idx][row][col]
    z0_ohm: float = 50.0
    freq_unit: str = "HZ"
    data_format: str = "RI"
    comments: list[str] = field(default_factory=list)
    port_labels: dict[int, str] = field(default_factory=dict)
    source_path: str = ""

    def __post_init__(self) -> None:
        if len(self.freqs_hz) != len(self.matrices):
            raise ValueError("freqs_hz and matrices must have equal length")
        if not self.freqs_hz:
            raise ValueError("Touchstone4Port must contain at least one frequency point")
        for i in range(1, len(self.freqs_hz)):
            if not (self.freqs_hz[i] > self.freqs_hz[i - 1]):
                raise ValueError(
                    f"Frequencies must be strictly ascending: {self.freqs_hz[i - 1]} -> {self.freqs_hz[i]}"
                )
        if self.z0_ohm <= 0.0:
            raise ValueError(f"Reference impedance z0_ohm must be positive, got {self.z0_ohm}")


def _extract_port_labels(comments: Sequence[str]) -> dict[int, str]:
    """Parse standard Touchstone port label comments if present."""
    labels: dict[int, str] = {}
    re_bracket = re.compile(r"port\s*\[\s*([1-4])\s*\]\s*[:=]\s*([A-Za-z0-9_+\-]+)", re.IGNORECASE)
    re_inline = re.compile(r"ports?\s+1\s+(\S+)\s+2\s+(\S+)\s+3\s+(\S+)\s+4\s+(\S+)", re.IGNORECASE)
    for line in comments:
        m = re_bracket.search(line)
        if m:
            labels[int(m.group(1))] = m.group(2).rstrip(";,")
            continue
        m2 = re_inline.search(line)
        if m2 and not labels:
            for idx in range(1, 5):
                labels[idx] = m2.group(idx).rstrip(";,")
    return labels


def parse_s4p_text(text: str, source_path: str = "") -> Touchstone4Port:
    """Parse Touchstone 1.0/1.1 four-port (.s4p) text into a Touchstone4Port."""
    unit = "GHZ"
    param = "S"
    fmt = "MA"
    z0 = 50.0
    comments: list[str] = []
    tokens: list[str] = []
    option_seen = False

    for raw_line in text.splitlines():
        if "!" in raw_line:
            data_part, comment_part = raw_line.split("!", 1)
            comments.append(comment_part.strip())
        else:
            data_part = raw_line
        stripped = data_part.strip()
        if not stripped:
            continue
        if stripped.startswith("["):
            # Touchstone 2.0 keyword line (e.g. [Version], [Number of Ports]); skip safely.
            continue
        if stripped.startswith("#"):
            if option_seen:
                raise ValueError("Multiple Touchstone option lines ('#') found")
            option_seen = True
            parts = stripped[1:].upper().split()
            i = 0
            while i < len(parts):
                tok = parts[i]
                if tok in FREQ_UNIT_SCALE:
                    unit = tok
                elif tok in ("S", "Y", "Z", "H", "G"):
                    param = tok
                elif tok in ("RI", "MA", "DB"):
                    fmt = tok
                elif tok == "R":
                    if i + 1 >= len(parts):
                        raise ValueError("Touchstone option 'R' requires a reference impedance value")
                    z0 = float(parts[i + 1])
                    i += 1
                else:
                    raise ValueError(f"Unrecognized Touchstone option token: {tok!r}")
                i += 1
            if param != "S":
                raise ValueError(f"Only S-parameters are supported, got parameter type {param!r}")
            continue
        tokens.extend(stripped.split())

    if not tokens:
        raise ValueError("Touchstone file contains no numerical S-parameter data")
    if len(tokens) % 33 != 0:
        raise ValueError(
            f"4-port Touchstone data requires 33 values per frequency point; got {len(tokens)} tokens"
        )

    vals: list[float] = []
    for tok in tokens:
        v = float(tok)
        if not math.isfinite(v):
            raise ValueError(f"Non-finite value in Touchstone data: {tok!r}")
        vals.append(v)

    scale = FREQ_UNIT_SCALE[unit]
    freqs: list[float] = []
    matrices: list[list[list[complex]]] = []
    for base in range(0, len(vals), 33):
        freqs.append(vals[base] * scale)
        mat = [[0j] * 4 for _ in range(4)]
        idx = base + 1
        for r in range(4):
            for c in range(4):
                a, b = vals[idx], vals[idx + 1]
                idx += 2
                if fmt == "RI":
                    mat[r][c] = complex(a, b)
                elif fmt == "MA":
                    mat[r][c] = a * cmath.exp(1j * math.radians(b))
                else:
                    mat[r][c] = (10.0 ** (a / 20.0)) * cmath.exp(1j * math.radians(b))
        matrices.append(mat)

    return Touchstone4Port(
        freqs_hz=freqs,
        matrices=matrices,
        z0_ohm=z0,
        freq_unit=unit,
        data_format=fmt,
        comments=comments,
        port_labels=_extract_port_labels(comments),
        source_path=source_path,
    )


def read_s4p(path: str | Path) -> Touchstone4Port:
    """Read a four-port Touchstone .s4p file from disk."""
    p = Path(path)
    return parse_s4p_text(p.read_text(encoding="utf-8"), source_path=str(p))


def write_s4p(
    network: Touchstone4Port,
    path: str | Path,
    freq_unit: str = "HZ",
    data_format: str = "RI",
    port_convention: str | None = None,
) -> None:
    """Write a Touchstone4Port to a standard Touchstone 1.1 .s4p file."""
    unit_u = freq_unit.upper()
    fmt_u = data_format.upper()
    if unit_u not in FREQ_UNIT_SCALE:
        raise ValueError(f"Unsupported frequency unit {freq_unit!r}")
    if fmt_u not in ("RI", "MA", "DB"):
        raise ValueError(f"Unsupported Touchstone format {data_format!r}")
    scale = FREQ_UNIT_SCALE[unit_u]
    lines: list[str] = []
    for c in network.comments:
        lines.append(f"! {c}")
    if port_convention == "1-2/3-4" and not network.port_labels:
        labels = {1: "P_near", 2: "N_near", 3: "P_far", 4: "N_far"}
    elif port_convention == "1-3/2-4" and not network.port_labels:
        labels = {1: "P_near", 2: "P_far", 3: "N_near", 4: "N_far"}
    else:
        labels = network.port_labels
    lines.append(f"# {unit_u} S {fmt_u} R {network.z0_ohm:.6g}")
    for port_idx in sorted(labels):
        lines.append(f"! Port[{port_idx}] = {labels[port_idx]}")
    for f_hz, mat in zip(network.freqs_hz, network.matrices):
        f_out = f_hz / scale
        for r in range(4):
            row_strs: list[str] = [f"{f_out:.12g}"] if r == 0 else [""]
            for c in range(4):
                z = mat[r][c]
                if fmt_u == "RI":
                    row_strs.append(f"{z.real:.12g} {z.imag:.12g}")
                elif fmt_u == "MA":
                    row_strs.append(f"{abs(z):.12g} {math.degrees(cmath.phase(z)):.12g}")
                else:
                    mag = max(abs(z), 1e-30)
                    row_strs.append(f"{20.0 * math.log10(mag):.12g} {math.degrees(cmath.phase(z)):.12g}")
            lines.append(" ".join(row_strs))
    Path(path).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def infer_port_convention_from_labels(port_labels: dict[int, str]) -> str | None:
    """Infer '1-2/3-4' or '1-3/2-4' from Touchstone port label metadata if unambiguous."""
    if len(port_labels) < 4:
        return None
    norm = {k: v.lower() for k, v in port_labels.items()}

    def classify(lbl: str) -> tuple[str | None, str | None]:
        pol = None
        if re.search(r"(^|[_\-])p($|[_\-]|os|lus|\+)", lbl) or lbl.endswith("+"):
            pol = "P"
        elif re.search(r"(^|[_\-])n($|[_\-]|eg|\-)", lbl) or lbl.endswith("-"):
            pol = "N"
        end = None
        if any(tok in lbl for tok in ("near", "in", "src", "tx", "left", "1")):
            end = "near"
        elif any(tok in lbl for tok in ("far", "out", "load", "rx", "right", "2")):
            end = "far"
        return pol, end

    parsed = {k: classify(norm[k]) for k in (1, 2, 3, 4)}
    if any(p is None or e is None for p, e in parsed.values()):
        return None
    if (
        parsed[1] == ("P", "near")
        and parsed[2] == ("N", "near")
        and parsed[3] == ("P", "far")
        and parsed[4] == ("N", "far")
    ):
        return "1-2/3-4"
    if (
        parsed[1] == ("P", "near")
        and parsed[2] == ("P", "far")
        and parsed[3] == ("N", "near")
        and parsed[4] == ("N", "far")
    ):
        return "1-3/2-4"
    return None


def validate_port_convention(
    network: Touchstone4Port,
    port_convention: str,
    check_thru_physics: bool = True,
) -> dict[str, Any]:
    """Validate declared port numbering convention against metadata and low-frequency thru paths.

    Conventions:
      * ``1-2/3-4``: Port 1 = P_near, 2 = N_near, 3 = P_far, 4 = N_far (thru: 1-3, 2-4).
      * ``1-3/2-4``: Port 1 = P_near, 2 = P_far, 3 = N_near, 4 = N_far (thru: 1-2, 3-4).
    """
    if port_convention not in ("1-2/3-4", "1-3/2-4"):
        raise ValueError(f"Unsupported port_convention {port_convention!r}; expected '1-2/3-4' or '1-3/2-4'")

    inferred = infer_port_convention_from_labels(network.port_labels)
    if inferred is not None and inferred != port_convention:
        raise ValueError(
            f"Port convention mismatch: requested {port_convention!r}, but Touchstone port "
            f"metadata {network.port_labels} declares {inferred!r}"
        )

    # Low-frequency thru sanity check at the lowest non-zero (or DC) sample.
    low_mat = network.matrices[0]
    thru_12_34 = 0.5 * (abs(low_mat[2][0]) + abs(low_mat[3][1]))  # |S31|, |S42|
    thru_13_24 = 0.5 * (abs(low_mat[1][0]) + abs(low_mat[3][2]))  # |S21|, |S43|
    expected_thru = thru_12_34 if port_convention == "1-2/3-4" else thru_13_24
    alternate_thru = thru_13_24 if port_convention == "1-2/3-4" else thru_12_34

    thru_consistent = expected_thru >= alternate_thru
    if check_thru_physics and alternate_thru > max(0.3, 2.0 * expected_thru):
        alt_conv = "1-3/2-4" if port_convention == "1-2/3-4" else "1-2/3-4"
        raise ValueError(
            f"Port convention {port_convention!r} conflicts with low-frequency thru magnitudes "
            f"(expected thru={expected_thru:.4f}, alternate {alt_conv} thru={alternate_thru:.4f})"
        )

    return {
        "declared_convention": port_convention,
        "metadata_convention": inferred,
        "metadata_verified": inferred == port_convention,
        "low_freq_expected_thru_mag": expected_thru,
        "low_freq_alternate_thru_mag": alternate_thru,
        "thru_physics_consistent": thru_consistent,
    }


# ---------------------------------------------------------------------------
# Mixed-mode conversion & physical quality checks
# ---------------------------------------------------------------------------


def _mixed_mode_transform(port_convention: str) -> list[list[complex]]:
    """Return orthogonal 4x4 transformation M mapping S_se -> S_mm = M S_se M^T.

    Rows of M are ordered [d_near, d_far, c_near, c_far].
    """
    inv_sqrt2 = 1.0 / math.sqrt(2.0)
    if port_convention == "1-2/3-4":
        # 1=P_near, 2=N_near, 3=P_far, 4=N_far
        return [
            [inv_sqrt2, -inv_sqrt2, 0.0, 0.0],
            [0.0, 0.0, inv_sqrt2, -inv_sqrt2],
            [inv_sqrt2, inv_sqrt2, 0.0, 0.0],
            [0.0, 0.0, inv_sqrt2, inv_sqrt2],
        ]
    if port_convention == "1-3/2-4":
        # 1=P_near, 2=P_far, 3=N_near, 4=N_far
        return [
            [inv_sqrt2, 0.0, -inv_sqrt2, 0.0],
            [0.0, inv_sqrt2, 0.0, -inv_sqrt2],
            [inv_sqrt2, 0.0, inv_sqrt2, 0.0],
            [0.0, inv_sqrt2, 0.0, inv_sqrt2],
        ]
    raise ValueError(f"Unsupported port_convention {port_convention!r}")


def se_to_mm_matrix(s_se: Sequence[Sequence[complex]], port_convention: str = "1-2/3-4") -> list[list[complex]]:
    """Convert one 4x4 single-ended S-matrix to mixed-mode [d1, d2, c1, c2] order."""
    m = _mixed_mode_transform(port_convention)
    mt = [[m[j][i] for j in range(4)] for i in range(4)]
    return matmul_4x4(matmul_4x4(m, s_se), mt)


@dataclass
class MixedModeNetwork:
    """Four-port mixed-mode S-parameters ordered [d1, d2, c1, c2]."""

    freqs_hz: list[float]
    z0_single_ohm: float
    port_convention: str
    sdd11: list[complex]
    sdd12: list[complex]
    sdd21: list[complex]
    sdd22: list[complex]
    sdc11: list[complex]
    sdc12: list[complex]
    sdc21: list[complex]
    sdc22: list[complex]
    scd11: list[complex]
    scd12: list[complex]
    scd21: list[complex]
    scd22: list[complex]
    scc11: list[complex]
    scc12: list[complex]
    scc21: list[complex]
    scc22: list[complex]
    hp_diff_drive: list[complex]  # Far-end P response to (+1V P, -1V N) behind Z0
    hn_diff_drive: list[complex]  # Far-end N response to (+1V P, -1V N) behind Z0

    @property
    def z0_diff_ohm(self) -> float:
        return 2.0 * self.z0_single_ohm

    @property
    def z0_comm_ohm(self) -> float:
        return 0.5 * self.z0_single_ohm


def convert_mixed_mode(
    network: Touchstone4Port,
    port_convention: str = "1-2/3-4",
    check_thru_physics: bool = True,
) -> tuple[MixedModeNetwork, dict[str, Any]]:
    """Validate port convention and convert a Touchstone4Port into mixed-mode S-parameters."""
    port_check = validate_port_convention(network, port_convention, check_thru_physics=check_thru_physics)
    m = _mixed_mode_transform(port_convention)
    mt = [[m[j][i] for j in range(4)] for i in range(4)]

    if port_convention == "1-2/3-4":
        p_near, n_near, p_far, n_far = 0, 1, 2, 3
    else:
        p_near, p_far, n_near, n_far = 0, 1, 2, 3

    cols: dict[str, list[complex]] = {
        k: []
        for k in (
            "sdd11", "sdd12", "sdd21", "sdd22",
            "sdc11", "sdc12", "sdc21", "sdc22",
            "scd11", "scd12", "scd21", "scd22",
            "scc11", "scc12", "scc21", "scc22",
            "hp_diff_drive", "hn_diff_drive",
        )
    }
    for s in network.matrices:
        smm = matmul_4x4(matmul_4x4(m, s), mt)
        cols["sdd11"].append(smm[0][0])
        cols["sdd12"].append(smm[0][1])
        cols["sdd21"].append(smm[1][0])
        cols["sdd22"].append(smm[1][1])
        cols["sdc11"].append(smm[0][2])
        cols["sdc12"].append(smm[0][3])
        cols["sdc21"].append(smm[1][2])
        cols["sdc22"].append(smm[1][3])
        cols["scd11"].append(smm[2][0])
        cols["scd12"].append(smm[2][1])
        cols["scd21"].append(smm[3][0])
        cols["scd22"].append(smm[3][1])
        cols["scc11"].append(smm[2][2])
        cols["scc12"].append(smm[2][3])
        cols["scc21"].append(smm[3][2])
        cols["scc22"].append(smm[3][3])
        # Matched Z0 source (+1V open-circuit on P_near, -1V on N_near) into matched Z0 loads:
        cols["hp_diff_drive"].append(0.5 * (s[p_far][p_near] - s[p_far][n_near]))
        cols["hn_diff_drive"].append(0.5 * (s[n_far][p_near] - s[n_far][n_near]))

    mm = MixedModeNetwork(
        freqs_hz=list(network.freqs_hz),
        z0_single_ohm=network.z0_ohm,
        port_convention=port_convention,
        **cols,
    )
    return mm, port_check


def check_quality(
    network: Touchstone4Port,
    reciprocity_tol: float = 0.01,
    passivity_tol: float = 1e-6,
) -> dict[str, Any]:
    """Check reciprocity (max |S_ij - S_ji|) and passivity (max sigma_max(S)) across all frequencies."""
    max_recip = 0.0
    recip_freq = network.freqs_hz[0]
    recip_pair = [1, 2]

    max_sigma = 0.0
    sigma_freq = network.freqs_hz[0]
    min_power_balance = float("inf")
    power_freq = network.freqs_hz[0]

    for f_hz, mat in zip(network.freqs_hz, network.matrices):
        for i in range(4):
            col_energy = 0.0
            for j in range(4):
                col_energy += abs(mat[j][i]) ** 2
                if j > i:
                    diff = abs(mat[i][j] - mat[j][i])
                    if diff > max_recip:
                        max_recip = diff
                        recip_freq = f_hz
                        recip_pair = [i + 1, j + 1]
            balance = 1.0 - col_energy
            if balance < min_power_balance:
                min_power_balance = balance
                power_freq = f_hz

        sig = max_singular_value_4x4(mat)
        if sig > max_sigma:
            max_sigma = sig
            sigma_freq = f_hz

    passivity_violation_margin = max(0.0, max_sigma - 1.0)
    return {
        "n_frequencies": len(network.freqs_hz),
        "f_min_hz": network.freqs_hz[0],
        "f_max_hz": network.freqs_hz[-1],
        "reciprocity_max_abs_diff": max_recip,
        "reciprocity_worst_frequency_hz": recip_freq,
        "reciprocity_worst_pair": recip_pair,
        "reciprocity_tol": reciprocity_tol,
        "reciprocity_pass": max_recip <= reciprocity_tol,
        "passivity_max_singular_value": max_sigma,
        "passivity_worst_frequency_hz": sigma_freq,
        "passivity_margin_from_unity": max_sigma - 1.0,
        "passivity_violation_margin": passivity_violation_margin,
        "passivity_tol": passivity_tol,
        "passivity_pass": max_sigma <= 1.0 + passivity_tol,
        "power_balance_min": min_power_balance,
        "power_balance_worst_frequency_hz": power_freq,
        "quality_pass": (max_recip <= reciprocity_tol) and (max_sigma <= 1.0 + passivity_tol),
    }


# ---------------------------------------------------------------------------
# Frequency-domain, edge-rate-dependent delay, skew, and TDR extraction
# ---------------------------------------------------------------------------


def _to_db(mag: float, floor: float = 1e-15) -> float:
    return 20.0 * math.log10(max(mag, floor))


def extract_band_metrics(
    mm: MixedModeNetwork,
    bands_ghz: Sequence[tuple[float, float]] = ((0.1, 10.0), (0.1, 20.0)),
) -> dict[str, dict[str, float]]:
    """Compute differential return loss, insertion loss, and mode conversion per frequency band."""
    out: dict[str, dict[str, float]] = {}
    for f_lo_ghz, f_hi_ghz in bands_ghz:
        f_lo = f_lo_ghz * 1e9
        f_hi = f_hi_ghz * 1e9
        indices = [i for i, f in enumerate(mm.freqs_hz) if f_lo <= f <= f_hi]
        label = f"{f_lo_ghz:g}-{f_hi_ghz:g}GHz"
        if not indices:
            continue
        sdd11_mags = [abs(mm.sdd11[i]) for i in indices]
        sdd22_mags = [abs(mm.sdd22[i]) for i in indices]
        sdd21_mags = [abs(mm.sdd21[i]) for i in indices]
        scd21_mags = [abs(mm.scd21[i]) for i in indices]
        sdc21_mags = [abs(mm.sdc21[i]) for i in indices]
        scd11_mags = [abs(mm.scd11[i]) for i in indices]

        sdd11_worst_idx = indices[max(range(len(indices)), key=lambda k: sdd11_mags[k])]
        scd21_worst_idx = indices[max(range(len(indices)), key=lambda k: scd21_mags[k])]
        n = len(indices)
        scd21_rms = math.sqrt(sum(v * v for v in scd21_mags) / n)
        sdc21_rms = math.sqrt(sum(v * v for v in sdc21_mags) / n)

        out[label] = {
            "sdd11_max_db": _to_db(max(sdd11_mags)),
            "sdd11_worst_freq_ghz": mm.freqs_hz[sdd11_worst_idx] * 1e-9,
            "sdd22_max_db": _to_db(max(sdd22_mags)),
            "sdd21_min_db": _to_db(min(sdd21_mags)),
            "scd21_max_db": _to_db(max(scd21_mags)),
            "scd21_worst_freq_ghz": mm.freqs_hz[scd21_worst_idx] * 1e-9,
            "scd21_rms_db": _to_db(scd21_rms),
            "sdc21_max_db": _to_db(max(sdc21_mags)),
            "sdc21_rms_db": _to_db(sdc21_rms),
            "scd11_max_db": _to_db(max(scd11_mags)),
        }
    return out


def extract_frequency_resolved_skew(
    mm: MixedModeNetwork,
    probe_freqs_ghz: Sequence[float] = (2.0, 5.0, 10.0, 15.0, 20.0, 25.0),
) -> dict[str, float]:
    """Invert |S_cd21 / S_dd21| = |tan(pi * f * delta_tau)| at probe frequencies (ps)."""
    out: dict[str, float] = {}
    f_min = mm.freqs_hz[0]
    f_max = mm.freqs_hz[-1]
    for f_ghz in probe_freqs_ghz:
        target_hz = f_ghz * 1e9
        if target_hz < f_min or target_hz > f_max or target_hz <= 0.0:
            continue
        idx = min(range(len(mm.freqs_hz)), key=lambda i: abs(mm.freqs_hz[i] - target_hz))
        f_hz = mm.freqs_hz[idx]
        if f_hz <= 0.0:
            continue
        denom = abs(mm.sdd21[idx])
        if denom < 1e-12:
            continue
        ratio = abs(mm.scd21[idx]) / denom
        tau_s = math.atan(ratio) / (math.pi * f_hz)
        out[f"{f_ghz:g}GHz"] = tau_s * 1e12
    return out


def _uniform_frequency_grid(freqs_hz: Sequence[float], spectrum: Sequence[complex]) -> tuple[float, list[complex]]:
    """Resample (or pass through) a complex frequency response onto a uniform 0..f_max grid."""
    if len(freqs_hz) < 2:
        raise ValueError("Need at least two frequency points for time-domain transform")
    # Check if already uniform starting at 0 Hz.
    df0 = freqs_hz[1] - freqs_hz[0]
    is_uniform_dc = abs(freqs_hz[0]) <= 1e-6 * df0 and all(
        abs((freqs_hz[i] - freqs_hz[i - 1]) - df0) <= 1e-5 * df0 for i in range(2, len(freqs_hz))
    )
    if is_uniform_dc:
        return df0, list(spectrum)

    # Otherwise interpolate onto uniform grid from 0 Hz with spacing df = min positive step.
    steps = [freqs_hz[i] - freqs_hz[i - 1] for i in range(1, len(freqs_hz))]
    df = min(steps)
    n_bins = int(round(freqs_hz[-1] / df)) + 1
    out: list[complex] = []
    j = 0
    for k in range(n_bins):
        f = k * df
        if f <= freqs_hz[0]:
            # Extrapolate DC as real part of lowest frequency sample.
            out.append(complex(spectrum[0].real, 0.0) if k == 0 else spectrum[0])
            continue
        while j + 1 < len(freqs_hz) and freqs_hz[j + 1] < f:
            j += 1
        if j + 1 >= len(freqs_hz):
            out.append(spectrum[-1])
        else:
            t = (f - freqs_hz[j]) / (freqs_hz[j + 1] - freqs_hz[j])
            out.append(spectrum[j] * (1.0 - t) + spectrum[j + 1] * t)
    return df, out


def _step_response(
    freqs_hz: Sequence[float],
    spectrum: Sequence[complex],
    rise_time_s: float,
    edge_shape: str = "gaussian",
    n_fft: int = 32768,
    t0_s: float | None = None,
) -> tuple[float, list[float], float]:
    """Compute time-domain step response via shifted impulse IFFT and trapezoidal integration."""
    df, uni_spec = _uniform_frequency_grid(freqs_hz, spectrum)
    min_fft = 1
    while min_fft < 2 * len(uni_spec):
        min_fft <<= 1
    n_fft_eff = max(n_fft, min_fft)
    total_time = 1.0 / df
    if t0_s is None:
        t0_s = min(0.2 * total_time, max(2.0e-9, 8.0 * rise_time_s))

    uni_freqs = [k * df for k in range(len(uni_spec))]
    filt = edge_filter_spectrum(uni_freqs, rise_time_s, shape=edge_shape)
    pos = [
        h * g * cmath.exp(-2j * math.pi * f * t0_s)
        for f, h, g in zip(uni_freqs, uni_spec, filt)
    ]
    imp = irfft_from_positive_spectrum(pos, n_fft_eff)
    # Trapezoidal integration removes the dt/2 sample-shift bias of Riemann summation.
    y = [0.0] * n_fft_eff
    acc = 0.5 * imp[0]
    y[0] = acc
    for i in range(1, n_fft_eff):
        acc += 0.5 * (imp[i - 1] + imp[i])
        y[i] = acc
    dt = 1.0 / (n_fft_eff * df)
    return dt, y, t0_s


def _crossing_50_time_s(
    dt: float,
    y: Sequence[float],
    t0_s: float,
    settle_window_s: float = 4.0e-9,
) -> tuple[float, float]:
    """Find the 50% crossing time relative to t0_s and the settled final value."""
    n = len(y)
    i_end = min(n - 1, max(2, int(round((t0_s + settle_window_s) / dt))))
    y_final = y[i_end]
    if abs(y_final) < 1e-12:
        raise ValueError("Step response settled near zero; cannot extract 50% crossing")
    target = 0.5 * y_final
    sign = 1.0 if y_final > 0.0 else -1.0
    for i in range(1, i_end + 1):
        prev_v = sign * y[i - 1]
        curr_v = sign * y[i]
        if prev_v < sign * target <= curr_v:
            denom = y[i] - y[i - 1]
            frac = 0.0 if denom == 0.0 else (target - y[i - 1]) / denom
            return (i - 1 + frac) * dt - t0_s, y_final
    raise ValueError("50% crossing not found within step-response window")


def extract_edge_timing(
    mm: MixedModeNetwork,
    rise_times_ps: Sequence[float] = (20.0, 35.0, 50.0, 100.0, 200.0, 300.0),
    edge_shape: str = "gaussian",
    n_fft: int = 32768,
) -> dict[str, dict[str, Any]]:
    """Extract edge-rate-dependent far-end delay, residual skew, and common-mode conversion."""
    f_max_hz = mm.freqs_hz[-1]
    out: dict[str, dict[str, Any]] = {}
    for tr_ps in rise_times_ps:
        tr_s = tr_ps * 1e-12
        # -20 dB (10% amplitude) Gaussian bandwidth: ~0.875 / t_r (25.0 GHz at 35 ps,
        # 43.8 GHz at 20 ps). Edges whose -20 dB bandwidth exceeds f_max are flagged out-of-band.
        bw_20db_hz = math.sqrt(math.log(10.0) / 2.0) * GAUSSIAN_10_90_FACTOR / (math.pi * tr_s)
        in_band = bw_20db_hz <= f_max_hz

        dt, yp, t0_s = _step_response(mm.freqs_hz, mm.hp_diff_drive, tr_s, edge_shape=edge_shape, n_fft=n_fft)
        _, yn, _ = _step_response(mm.freqs_hz, mm.hn_diff_drive, tr_s, edge_shape=edge_shape, n_fft=n_fft, t0_s=t0_s)

        settle_s = min(0.5 * (len(yp) * dt - t0_s), max(4.0e-9, 12.0 * tr_s))
        t50_p, yp_final = _crossing_50_time_s(dt, yp, t0_s, settle_window_s=settle_s)
        t50_n, yn_final = _crossing_50_time_s(dt, yn, t0_s, settle_window_s=settle_s)

        i_end = min(len(yp) - 1, int(round((t0_s + settle_s) / dt)))
        vd = [yp[i] - yn[i] for i in range(i_end + 1)]
        vc = [0.5 * (yp[i] + yn[i]) for i in range(i_end + 1)]
        t50_d, vd_final = _crossing_50_time_s(dt, vd, t0_s, settle_window_s=settle_s)

        vc_pp = max(vc) - min(vc)
        vc_pp_rel_pct = 100.0 * vc_pp / max(abs(vd_final), 1e-12)
        skew_ps = (t50_n - t50_p) * 1e12

        key = f"{tr_ps:g}ps"
        out[key] = {
            "rise_time_ps": float(tr_ps),
            "edge_shape": edge_shape,
            "in_band": in_band,
            "edge_20db_bw_ghz": bw_20db_hz * 1e-9,
            "t50_p_ps": t50_p * 1e12,
            "t50_n_ps": t50_n * 1e12,
            "t50_diff_ps": t50_d * 1e12,
            "skew_ps": skew_ps,
            "vc_pp_v": vc_pp,
            "vc_pp_rel_pct": vc_pp_rel_pct,
            "vd_final_v": vd_final,
            "vp_final_v": yp_final,
            "vn_final_v": yn_final,
        }
    return out


def extract_tdr_impedance(
    mm: MixedModeNetwork,
    rise_time_ps: float = 35.0,
    edge_shape: str = "gaussian",
    n_fft: int = 32768,
    window_ps: tuple[float, float] | None = None,
) -> dict[str, float]:
    """Extract differential TDR impedance profile summary from S_dd11(f)."""
    tr_s = rise_time_ps * 1e-12
    dt, rho, t0_s = _step_response(mm.freqs_hz, mm.sdd11, tr_s, edge_shape=edge_shape, n_fft=n_fft)

    # Determine one-way delay from S_dd21 to bound the line's round-trip TDR window automatically.
    if window_ps is None:
        _, y_thru, _ = _step_response(mm.freqs_hz, mm.sdd21, tr_s, edge_shape=edge_shape, n_fft=n_fft, t0_s=t0_s)
        settle_s = min(0.5 * (len(y_thru) * dt - t0_s), max(4.0e-9, 12.0 * tr_s))
        try:
            t_flight_s, _ = _crossing_50_time_s(dt, y_thru, t0_s, settle_window_s=settle_s)
            t_start_ps = 0.0
            t_stop_ps = max(100.0, 2.0 * t_flight_s * 1e12 + 2.0 * rise_time_ps)
        except ValueError:
            t_start_ps, t_stop_ps = 0.0, 500.0
    else:
        t_start_ps, t_stop_ps = window_ps

    i0 = max(0, int(round((t0_s + t_start_ps * 1e-12) / dt)))
    i1 = min(len(rho) - 1, int(round((t0_s + t_stop_ps * 1e-12) / dt)))
    if i1 <= i0:
        i1 = min(len(rho) - 1, i0 + 1)

    z_ref = mm.z0_diff_ohm
    z_vals: list[float] = []
    t_vals: list[float] = []
    for i in range(i0, i1 + 1):
        r = max(-0.999, min(0.999, rho[i]))
        z_vals.append(z_ref * (1.0 + r) / (1.0 - r))
        t_vals.append((i * dt - t0_s) * 1e12)

    sorted_z = sorted(z_vals)
    z_nom = sorted_z[len(sorted_z) // 2]
    z_max = max(z_vals)
    z_min = min(z_vals)
    idx_peak = max(range(len(z_vals)), key=lambda k: abs(z_vals[k] - z_ref))
    return {
        "rise_time_ps": float(rise_time_ps),
        "z_diff_ref_ohm": z_ref,
        "z_diff_nominal_ohm": z_nom,
        "z_diff_min_ohm": z_min,
        "z_diff_max_ohm": z_max,
        "z_diff_peak_excursion_ohm": abs(z_vals[idx_peak] - z_ref),
        "z_diff_peak_time_ps": t_vals[idx_peak],
        "window_start_ps": t_start_ps,
        "window_stop_ps": t_stop_ps,
    }


def analyze_s4p(
    network: Touchstone4Port,
    port_convention: str = "1-2/3-4",
    rise_times_ps: Sequence[float] = (20.0, 35.0, 50.0, 100.0, 200.0, 300.0),
    tdr_rise_time_ps: float = 35.0,
    include_raised_cosine: bool = True,
    reciprocity_tol: float = 0.01,
    passivity_tol: float = 1e-6,
    n_fft: int = 32768,
    check_thru_physics: bool = True,
) -> dict[str, Any]:
    """Run full physical quality, frequency-domain, TDR, and edge-rate analysis on a 4-port network."""
    quality = check_quality(network, reciprocity_tol=reciprocity_tol, passivity_tol=passivity_tol)
    mm, port_check = convert_mixed_mode(
        network, port_convention=port_convention, check_thru_physics=check_thru_physics
    )
    bands = extract_band_metrics(mm)
    fd_skew = extract_frequency_resolved_skew(mm)
    timing_gauss = extract_edge_timing(mm, rise_times_ps=rise_times_ps, edge_shape="gaussian", n_fft=n_fft)
    tdr = extract_tdr_impedance(mm, rise_time_ps=tdr_rise_time_ps, edge_shape="gaussian", n_fft=n_fft)

    result: dict[str, Any] = {
        "source_path": network.source_path,
        "z0_single_ohm": network.z0_ohm,
        "z0_diff_ohm": mm.z0_diff_ohm,
        "port_check": port_check,
        "quality": quality,
        "bands": bands,
        "frequency_resolved_skew_ps": fd_skew,
        "timing_gaussian": timing_gauss,
        "tdr": tdr,
    }
    if include_raised_cosine:
        rc_edges = [tr for tr in rise_times_ps if tr in (20.0, 35.0, 50.0, 100.0)]
        if not rc_edges:
            rc_edges = list(rise_times_ps)
        result["timing_raised_cosine"] = extract_edge_timing(
            mm, rise_times_ps=rc_edges, edge_shape="raised_cosine", n_fft=n_fft
        )
    return result


# ---------------------------------------------------------------------------
# Mesh convergence (Roache GCI) and uncertainty propagation
# ---------------------------------------------------------------------------


def compute_gci(
    mesh_values: Sequence[tuple[float, float]],
    safety_factor: float = 1.25,
    formal_order_cap: float = 2.0,
) -> dict[str, Any]:
    """Compute Roache's Grid Convergence Index over three (or more) mesh levels.

    ``mesh_values`` is a sequence of ``(cell_size_um, value)`` pairs. When more
    than three levels are supplied, the three finest levels are used for the
    asymptotic GCI, while all levels are preserved in the returned record.
    """
    if len(mesh_values) < 3:
        raise ValueError(f"GCI requires at least 3 mesh levels, got {len(mesh_values)}")
    ordered = sorted((float(h), float(v)) for h, v in mesh_values)
    if ordered[0][0] <= 0.0:
        raise ValueError("Mesh cell sizes must be strictly positive")
    for i in range(1, len(ordered)):
        if ordered[i][0] <= ordered[i - 1][0]:
            raise ValueError("Mesh cell sizes must be strictly distinct")

    finest_three = ordered[:3]
    (h1, f1), (h2, f2), (h3, f3) = finest_three
    r21 = h2 / h1
    r32 = h3 / h2
    r_geom = math.sqrt(h3 / h1)
    eps21 = f2 - f1
    eps32 = f3 - f2

    all_vals = [v for _, v in finest_three]
    spread = max(all_vals) - min(all_vals)

    if abs(eps21) < 1e-15 and abs(eps32) < 1e-15:
        return {
            "levels_um": [h for h, _ in ordered],
            "values": [v for _, v in ordered],
            "refinement_ratio": r_geom,
            "monotonic": True,
            "observed_order": formal_order_cap,
            "effective_order": formal_order_cap,
            "extrapolated": f1,
            "gci_finest": 0.0,
            "spread": 0.0,
            "method": "exact_match",
        }

    min_ratio_for_pos_order = math.log(r32) / math.log(r21)
    monotonic = (
        (eps21 * eps32 > 0.0)
        and (abs(eps32 / eps21) > min_ratio_for_pos_order * (1.0 + 1e-12))
    )
    if monotonic:
        # Exact non-uniform-ratio fixed-point solver (Celik et al. 2008 / Roache 1998):
        # reduces identically to ln(|eps32/eps21|)/ln(r) when r21 == r32.
        ratio_eps = abs(eps32 / eps21)
        p_obs = math.log(ratio_eps) / math.log(r_geom)
        if abs(r21 - r32) > 1e-9 * r_geom:
            p_cur = max(0.05, p_obs)
            for _ in range(80):
                q_p = math.log((r21**p_cur - 1.0) / (r32**p_cur - 1.0))
                p_next = (math.log(ratio_eps) + q_p) / math.log(r21)
                if p_next <= 1e-6:
                    p_cur = 1e-6
                    break
                if abs(p_next - p_cur) < 1e-12:
                    p_cur = p_next
                    break
                p_cur = max(1e-6, 0.5 * p_cur + 0.5 * p_next)
            p_obs = p_cur
        p_eff = min(max(p_obs, 0.5), formal_order_cap)
        denom = (r21**p_eff) - 1.0
        extrap = f1 - eps21 / denom
        gci_finest = safety_factor * abs(f1 - extrap)
        method = "roache_gci"
    else:
        p_obs = None
        p_eff = None
        extrap = None
        gci_finest = 3.0 * spread
        method = "oscillatory_3x_spread"

    return {
        "levels_um": [h for h, _ in ordered],
        "values": [v for _, v in ordered],
        "refinement_ratio": r_geom,
        "r21": r21,
        "r32": r32,
        "monotonic": monotonic,
        "observed_order": p_obs,
        "effective_order": p_eff,
        "extrapolated": extrap,
        "gci_finest": gci_finest,
        "spread": spread,
        "method": method,
    }


def comparison_mesh_bound(gci_result: dict[str, Any], value_at_mesh: float, safety_factor: float = 1.25) -> float:
    """Return uncertainty half-width for a value evaluated at a comparison mesh (e.g. 40 um medium)."""
    if gci_result["monotonic"] and gci_result["extrapolated"] is not None:
        return safety_factor * abs(value_at_mesh - gci_result["extrapolated"])
    return float(gci_result["gci_finest"])


# ---------------------------------------------------------------------------
# Analytical transmission-line models (Hammerstad-Jensen + MTL ABCD cascade)
# ---------------------------------------------------------------------------


def hammerstad_jensen_microstrip(width_mm: float, height_mm: float, epsilon_r: float) -> dict[str, float]:
    """Closed-form microstrip effective permittivity and Z0 (Hammerstad & Jensen 1980, t=0)."""
    if width_mm <= 0.0 or height_mm <= 0.0 or epsilon_r < 1.0:
        raise ValueError("width_mm > 0, height_mm > 0, and epsilon_r >= 1.0 are required")
    u = width_mm / height_mm
    a = 1.0 + (1.0 / 49.0) * math.log((u**4 + (u / 52.0) ** 2) / (u**4 + 0.432)) + (
        1.0 / 18.7
    ) * math.log(1.0 + (u / 18.1) ** 3)
    b = 0.564 * ((epsilon_r - 0.9) / (epsilon_r + 3.0)) ** 0.053
    eps_eff = 0.5 * (epsilon_r + 1.0) + 0.5 * (epsilon_r - 1.0) * ((1.0 + 10.0 / u) ** (-a * b))
    fu = 6.0 + (2.0 * math.pi - 6.0) * math.exp(-((30.666 / u) ** 0.7528))
    z0_air = (376.730313668 / (2.0 * math.pi)) * math.log(fu / u + math.sqrt(1.0 + (2.0 / u) ** 2))
    z0 = z0_air / math.sqrt(eps_eff)
    ps_per_mm = math.sqrt(eps_eff) / C0_MM_PER_PS
    return {
        "u_w_over_h": u,
        "eps_eff": eps_eff,
        "z0_ohm": z0,
        "delay_ps_per_mm": ps_per_mm,
    }


def _abcd_mul(
    m1: tuple[complex, complex, complex, complex],
    m2: tuple[complex, complex, complex, complex],
) -> tuple[complex, complex, complex, complex]:
    a1, b1, c1, d1 = m1
    a2, b2, c2, d2 = m2
    return (
        a1 * a2 + b1 * c2,
        a1 * b2 + b1 * d2,
        c1 * a2 + d1 * c2,
        c1 * b2 + d1 * d2,
    )


def _abcd_tline(z_c: complex, gamma_l: complex) -> tuple[complex, complex, complex, complex]:
    ch = cmath.cosh(gamma_l)
    sh = cmath.sinh(gamma_l)
    return (ch, z_c * sh, sh / z_c, ch)


def _abcd_to_s2p(abcd: tuple[complex, complex, complex, complex], z0: float) -> tuple[complex, complex, complex, complex]:
    a, b, c, d = abcd
    denom = a + b / z0 + c * z0 + d
    s11 = (a + b / z0 - c * z0 - d) / denom
    s12 = 2.0 * (a * d - b * c) / denom
    s21 = 2.0 / denom
    s22 = (-a + b / z0 - c * z0 + d) / denom
    return s11, s12, s21, s22


def synthesize_coupled_pair_s4p(
    freqs_hz: Sequence[float],
    length_p_mm: float,
    length_n_mm: float,
    z_odd_ohm: float = 50.0,
    z_even_ohm: float = 65.0,
    eps_odd: float = 3.0,
    eps_even: float = 3.5,
    loss_db_per_m_at_10ghz: float = 15.0,
    z0_ohm: float = 50.0,
    shunt_cap_pf: float = 0.0,
    series_ind_nh: float = 0.0,
    uncoupled_bump_mm: float = 0.0,
    uncoupled_z_odd_ohm: float = 60.0,
    port_convention: str = "1-2/3-4",
    comment: str = "Analytical passive reciprocal coupled-pair synthetic network",
) -> Touchstone4Port:
    """Generate a guaranteed passive, reciprocal 4-port network for analytical sanity checks.

    Combines a coupled symmetric pair (odd/even ABCD sections, optional uncoupled
    impedance-excursion bump and lumped via shunt-C / series-L transition) with
    explicit per-leg length skew on P vs N. Always labelled synthetic — never a
    substitute for a 3D full-wave field solver.
    """
    if port_convention not in ("1-2/3-4", "1-3/2-4"):
        raise ValueError(f"Unsupported port_convention {port_convention!r}")

    l_common_m = min(length_p_mm, length_n_mm) * 1e-3
    dl_p_m = max(0.0, length_p_mm - min(length_p_mm, length_n_mm)) * 1e-3
    dl_n_m = max(0.0, length_n_mm - min(length_p_mm, length_n_mm)) * 1e-3
    bump_m = min(max(0.0, uncoupled_bump_mm * 1e-3), l_common_m)
    l_half_m = 0.5 * (l_common_m - bump_m)

    # Convert loss in dB/m at 10 GHz to Np/m with sqrt(f) + linear f dispersion.
    alpha_10g = loss_db_per_m_at_10ghz / 8.685889638065035
    c_shunt = shunt_cap_pf * 1e-12
    l_ser = series_ind_nh * 1e-9

    m_fwd = _mixed_mode_transform(port_convention)
    m_inv = [[m_fwd[j][i] for j in range(4)] for i in range(4)]

    matrices: list[list[list[complex]]] = []
    for f_hz in freqs_hz:
        omega = 2.0 * math.pi * f_hz
        f_ratio = max(0.0, f_hz / 10.0e9)
        alpha = alpha_10g * (0.4 * math.sqrt(f_ratio) + 0.6 * f_ratio)
        # Small DC conductor loss keeps DC strictly passive without changing phase.
        alpha_dc = 0.25 if f_hz == 0.0 else alpha + 0.25

        beta_o = omega * math.sqrt(eps_odd) / C0_M_PER_S
        beta_e = omega * math.sqrt(eps_even) / C0_M_PER_S
        gamma_o = complex(alpha_dc, beta_o)
        gamma_e = complex(alpha_dc, beta_e)

        def build_mode_abcd(z_line: float, gamma: complex, z_bump: float) -> tuple[complex, complex, complex, complex]:
            sec = _abcd_tline(complex(z_line), gamma * l_half_m)
            if bump_m > 0.0:
                sec = _abcd_mul(sec, _abcd_tline(complex(z_bump), gamma * bump_m))
            if c_shunt > 0.0 or l_ser > 0.0:
                # Symmetric Pi-T lumped via discontinuity: half-L, shunt-C, half-L.
                z_half_l = 1j * omega * (0.5 * l_ser)
                y_c = 1j * omega * c_shunt
                sec = _abcd_mul(sec, (1.0 + 0j, z_half_l, 0j, 1.0 + 0j))
                sec = _abcd_mul(sec, (1.0 + 0j, 0j, y_c, 1.0 + 0j))
                sec = _abcd_mul(sec, (1.0 + 0j, z_half_l, 0j, 1.0 + 0j))
            sec = _abcd_mul(sec, _abcd_tline(complex(z_line), gamma * l_half_m))
            return sec

        abcd_o = build_mode_abcd(z_odd_ohm, gamma_o, uncoupled_z_odd_ohm)
        abcd_e = build_mode_abcd(z_even_ohm, gamma_e, z_even_ohm)
        so11, so12, so21, so22 = _abcd_to_s2p(abcd_o, z0_ohm)
        se11, se12, se21, se22 = _abcd_to_s2p(abcd_e, z0_ohm)

        # Assemble symmetric coupled 4-port in mixed mode [d1, d2, c1, c2], then convert to SE.
        s_mm_sym = [
            [so11, so12, 0j, 0j],
            [so21, so22, 0j, 0j],
            [0j, 0j, se11, se12],
            [0j, 0j, se21, se22],
        ]
        s_se = matmul_4x4(matmul_4x4(m_inv, s_mm_sym), m_fwd)

        # Apply residual single-leg excess length (matched extension on P_far or N_far)
        # using unitary/passive phase + attenuation factor e^{-gamma_avg * dl}.
        if dl_p_m > 0.0 or dl_n_m > 0.0:
            eps_single = 0.5 * (eps_odd + eps_even)
            gamma_s = complex(alpha_dc, omega * math.sqrt(eps_single) / C0_M_PER_S)
            if port_convention == "1-2/3-4":
                p_far, n_far = 2, 3
            else:
                p_far, n_far = 1, 3
            ext = [1.0 + 0j, 1.0 + 0j, 1.0 + 0j, 1.0 + 0j]
            if dl_p_m > 0.0:
                ext[p_far] = cmath.exp(-gamma_s * dl_p_m)
            if dl_n_m > 0.0:
                ext[n_far] = cmath.exp(-gamma_s * dl_n_m)
            s_se = [[ext[r] * s_se[r][c] * ext[c] for c in range(4)] for r in range(4)]

        matrices.append(s_se)

    if port_convention == "1-2/3-4":
        labels = {1: "P_near", 2: "N_near", 3: "P_far", 4: "N_far"}
    else:
        labels = {1: "P_near", 2: "P_far", 3: "N_near", 4: "N_far"}

    return Touchstone4Port(
        freqs_hz=[float(f) for f in freqs_hz],
        matrices=matrices,
        z0_ohm=z0_ohm,
        freq_unit="HZ",
        data_format="RI",
        comments=[comment, f"port_convention={port_convention}"],
        port_labels=labels,
        source_path=f"synthetic://{port_convention}",
    )


# ---------------------------------------------------------------------------
# Ranking reproduction, surrogate gate, and Copperhead validation pipeline
# ---------------------------------------------------------------------------


def evaluate_ranking(
    variant_analyses: dict[str, dict[str, Any]],
    uncertainties_ps: dict[str, dict[str, Any]],
    edge_key: str = "50ps",
    band_key: str = "0.1-20GHz",
    expected_skew_order: Sequence[str] = PUBLISHED_SKEW_RANKING,
) -> dict[str, Any]:
    """Rank meander geometries with uncertainty intervals and check surrogate-model gate."""
    present = [v for v in expected_skew_order if v in variant_analyses]
    rows: list[dict[str, Any]] = []
    for name in present:
        a = variant_analyses[name]
        skew = a["timing_gaussian"][edge_key]["skew_ps"]
        u_rec = uncertainties_ps.get(name, {})
        u_ps = float(u_rec.get("bound_ps", 0.0))
        scd21_rms = a["bands"][band_key]["scd21_rms_db"]
        sdd11_max = a["bands"][band_key]["sdd11_max_db"]
        z_max = a["tdr"]["z_diff_max_ohm"]
        role, desc = COPPERHEAD_VARIANT_ROLES.get(name, (name, ""))
        rows.append(
            {
                "variant": name,
                "role": role,
                "description": desc,
                "skew_ps": skew,
                "uncertainty_ps": u_ps,
                "uncertainty_source": u_rec.get("source", "direct"),
                "skew_interval_ps": [skew - u_ps, skew + u_ps],
                "abs_skew_ps": abs(skew),
                "scd21_rms_db": scd21_rms,
                "sdd11_max_db": sdd11_max,
                "z_diff_max_ohm": z_max,
                "quality_pass": a["quality"]["quality_pass"],
            }
        )

    observed_skew_order = [r["variant"] for r in sorted(rows, key=lambda r: r["abs_skew_ps"])]
    observed_scd21_order = [r["variant"] for r in sorted(rows, key=lambda r: r["scd21_rms_db"])]
    # Return-loss / impedance penalty order (most negative / best dB to least negative / worst dB)
    observed_sdd11_order = [r["variant"] for r in sorted(rows, key=lambda r: r["sdd11_max_db"])]

    skew_rank_exact = observed_skew_order == list(present)
    scd21_rank_exact = observed_scd21_order == list(present)

    # Check whether adjacent pairs in the skew ranking are separated beyond uncertainty.
    by_name = {r["variant"]: r for r in rows}
    adjacent_separation: list[dict[str, Any]] = []
    all_adjacent_separated = True
    for left, right in zip(present, present[1:]):
        rl = by_name[left]
        rr = by_name[right]
        gap = rr["abs_skew_ps"] - rl["abs_skew_ps"]
        combined_u = rl["uncertainty_ps"] + rr["uncertainty_ps"]
        separated = gap > combined_u
        if not separated:
            all_adjacent_separated = False
        adjacent_separation.append(
            {
                "better": left,
                "worse": right,
                "delta_skew_ps": gap,
                "combined_uncertainty_ps": combined_u,
                "separated_beyond_uncertainty": separated,
            }
        )

    # Key physical trade-off check: broad (F) has best skew among bend tunings
    # yet highest Z_diff excursion and worst differential return loss (S_dd11).
    broad_impedance_tradeoff_confirmed = False
    if {"F", "C", "D"}.issubset(by_name):
        broad_impedance_tradeoff_confirmed = (
            by_name["F"]["abs_skew_ps"] < by_name["C"]["abs_skew_ps"] < by_name["D"]["abs_skew_ps"]
            and by_name["F"]["z_diff_max_ohm"] > by_name["C"]["z_diff_max_ohm"]
            and by_name["F"]["sdd11_max_db"] > by_name["C"]["sdd11_max_db"]
        )

    all_quality_pass = all(r["quality_pass"] for r in rows)
    surrogate_justified = (
        len(present) >= 5
        and all_quality_pass
        and skew_rank_exact
        and scd21_rank_exact
        and all_adjacent_separated
        and broad_impedance_tradeoff_confirmed
    )

    return {
        "edge_key": edge_key,
        "band_key": band_key,
        "expected_skew_order": list(present),
        "observed_skew_order": observed_skew_order,
        "observed_scd21_order": observed_scd21_order,
        "observed_sdd11_order": observed_sdd11_order,
        "skew_ranking_reproduced": skew_rank_exact,
        "mode_conversion_ranking_reproduced": scd21_rank_exact,
        "all_adjacent_separated_beyond_uncertainty": all_adjacent_separated,
        "adjacent_separation": adjacent_separation,
        "broad_impedance_tradeoff_confirmed": broad_impedance_tradeoff_confirmed,
        "all_core_quality_pass": all_quality_pass,
        "ranked_rows": rows,
        "surrogate_model_gate": {
            "justified_for_item_60_topology_selection": surrogate_justified,
            "requires_independent_second_solver_cross_check": True,
            "second_solver_status": "blocked_on_fieldcraft_pcb_ports",
            "hardware_calibrated": False,
            "hardware_accuracy_claim_withheld": True,
            "outside_astar": True,
            "rationale": (
                "Published meander ranking and Pareto trade-off reproduced within "
                "Roache GCI mesh uncertainty from raw four-port S-parameters; "
                "cheap topology-selection heuristics for item 60 may use this "
                "relative ranking on similar microstrip/stripline geometries, while "
                "absolute hardware accuracy remains uncalibrated until VNA coupons "
                "and an independent second field solver verify the predictions."
            )
            if surrogate_justified
            else "Ranking or numerical validity gate not yet met; do not fit a selection surrogate.",
        },
    }


# ---------------------------------------------------------------------------
# D1-coupled stackup / pair intent definitions & FieldCraft control spec
# ---------------------------------------------------------------------------


def build_fieldcraft_status_and_control() -> dict[str, Any]:
    """Record FieldCraft's verified release status (2026-12-13) and Variant A control spec."""
    return {
        "checked_date": "2026-12-13",
        "repository": "https://github.com/tangency-labs/fieldcraft",
        "latest_stable_release": {
            "tag": "v0.10.1",
            "published_at": "2026-12-09T17:31:12Z",
        },
        "latest_nightly_release": {
            "tag": "v0.10.1-nightly.20261211.308.1",
            "published_at": "2026-12-11T23:07:41Z",
        },
        "progress_since_plan_v0_9_1": [
            {
                "pr": 1193,
                "merged_at": "2026-11-30T07:14:03Z",
                "summary": "Added driven electromagnetic step and waveguide_port boundary condition in model",
            },
            {
                "pr": 1194,
                "merged_at": "2026-11-30T16:22:27Z",
                "summary": "Added solve_driven complex-symmetric LDLT frequency sweep for homogeneous TE10 rectangular waveguide ports",
            },
            {
                "pr": 1273,
                "merged_at": "2026-12-03T03:38:18Z",
                "summary": "Unified Nedelec edge-element system for cavity and driven steps",
            },
            {
                "pr": 1274,
                "merged_at": "2026-12-04T15:59:30Z",
                "summary": "Added open-space ABC, vacuum PML, dipole/plane-wave sources, and far-field transform",
            },
            {
                "pr": 1443,
                "merged_at": "2026-12-11T13:29:48Z",
                "summary": "Stored driven results (MCRSLT16), results.sparameters, results.port_modes, results.far_field, and internal Touchstone 1.1 writer",
            },
        ],
        "can_solve_driven_pcb_diffpair_4port": False,
        "blockers": [
            {
                "id": "homogeneous_te10_ports_only",
                "source": "crates/solver/src/driven.rs, docs/rfc/0001-phase3-driven.md",
                "detail": (
                    "waveguide_port requires a rectangular boundary face backed by a single "
                    "homogeneous medium and projects onto closed-form hollow-waveguide TE10 only. "
                    "A 2D port eigensolver for inhomogeneous microstrip air+dielectric cross-sections "
                    "and coupled quasi-TEM even/odd modes is not yet implemented."
                ),
            },
            {
                "id": "no_lumped_ports",
                "source": "docs/rfc/0001-phase3-driven.md section 2, crates/solver/src/driven.rs",
                "detail": (
                    "Lumped 50 ohm ports (RFC 0001 section 3.6 model.port.create) are not yet "
                    "implemented; driven steps only accept homogeneous waveguide ports or open-space "
                    "Hertzian dipole / plane-wave excitations (which cannot be combined with ports)."
                ),
            },
            {
                "id": "no_50_ohm_renormalization_or_touchstone_export",
                "source": "tangency-labs/fieldcraft PR #1443",
                "detail": (
                    "results.sparameters currently refuses Touchstone export (path/format) with "
                    "'not supported yet' because waveguide-mode S-parameters are normalized to each "
                    "port's mode wave impedance rather than renormalized to a 50 ohm reference."
                ),
            },
            {
                "id": "pml_vacuum_only",
                "source": "crates/solver/src/driven.rs",
                "detail": (
                    "Matched-layer (PML) boundaries currently require a vacuum medium, whereas a "
                    "microstrip PCB domain has dielectric substrate plus air extending to the lateral walls."
                ),
            },
        ],
        "straight_pair_control_spec": {
            "case_id": "fieldcraft_control_variant_a_straight",
            "purpose": (
                "First verification gate once a FieldCraft release supports 4-port PCB lumped or "
                "quasi-TEM multi-conductor ports and 50 ohm Touchstone export. Must pass on straight "
                "control A before solving bent/meander variants B, C, C_far, D, F."
            ),
            "reference_variant": "A",
            "stackup_kicad_d1": {
                "has_stackup": True,
                "board_thickness_um": 235.0,
                "copper_layers": [
                    {"canonical_name": "F.Cu", "copper_order": 0, "type": "copper", "thickness_um": 35.0},
                    {"canonical_name": "In1.Cu", "copper_order": 1, "type": "copper", "thickness_um": 35.0},
                ],
                "dielectrics": [
                    {
                        "name": "dielectric 1",
                        "type": "core",
                        "material": "FR4_proposed_study",
                        "thickness_um": 200.0,
                        "epsilon_r": 4.3,
                        "loss_tangent": 0.02,
                        "loss_tangent_ref_hz": 5.0e9,
                        "upper_copper_layer": "F.Cu",
                        "lower_copper_layer": "In1.Cu",
                    }
                ],
                "solder_masks": [],
                "copper_conductivity_s_per_m": 5.8e7,
                "return_plane_boundary": "PEC at z=0",
            },
            "pair_intent_kicad_d1": {
                "name": "CTRL_A",
                "net_p": "CTRL_A_P",
                "net_n": "CTRL_A_N",
                "preferred_width_um": 250.0,
                "preferred_gap_um": 258.0,
                "center_pitch_um": 508.0,
                "length_um": 29510.3535143965,
                "allowed_layers": ["F.Cu"],
                "reference_layers": ["In1.Cu"],
                "budgets": {
                    "diff_impedance_ohm": 100.0,
                    "diff_impedance_tolerance_ohm": 10.0,
                    "skew_limit_ps": 1.0,
                    "edge_rate_ps": 50.0,
                },
            },
            "domain_mm": {
                "lateral_margin_mm": 2.0,
                "air_above_mm": 2.5,
                "open_boundary": "ABC or dielectric-capable PML on +z and lateral sides",
            },
            "ports": {
                "convention": "1-2/3-4",
                "reference_impedance_ohm": 50.0,
                "port_type_required": "50_ohm_lumped_or_quasi_tem_2d_modal",
                "definitions": [
                    {"port": 1, "label": "P_near", "x_mm": 0.0, "y_mm": -0.254, "z_from_mm": 0.0, "z_to_mm": 0.200},
                    {"port": 2, "label": "N_near", "x_mm": 0.0, "y_mm": 0.254, "z_from_mm": 0.0, "z_to_mm": 0.200},
                    {"port": 3, "label": "P_far", "x_mm": 29.510354, "y_mm": -0.254, "z_from_mm": 0.0, "z_to_mm": 0.200},
                    {"port": 4, "label": "N_far", "x_mm": 29.510354, "y_mm": 0.254, "z_from_mm": 0.0, "z_to_mm": 0.200},
                ],
            },
            "frequency_sweep": {
                "start_hz": 1.0e8,
                "stop_hz": 3.0e10,
                "step_hz": 1.0e7,
                "dc_point_included": True,
                "export_format": "Touchstone 1.1 .s4p (R 50.0, RI)",
            },
            "mesh_convergence_levels_um": [60.0, 40.0, 27.0],
            "acceptance_criteria_vs_variant_a": {
                "reciprocity_max_abs_diff_le": 1.0e-3,
                "passivity_max_sigma_le": 1.0 + 1.0e-6,
                "skew_50ps_abs_le_ps": 0.10,
                "scd21_max_0p1_20ghz_le_db": -60.0,
                "t50_diff_50ps_agreement_pct": 2.0,
                "z_diff_tdr_nominal_agreement_ohm": 3.0,
                "subsequent_meander_gate": (
                    "After Variant A passes, solve B, F, C, C_far, D on at least three mesh levels "
                    "and require identical skew ranking (F < C < C_far < D < B) with each variant's "
                    "Roache GCI interval overlapping the openEMS interval before using FieldCraft "
                    "results to tune item 60."
                ),
            },
        },
    }


def build_offline_case_suite(include_synthetic_sanity: bool = True) -> dict[str, Any]:
    """Build deterministic D1-coupled offline solver cases: published, independent 4L, and via/launch."""
    # Analytical baselines for the independent 4-layer stackup (thin 100 um Er=3.7 microstrip).
    ind_ms = hammerstad_jensen_microstrip(width_mm=0.130, height_mm=0.100, epsilon_r=3.7)
    pub_ms = hammerstad_jensen_microstrip(width_mm=0.250, height_mm=0.200, epsilon_r=4.3)

    independent_stackup_d1 = {
        "has_stackup": True,
        "board_thickness_um": 1600.0,
        "copper_finish": "ENIG",
        "dielectric_constraints": True,
        "copper_layers": [
            {"canonical_name": "F.Cu", "copper_order": 0, "type": "copper", "thickness_um": 35.0},
            {"canonical_name": "In1.Cu", "copper_order": 1, "type": "copper", "thickness_um": 17.5},
            {"canonical_name": "In2.Cu", "copper_order": 2, "type": "copper", "thickness_um": 17.5},
            {"canonical_name": "B.Cu", "copper_order": 3, "type": "copper", "thickness_um": 35.0},
        ],
        "dielectrics": [
            {
                "name": "dielectric 1",
                "type": "prepreg",
                "material": "low_loss_er37_100um",
                "thickness_um": 100.0,
                "epsilon_r": 3.7,
                "loss_tangent": 0.004,
                "upper_copper_layer": "F.Cu",
                "lower_copper_layer": "In1.Cu",
            },
            {
                "name": "dielectric 2",
                "type": "core",
                "material": "FR4_core_1295um",
                "thickness_um": 1295.0,
                "epsilon_r": 4.2,
                "loss_tangent": 0.015,
                "upper_copper_layer": "In1.Cu",
                "lower_copper_layer": "In2.Cu",
            },
            {
                "name": "dielectric 3",
                "type": "prepreg",
                "material": "low_loss_er37_100um",
                "thickness_um": 100.0,
                "epsilon_r": 3.7,
                "loss_tangent": 0.004,
                "upper_copper_layer": "In2.Cu",
                "lower_copper_layer": "B.Cu",
            },
        ],
        "solder_masks": [
            {
                "name": "F.Mask",
                "type": "Top Solder Mask",
                "material": "LPI_mask",
                "thickness_um": 20.0,
                "epsilon_r": 3.3,
                "loss_tangent": 0.02,
            },
            {
                "name": "B.Mask",
                "type": "Bottom Solder Mask",
                "material": "LPI_mask",
                "thickness_um": 20.0,
                "epsilon_r": 3.3,
                "loss_tangent": 0.02,
            },
        ],
        "missing_fields": [],
    }

    ind_pair_intent_d1 = {
        "name": "IND4L_DP0",
        "net_p": "IND4L_DP0_P",
        "net_n": "IND4L_DP0_N",
        "preferred_width_um": 130.0,
        "preferred_gap_um": 130.0,
        "preferred_via_gap_um": 1000.0,
        "allowed_layers": ["F.Cu", "B.Cu"],
        "reference_layers": ["In1.Cu", "In2.Cu"],
        "reference_nets": ["GND"],
        "permitted_transitions": [
            {
                "from_layer": "F.Cu",
                "to_layer": "B.Cu",
                "via_type": "through",
                "diameter_um": 500.0,
                "drill_um": 250.0,
            }
        ],
        "budgets": {
            "diff_impedance_ohm": 100.0,
            "diff_impedance_tolerance_ohm": 10.0,
            "skew_limit_ps": 2.0,
            "uncoupled_length_limit_um": 2000.0,
            "edge_rate_ps": 35.0,
        },
    }

    # Geometric U-bend mismatch for independent 4L pitch s = 260 um: pi * 0.260 = 0.816814 mm.
    ind_pitch_mm = 0.260
    ind_bend_dl_mm = math.pi * ind_pitch_mm
    ind_nominal_skew_ps = ind_bend_dl_mm * ind_ms["delay_ps_per_mm"]

    independent_variants = [
        {"id": "IND_A", "role": "straight", "excursions": 0, "added_length_mm": 0.0, "placement": "none"},
        {"id": "IND_B", "role": "untuned", "excursions": 0, "added_length_mm": 0.0, "placement": "none"},
        {
            "id": "IND_F",
            "role": "broad",
            "excursions": 1,
            "added_length_mm": ind_bend_dl_mm,
            "top_mm": 1.60,
            "bottom_mm": 0.0,
            "chamfer_mm": 0.045,
            "placement": "near_bend_0.30mm",
        },
        {
            "id": "IND_C",
            "role": "sparse",
            "excursions": 2,
            "added_length_mm": ind_bend_dl_mm,
            "top_mm": 0.45,
            "bottom_mm": 1.10,
            "chamfer_mm": 0.045,
            "placement": "near_bend_0.30mm",
        },
        {
            "id": "IND_C_far",
            "role": "remote",
            "excursions": 2,
            "added_length_mm": ind_bend_dl_mm,
            "top_mm": 0.45,
            "bottom_mm": 1.10,
            "chamfer_mm": 0.045,
            "placement": "near_launch_0.60mm",
        },
        {
            "id": "IND_D",
            "role": "dense",
            "excursions": 4,
            "added_length_mm": ind_bend_dl_mm,
            "top_mm": 0.25,
            "bottom_mm": 0.25,
            "chamfer_mm": 0.045,
            "placement": "near_bend_0.30mm",
        },
    ]

    via_and_launch_cases = [
        {
            "case_id": "paired_via_fcu_to_bcu_with_return_vias",
            "kind": "paired_via_transition",
            "stackup_ref": "independent_4l_er37_h100um",
            "description": (
                "Symmetric F.Cu -> B.Cu differential paired through-vias (500 um pad, 250 um drill, "
                "1000 um pair pitch, 700 um anti-pad on In1.Cu/In2.Cu) flanked by two symmetric GND "
                "return vias at 650 um offset connecting In1.Cu and In2.Cu."
            ),
            "geometry_um": {
                "entry_length_um": 10000.0,
                "exit_length_um": 10000.0,
                "via_pad_diameter_um": 500.0,
                "via_drill_um": 250.0,
                "pair_via_pitch_um": 1000.0,
                "antipad_diameter_um": 700.0,
                "return_via_count": 2,
                "return_via_offset_um": 650.0,
                "skew_mismatch_um": 0.0,
            },
            "expected_checks": [
                "near-zero intra-pair skew (|skew| < 0.2 ps)",
                "capacitive TDR impedance dip at via transition quantified",
                "mode conversion S_cd21 suppressed by symmetry (<-40 dB)",
            ],
        },
        {
            "case_id": "paired_via_fcu_to_bcu_no_return_vias",
            "kind": "paired_via_transition_control",
            "stackup_ref": "independent_4l_er37_h100um",
            "description": (
                "Control identical to paired_via_fcu_to_bcu_with_return_vias except GND stitching "
                "return vias are omitted, isolating return-path loop inductance and cavity resonance."
            ),
            "geometry_um": {
                "entry_length_um": 10000.0,
                "exit_length_um": 10000.0,
                "via_pad_diameter_um": 500.0,
                "via_drill_um": 250.0,
                "pair_via_pitch_um": 1000.0,
                "antipad_diameter_um": 700.0,
                "return_via_count": 0,
                "skew_mismatch_um": 0.0,
            },
            "expected_checks": [
                "higher differential reflection |S_dd11| and wider TDR excursion than stitched control",
                "degraded common-mode return impedance |S_cc11|",
            ],
        },
        {
            "case_id": "asymmetric_pad_launch_untuned",
            "kind": "asymmetric_pad_launch",
            "stackup_ref": "independent_4l_er37_h100um",
            "description": (
                "SMD connector/BGA launch on F.Cu where P exits straight and N takes a 45-degree "
                "dog-leg escape (+350 um excess length on N, ~1.9 ps nominal skew) before coupling."
            ),
            "geometry_um": {
                "pad_size_um": [300.0, 600.0],
                "pad_pitch_um": 500.0,
                "launch_mismatch_n_minus_p_um": 350.0,
                "coupled_run_um": 20000.0,
                "tuning": "none",
            },
            "expected_checks": [
                "positive arrival skew (~1.8-2.0 ps) matching launch mismatch",
                "elevated S_cd21 across 0.1-20 GHz",
            ],
        },
        {
            "case_id": "asymmetric_pad_launch_sparse_local",
            "kind": "asymmetric_pad_launch_tuned",
            "stackup_ref": "independent_4l_er37_h100um",
            "description": (
                "Same +350 um asymmetric pad launch compensated immediately adjacent to the launch "
                "with a single local sparse excursion on P."
            ),
            "geometry_um": {
                "pad_size_um": [300.0, 600.0],
                "pad_pitch_um": 500.0,
                "launch_mismatch_n_minus_p_um": 350.0,
                "coupled_run_um": 20000.0,
                "tuning": "local_sparse_near_launch",
                "added_length_um": 350.0,
            },
            "expected_checks": [
                "reduces both time-domain skew and high-frequency S_cd21 relative to untuned launch",
            ],
        },
        {
            "case_id": "asymmetric_pad_launch_remote_far_end",
            "kind": "asymmetric_pad_launch_remote_control",
            "stackup_ref": "independent_4l_er37_h100um",
            "description": (
                "Control compensating the +350 um launch mismatch at the far load end (20 mm away) "
                "instead of locally, testing whether remote phase-drift penalty repeats for pad launches."
            ),
            "geometry_um": {
                "pad_size_um": [300.0, 600.0],
                "pad_pitch_um": 500.0,
                "launch_mismatch_n_minus_p_um": 350.0,
                "coupled_run_um": 20000.0,
                "tuning": "remote_sparse_near_load",
                "added_length_um": 350.0,
            },
            "expected_checks": [
                "low-frequency arrival skew reduced, but high-frequency S_cd21 worse than local compensation",
            ],
        },
    ]

    suite: dict[str, Any] = {
        "hardware_calibrated": False,
        "hardware_accuracy_claim_withheld": True,
        "outside_astar": True,
        "published_copperhead_baseline": {
            "stackup_id": "copperhead_microstrip_er43_h200um",
            "hammerstad_jensen_single_line": pub_ms,
            "bend_mismatch_mm": math.pi * 0.508,
            "nominal_single_line_skew_ps": math.pi * 0.508 * pub_ms["delay_ps_per_mm"],
            "stripline_secondary_stackup_id": "copperhead_stripline_er43_h700um",
            "stripline_delay_ps_per_mm": math.sqrt(4.3) / C0_MM_PER_PS,
        },
        "independent_4layer_stackup": {
            "stackup_id": "independent_4l_er37_h100um",
            "stackup_kicad_d1": independent_stackup_d1,
            "pair_intent_kicad_d1": ind_pair_intent_d1,
            "hammerstad_jensen_single_line": ind_ms,
            "bend_radius_mm": 0.90,
            "bend_mismatch_mm": ind_bend_dl_mm,
            "nominal_single_line_skew_ps": ind_nominal_skew_ps,
            "variants": independent_variants,
            "status": "solver_spec_ready_pending_full_wave_run",
        },
        "via_and_launch_cases": via_and_launch_cases,
        "fieldcraft": build_fieldcraft_status_and_control(),
    }

    if include_synthetic_sanity:
        # Compact analytical MTL synthetic check (0..30 GHz in 50 MHz steps, 601 pts)
        # verifying the analysis pipeline on the independent stackup and via/launch
        # parameter regimes. Explicitly tagged analytical_mtl_synthetic (not 3D EM).
        synth_freqs = [k * 50.0e6 for k in range(601)]
        synth_cases = {
            "independent_4l_straight_mtl_synthetic": synthesize_coupled_pair_s4p(
                synth_freqs,
                length_p_mm=20.0,
                length_n_mm=20.0,
                z_odd_ohm=50.5,
                z_even_ohm=62.0,
                eps_odd=2.68,
                eps_even=3.08,
                loss_db_per_m_at_10ghz=8.0,
                port_convention="1-2/3-4",
                comment="Analytical MTL synthetic sanity: independent 4L straight pair",
            ),
            "independent_4l_untuned_bend_mtl_synthetic": synthesize_coupled_pair_s4p(
                synth_freqs,
                length_p_mm=20.0,
                length_n_mm=20.0 + ind_bend_dl_mm,
                z_odd_ohm=50.5,
                z_even_ohm=62.0,
                eps_odd=2.68,
                eps_even=3.08,
                loss_db_per_m_at_10ghz=8.0,
                port_convention="1-2/3-4",
                comment="Analytical MTL synthetic sanity: independent 4L untuned bend",
            ),
            "paired_via_with_return_vias_mtl_synthetic": synthesize_coupled_pair_s4p(
                synth_freqs,
                length_p_mm=20.0,
                length_n_mm=20.0,
                z_odd_ohm=50.5,
                z_even_ohm=62.0,
                eps_odd=2.68,
                eps_even=3.08,
                loss_db_per_m_at_10ghz=8.0,
                shunt_cap_pf=0.22,
                series_ind_nh=0.35,
                port_convention="1-3/2-4",
                comment="Analytical MTL synthetic sanity: symmetric paired via (1-3/2-4 port order)",
            ),
            "asymmetric_pad_launch_untuned_mtl_synthetic": synthesize_coupled_pair_s4p(
                synth_freqs,
                length_p_mm=20.0,
                length_n_mm=20.350,
                z_odd_ohm=50.5,
                z_even_ohm=62.0,
                eps_odd=2.68,
                eps_even=3.08,
                loss_db_per_m_at_10ghz=8.0,
                shunt_cap_pf=0.10,
                series_ind_nh=0.15,
                port_convention="1-2/3-4",
                comment="Analytical MTL synthetic sanity: +350 um asymmetric pad launch",
            ),
        }
        synth_results: dict[str, Any] = {}
        for cid, net in synth_cases.items():
            conv = infer_port_convention_from_labels(net.port_labels) or "1-2/3-4"
            an = analyze_s4p(
                net,
                port_convention=conv,
                rise_times_ps=(20.0, 35.0, 50.0, 100.0),
                include_raised_cosine=False,
                n_fft=8192,
            )
            synth_results[cid] = {
                "source": "analytical_mtl_synthetic",
                "not_3d_full_wave_em": True,
                "port_convention": conv,
                "quality_pass": an["quality"]["quality_pass"],
                "reciprocity_max_abs_diff": an["quality"]["reciprocity_max_abs_diff"],
                "passivity_max_singular_value": an["quality"]["passivity_max_singular_value"],
                "sdd11_max_db_20ghz": an["bands"]["0.1-20GHz"]["sdd11_max_db"],
                "scd21_rms_db_20ghz": an["bands"]["0.1-20GHz"]["scd21_rms_db"],
                "z_diff_min_ohm": an["tdr"]["z_diff_min_ohm"],
                "z_diff_max_ohm": an["tdr"]["z_diff_max_ohm"],
                "skew_35ps": an["timing_gaussian"]["35ps"]["skew_ps"],
                "skew_50ps": an["timing_gaussian"]["50ps"]["skew_ps"],
                "skew_100ps": an["timing_gaussian"]["100ps"]["skew_ps"],
            }
        suite["analytical_mtl_synthetic_sanity"] = synth_results

    return suite


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def validate_copperhead_directory(
    study_dir: str | Path,
    rise_times_ps: Sequence[float] = (20.0, 35.0, 50.0, 100.0, 200.0, 300.0),
    n_fft: int = 32768,
) -> dict[str, Any]:
    """Validate published Copperhead four-port .s4p datasets in ``study_dir``.

    Expects ``build/sparams/{coarse,medium,fine,xfine}/*.s4p`` (any subset
    present is analyzed) and optionally cross-checks against
    ``build/results/results.json`` and ``build/results/convergence.json``.
    """
    root = Path(study_dir)
    sparams_root = root / "build" / "sparams"
    if not sparams_root.is_dir():
        raise FileNotFoundError(f"Expected build/sparams under {root}")

    medium_dir = sparams_root / "medium"
    if not medium_dir.is_dir():
        raise FileNotFoundError(f"Expected medium mesh directory {medium_dir}")

    # Load optional published reference JSONs for direct numerical cross-checking.
    ref_results_path = root / "build" / "results" / "results.json"
    ref_results = json.loads(ref_results_path.read_text(encoding="utf-8")) if ref_results_path.is_file() else None

    provenance_files: list[dict[str, Any]] = []
    medium_analyses: dict[str, dict[str, Any]] = {}
    for s4p_path in sorted(medium_dir.glob("*.s4p")):
        name = s4p_path.stem
        rel = s4p_path.relative_to(root).as_posix()
        provenance_files.append(
            {
                "path": rel,
                "mesh": "medium",
                "variant": name,
                "bytes": s4p_path.stat().st_size,
                "sha256": _sha256_file(s4p_path),
            }
        )
        net = read_s4p(s4p_path)
        medium_analyses[name] = analyze_s4p(
            net,
            port_convention="1-2/3-4",
            rise_times_ps=rise_times_ps,
            include_raised_cosine=True,
            n_fft=n_fft,
        )

    # Analyze multi-mesh convergence datasets (coarse, medium, fine, xfine).
    by_level: dict[str, dict[str, dict[str, Any]]] = {"medium": medium_analyses}
    for level in ("coarse", "fine", "xfine"):
        lvl_dir = sparams_root / level
        if not lvl_dir.is_dir():
            continue
        by_level[level] = {}
        for s4p_path in sorted(lvl_dir.glob("*.s4p")):
            name = s4p_path.stem
            rel = s4p_path.relative_to(root).as_posix()
            provenance_files.append(
                {
                    "path": rel,
                    "mesh": level,
                    "variant": name,
                    "bytes": s4p_path.stat().st_size,
                    "sha256": _sha256_file(s4p_path),
                }
            )
            net = read_s4p(s4p_path)
            by_level[level][name] = analyze_s4p(
                net,
                port_convention="1-2/3-4",
                rise_times_ps=(35.0, 50.0, 100.0, 200.0, 300.0),
                include_raised_cosine=False,
                n_fft=n_fft,
            )

    # Compute Roache GCI for every variant present on >= 3 mesh levels.
    convergence_variants: dict[str, dict[str, Any]] = {}
    all_multi_names = sorted(
        {
            name
            for lvl, group in by_level.items()
            for name in group
            if sum(1 for lv in by_level if name in by_level[lv]) >= 3
        }
    )
    for name in all_multi_names:
        levels_present = [lv for lv in ("coarse", "medium", "fine", "xfine") if name in by_level.get(lv, {})]
        skew_50_pairs = [
            (COPPERHEAD_MESH_UM[lv], by_level[lv][name]["timing_gaussian"]["50ps"]["skew_ps"])
            for lv in levels_present
        ]
        gci_50 = compute_gci(skew_50_pairs)
        med_skew_50 = by_level["medium"][name]["timing_gaussian"]["50ps"]["skew_ps"]
        med_bound_50 = comparison_mesh_bound(gci_50, med_skew_50)

        sdd11_pairs = [
            (COPPERHEAD_MESH_UM[lv], by_level[lv][name]["bands"]["0.1-20GHz"]["sdd11_max_db"])
            for lv in levels_present
        ]
        scd21_pairs = [
            (COPPERHEAD_MESH_UM[lv], by_level[lv][name]["bands"]["0.1-20GHz"]["scd21_rms_db"])
            for lv in levels_present
        ]
        per_edge_gci: dict[str, dict[str, Any]] = {}
        for edge in ("35ps", "50ps", "100ps", "200ps", "300ps"):
            if not all(edge in by_level[lv][name]["timing_gaussian"] for lv in levels_present):
                continue
            pairs = [
                (COPPERHEAD_MESH_UM[lv], by_level[lv][name]["timing_gaussian"][edge]["skew_ps"])
                for lv in levels_present
            ]
            g_edge = compute_gci(pairs)
            g_edge["medium_bound_ps"] = comparison_mesh_bound(
                g_edge, by_level["medium"][name]["timing_gaussian"][edge]["skew_ps"]
            )
            per_edge_gci[edge] = g_edge

        convergence_variants[name] = {
            "levels": levels_present,
            "skew_50ps_by_level": {
                lv: by_level[lv][name]["timing_gaussian"]["50ps"]["skew_ps"] for lv in levels_present
            },
            "skew_50ps_gci": gci_50,
            "medium_40um_bound_ps": med_bound_50,
            "skew_by_edge_gci": per_edge_gci,
            "sdd11_max_db_gci": compute_gci(sdd11_pairs),
            "scd21_rms_db_gci": compute_gci(scd21_pairs),
        }

    # Build uncertainty map for all medium variants (direct GCI or borrowed per study rules).
    uncertainties_ps: dict[str, dict[str, Any]] = {}
    for name in medium_analyses:
        if name in convergence_variants:
            uncertainties_ps[name] = {
                "bound_ps": convergence_variants[name]["medium_40um_bound_ps"],
                "source": "direct_multi_mesh_gci",
                "from_variant": name,
            }
        elif name in COPPERHEAD_BORROWED_BOUND_MAP and COPPERHEAD_BORROWED_BOUND_MAP[name] in convergence_variants:
            src = COPPERHEAD_BORROWED_BOUND_MAP[name]
            uncertainties_ps[name] = {
                "bound_ps": convergence_variants[src]["medium_40um_bound_ps"],
                "source": "borrowed_from_converged_family",
                "from_variant": src,
            }
        else:
            uncertainties_ps[name] = {
                "bound_ps": 0.0,
                "source": "single_mesh_unbounded",
                "from_variant": None,
            }

    # Compute delay efficiency eta on microstrip and stripline (50 ps edge).
    ms_ps_per_mm = hammerstad_jensen_microstrip(0.250, 0.200, 4.3)["delay_ps_per_mm"]
    sl_ps_per_mm = math.sqrt(4.3) / C0_MM_PER_PS
    eta_summary: dict[str, dict[str, Any]] = {}
    for name, dl_mm in COPPERHEAD_ADDED_LENGTH_MM.items():
        if name not in medium_analyses:
            continue
        is_sl = name.endswith("_sl")
        is_serp = name.startswith("S_")
        if is_sl:
            ref_name = "B_sl"
            ps_mm = sl_ps_per_mm
        elif is_serp:
            ref_name = "S_ref"
            ps_mm = ms_ps_per_mm
        else:
            ref_name = "B"
            ps_mm = ms_ps_per_mm
        if ref_name not in medium_analyses:
            continue
        ref_skew = medium_analyses[ref_name]["timing_gaussian"]["50ps"]["skew_ps"]
        var_skew = medium_analyses[name]["timing_gaussian"]["50ps"]["skew_ps"]
        nominal_delay = dl_mm * ps_mm
        eta = (ref_skew - var_skew) / nominal_delay
        eta_summary[name] = {
            "reference_variant": ref_name,
            "added_length_mm": dl_mm,
            "nominal_delay_ps": nominal_delay,
            "delay_removed_ps": ref_skew - var_skew,
            "eta_50ps": eta,
        }

    # Check mesh-by-mesh ranking invariance across coarse/medium/fine for {C, D, B}.
    mesh_ranking_check: dict[str, Any] = {}
    for lv in ("coarse", "medium", "fine"):
        grp = by_level.get(lv, {})
        if {"C", "D", "B"}.issubset(grp):
            order = sorted(["C", "D", "B"], key=lambda v: abs(grp[v]["timing_gaussian"]["50ps"]["skew_ps"]))
            mesh_ranking_check[lv] = {
                "order": order,
                "matches_expected_C_lt_D_lt_B": order == ["C", "D", "B"],
                "skews_50ps": {v: grp[v]["timing_gaussian"]["50ps"]["skew_ps"] for v in ("C", "D", "B")},
            }

    # Evaluate main microstrip ranking and stripline ranking.
    ranking_ms = evaluate_ranking(medium_analyses, uncertainties_ps, edge_key="50ps", band_key="0.1-20GHz")
    sl_present = [v for v in ("F_sl", "C_sl", "D_sl", "B_sl") if v in medium_analyses]
    sl_order = sorted(sl_present, key=lambda v: abs(medium_analyses[v]["timing_gaussian"]["50ps"]["skew_ps"]))
    ranking_sl = {
        "expected_order": sl_present,
        "observed_order": sl_order,
        "reproduced": sl_order == sl_present and len(sl_present) == 4,
        "skews_50ps": {v: medium_analyses[v]["timing_gaussian"]["50ps"]["skew_ps"] for v in sl_present},
    }

    # Cross-check against published Copperhead results.json if available.
    published_crosscheck: dict[str, dict[str, Any]] = {}
    if ref_results and "variants" in ref_results:
        for name, an in medium_analyses.items():
            rv = ref_results["variants"].get(name)
            if not rv:
                continue
            our_skew = an["timing_gaussian"]["50ps"]["skew_ps"]
            ref_skew = rv["timing"]["50"]["skew"]
            our_sdd11 = an["bands"]["0.1-20GHz"]["sdd11_max_db"]
            ref_sdd11 = rv["bands"]["0.1-20GHz"]["Sdd11_max_dB"]
            our_scd21 = an["bands"]["0.1-20GHz"]["scd21_rms_db"]
            ref_scd21 = rv["bands"]["0.1-20GHz"]["Scd21_mean_dB"]
            our_zmax = an["tdr"]["z_diff_max_ohm"]
            ref_zmax = rv["tdr_35ps"]["zdiff_max"]
            our_recip = an["quality"]["reciprocity_max_abs_diff"]
            ref_recip = rv["checks"]["reciprocity_max_abs_diff"]
            our_pass = an["quality"]["passivity_max_singular_value"]
            ref_pass = rv["checks"]["passivity_max_singular_value"]
            published_crosscheck[name] = {
                "skew_50ps_ours": our_skew,
                "skew_50ps_published": ref_skew,
                "skew_50ps_diff": our_skew - ref_skew,
                "sdd11_max_db_diff": our_sdd11 - ref_sdd11,
                "scd21_rms_db_diff": our_scd21 - ref_scd21,
                "z_diff_max_ohm_diff": our_zmax - ref_zmax,
                "reciprocity_diff": our_recip - ref_recip,
                "passivity_sigma_diff": our_pass - ref_pass,
            }

    all_s4p_quality_pass = all(
        an["quality"]["quality_pass"]
        for grp in by_level.values()
        for an in grp.values()
    )

    return {
        "schema_version": SCHEMA_VERSION,
        "plan_item": 59,
        "roadmap_step": "D4",
        "hardware_calibrated": False,
        "hardware_accuracy_claim_withheld": True,
        "hardware_disclaimer": HARDWARE_DISCLAIMER,
        "outside_astar": True,
        "provenance": {
            "upstream_repo": COPPERHEAD_STUDY_REPO,
            "upstream_commit": COPPERHEAD_STUDY_COMMIT,
            "upstream_subdir": COPPERHEAD_STUDY_SUBDIR,
            "upstream_license": "none_stated_not_vendored",
            "validated_s4p_count": len(provenance_files),
            "files": provenance_files,
        },
        "all_s4p_quality_pass": all_s4p_quality_pass,
        "medium_variants": medium_analyses,
        "uncertainties_ps": uncertainties_ps,
        "delay_efficiency": eta_summary,
        "mesh_convergence": convergence_variants,
        "mesh_by_mesh_ranking": mesh_ranking_check,
        "ranking_microstrip": ranking_ms,
        "ranking_stripline": ranking_sl,
        "published_crosscheck": published_crosscheck,
        "offline_case_suite": build_offline_case_suite(include_synthetic_sanity=True),
    }


def check_validation_report(report: dict[str, Any]) -> list[str]:
    """Validate structural invariants and scientific guardrails on a validation.json report."""
    errors: list[str] = []
    if report.get("schema_version") != SCHEMA_VERSION:
        errors.append(f"Expected schema_version {SCHEMA_VERSION}, got {report.get('schema_version')!r}")
    if report.get("hardware_calibrated") is not False:
        errors.append("hardware_calibrated must be False until de-embedded coupon measurements exist")
    if report.get("hardware_accuracy_claim_withheld") is not True:
        errors.append("hardware_accuracy_claim_withheld must be True")
    if report.get("outside_astar") is not True:
        errors.append("outside_astar must be True (solver work must remain outside A*)")
    if not report.get("all_s4p_quality_pass"):
        errors.append("all_s4p_quality_pass is False")
    rk = report.get("ranking_microstrip", {})
    if not rk.get("skew_ranking_reproduced"):
        errors.append("Microstrip skew ranking was not reproduced")
    if not rk.get("mode_conversion_ranking_reproduced"):
        errors.append("Microstrip mode-conversion ranking was not reproduced")
    if not rk.get("all_adjacent_separated_beyond_uncertainty"):
        errors.append("Not all adjacent core variants are separated beyond mesh uncertainty")
    gate = rk.get("surrogate_model_gate", {})
    if gate.get("hardware_calibrated") is not False or gate.get("hardware_accuracy_claim_withheld") is not True:
        errors.append("Surrogate gate must explicitly withhold hardware accuracy claims")
    suite = report.get("offline_case_suite", {})
    if "independent_4layer_stackup" not in suite:
        errors.append("Missing independent_4layer_stackup case suite")
    if len(suite.get("via_and_launch_cases", [])) < 3:
        errors.append("Expected at least 3 paired-via / pad-launch cases")
    fc = suite.get("fieldcraft", {})
    if "straight_pair_control_spec" not in fc:
        errors.append("Missing FieldCraft straight_pair_control_spec")
    return errors


def render_markdown_report(report: dict[str, Any]) -> str:
    """Render a plain-language Markdown validation report from a validation.json dict."""
    lines: list[str] = []
    lines.append("# Step D4 / Plan item 59: Offline differential-pair meander validation")
    lines.append("")
    lines.append(
        "> **Scope & claim boundary.** " + report.get("hardware_disclaimer", HARDWARE_DISCLAIMER)
    )
    lines.append("> All analysis and field-solver specification work is strictly offline (outside A* search).")
    lines.append("")

    prov = report["provenance"]
    lines.append("## Provenance")
    lines.append("")
    lines.append(f"- Published study: `{prov['upstream_repo']}` (`{prov['upstream_subdir']}`), commit `{prov['upstream_commit']}`.")
    lines.append(
        f"- Licence hygiene: upstream repository has no stated licence (`{prov['upstream_license']}`). "
        f"Raw `.s4p` files ({prov['validated_s4p_count']} files) were validated out-of-tree by "
        "`tools/meander_validation.py` with SHA-256 hashes recorded in `validation.json`; no third-party "
        "`.s4p` files or upstream scripts are vendored into HyperRoute."
    )
    lines.append("- Port convention verified against Touchstone metadata and low-frequency thru paths: `1-2/3-4` (`1=P_near, 2=N_near, 3=P_far, 4=N_far`, 50 Ω single-ended, 100 Ω differential, 25 Ω common).")
    lines.append("")

    lines.append("## Core geometry ranking and metrics (medium 40 µm mesh, 50 ps Gaussian edge, 0.1–20 GHz)")
    lines.append("")
    rk = report["ranking_microstrip"]
    med = report["medium_variants"]
    eta = report["delay_efficiency"]
    lines.append(
        "| Variant | Role | Skew (ps) | ± Bound (ps) | Bound source | η | |S_cd21| RMS (dB) | |S_dd11| max (dB) | Z_diff max (Ω) | Reciprocity | Passivity σ_max |"
    )
    lines.append("|---|---|---:|---:|---|---:|---:|---:|---:|---:|---:|")
    display_order = ["A", "F", "C", "C_far", "D", "B", "E", "F_cal", "C_cal", "D_cal"]
    for v in display_order:
        if v not in med:
            continue
        an = med[v]
        role = COPPERHEAD_VARIANT_ROLES.get(v, (v, ""))[0]
        skew = an["timing_gaussian"]["50ps"]["skew_ps"]
        u = report["uncertainties_ps"][v]
        u_src = "direct" if u["source"] == "direct_multi_mesh_gci" else f"borrowed ({u['from_variant']})"
        eta_str = f"{eta[v]['eta_50ps']:.2f}" if v in eta else "—"
        scd = an["bands"]["0.1-20GHz"]["scd21_rms_db"]
        sdd = an["bands"]["0.1-20GHz"]["sdd11_max_db"]
        zmax = an["tdr"]["z_diff_max_ohm"]
        rec = an["quality"]["reciprocity_max_abs_diff"]
        sig = an["quality"]["passivity_max_singular_value"]
        lines.append(
            f"| `{v}` | {role} | {skew:.2f} | ±{u['bound_ps']:.2f} | {u_src} | {eta_str} | "
            f"{scd:.1f} | {sdd:.1f} | {zmax:.1f} | {rec:.2e} | {sig:.4f} |"
        )
    lines.append("")
    lines.append(
        f"- **Published skew ranking reproduced:** `{' < '.join(rk['observed_skew_order'])}` "
        f"(matches `{' < '.join(rk['expected_skew_order'])}`: **{rk['skew_ranking_reproduced']}**)."
    )
    lines.append(
        f"- **Mode-conversion (`|S_cd21|` RMS) ranking reproduced:** `{' < '.join(rk['observed_scd21_order'])}` "
        f"(**{rk['mode_conversion_ranking_reproduced']}**)."
    )
    lines.append(
        f"- **All adjacent core variants separated beyond mesh uncertainty:** **{rk['all_adjacent_separated_beyond_uncertainty']}**."
    )
    if {"F", "C"}.issubset(med):
        f_z = med["F"]["tdr"]["z_diff_max_ohm"]
        f_rl = med["F"]["bands"]["0.1-20GHz"]["sdd11_max_db"]
        c_z = med["C"]["tdr"]["z_diff_max_ohm"]
        c_rl = med["C"]["bands"]["0.1-20GHz"]["sdd11_max_db"]
        tradeoff_note = (
            f" (F achieves lowest residual skew among equal-length bends at the cost of "
            f"Z_diff peak {f_z:.1f} Ω and |S_dd11| {f_rl:.1f} dB, while sparse C keeps "
            f"|S_dd11| at {c_rl:.1f} dB and Z_diff at {c_z:.1f} Ω)."
        )
    else:
        tradeoff_note = "."
    lines.append(
        f"- **Broad trombone impedance/return-loss trade-off confirmed:** **{rk['broad_impedance_tradeoff_confirmed']}**"
        + tradeoff_note
    )
    lines.append(
        f"- **Stripline ranking reproduced:** `{' < '.join(report['ranking_stripline']['observed_order'])}` "
        f"(**{report['ranking_stripline']['reproduced']}**)."
    )
    lines.append("")

    lines.append("## Edge-rate-dependent skew (Gaussian step, medium mesh)")
    lines.append("")
    lines.append("| Variant | 20 ps* (out of 30 GHz band) | 35 ps | 50 ps | 100 ps | 200 ps | 300 ps | 50 ps raised-cosine |")
    lines.append("|---|---:|---:|---:|---:|---:|---:|---:|")
    for v in ("A", "F", "C", "C_far", "D", "B"):
        if v not in med:
            continue
        tg = med[v]["timing_gaussian"]
        trc = med[v].get("timing_raised_cosine", {})
        rc50 = trc["50ps"]["skew_ps"] if "50ps" in trc else float("nan")
        vals = [tg[k]["skew_ps"] for k in ("20ps", "35ps", "50ps", "100ps", "200ps", "300ps") if k in tg]
        if len(vals) == 6:
            lines.append(
                f"| `{v}` | {vals[0]:.2f} | {vals[1]:.2f} | {vals[2]:.2f} | {vals[3]:.2f} | "
                f"{vals[4]:.2f} | {vals[5]:.2f} | {rc50:.2f} |"
            )
    lines.append("")
    lines.append(
        "*The 20 ps Gaussian edge has a -20 dB bandwidth of 43.8 GHz, exceeding the 30 GHz simulation band "
        "(`in_band = false`); 35 ps (25.0 GHz) through 300 ps lie within the 30 GHz band. Following the "
        "published study, primary ranking is evaluated at 50 ps with 35–300 ps in-band sweeps."
    )
    lines.append("")

    lines.append("## Mesh convergence (Roache GCI, 50 ps edge)")
    lines.append("")
    lines.append("| Variant | 60 µm (ps) | 40 µm (ps) | 27 µm (ps) | 18 µm (ps) | Behaviour | Finest GCI (ps) | 40 µm bound (ps) |")
    lines.append("|---|---:|---:|---:|---:|---|---:|---:|")
    for v, c in report["mesh_convergence"].items():
        lvl = c["skew_50ps_by_level"]
        gci = c["skew_50ps_gci"]
        s60 = f"{lvl['coarse']:.2f}" if "coarse" in lvl else "—"
        s40 = f"{lvl['medium']:.2f}" if "medium" in lvl else "—"
        s27 = f"{lvl['fine']:.2f}" if "fine" in lvl else "—"
        s18 = f"{lvl['xfine']:.2f}" if "xfine" in lvl else "—"
        beh = "monotonic" if gci["monotonic"] else "oscillatory"
        lines.append(
            f"| `{v}` | {s60} | {s40} | {s27} | {s18} | {beh} | ±{gci['gci_finest']:.2f} | ±{c['medium_40um_bound_ps']:.2f} |"
        )
    lines.append("")
    if report["mesh_by_mesh_ranking"]:
        lines.append("Mesh-by-mesh ranking invariance (`C < D < B` at 50 ps):")
        for lv, info in report["mesh_by_mesh_ranking"].items():
            lines.append(
                f"- `{lv}` ({COPPERHEAD_MESH_UM[lv]:g} µm): `{' < '.join(info['order'])}` "
                f"(matches: **{info['matches_expected_C_lt_D_lt_B']}**)"
            )
        lines.append("")

    if report["published_crosscheck"]:
        lines.append("## Independent clean-room cross-check against published results.json")
        lines.append("")
        lines.append("| Variant | ΔSkew 50 ps (ps) | Δ|S_dd11| (dB) | Δ|S_cd21| RMS (dB) | ΔZ_diff max (Ω) | Δσ_max |")
        lines.append("|---|---:|---:|---:|---:|---:|")
        for v in ("A", "B", "C", "C_far", "D", "F", "E"):
            if v not in report["published_crosscheck"]:
                continue
            cc = report["published_crosscheck"][v]
            lines.append(
                f"| `{v}` | {cc['skew_50ps_diff']:+.4f} | {cc['sdd11_max_db_diff']:+.4f} | "
                f"{cc['scd21_rms_db_diff']:+.4f} | {cc['z_diff_max_ohm_diff']:+.3f} | {cc['passivity_sigma_diff']:+.2e} |"
            )
        lines.append("")
        lines.append(
            "Note: `Δσ_max ≈ +5×10⁻⁶` occurs because our passivity check evaluates every frequency point "
            "including DC (`0 Hz`), whereas the published check table evaluated non-DC points starting at `10 MHz`."
        )
        lines.append("")

    suite = report["offline_case_suite"]
    ind = suite["independent_4layer_stackup"]
    lines.append("## Independent 4-layer stackup and via/launch cases (coupled to D1 KiCadStackup)")
    lines.append("")
    lines.append(
        f"- **Independent stackup (`{ind['stackup_id']}`):** 4-layer `F.Cu / In1.Cu (GND) / In2.Cu (PWR) / B.Cu`, "
        "`h = 100 µm`, `Er = 3.7`, `tan_d = 0.004`, `w = 130 µm`, `gap = 130 µm` (`pitch = 260 µm`, "
        f"Hammerstad–Jensen single-line `Z0 = {ind['hammerstad_jensen_single_line']['z0_ohm']:.1f} Ω`, "
        f"`ε_eff = {ind['hammerstad_jensen_single_line']['eps_eff']:.3f}`, "
        f"`{ind['hammerstad_jensen_single_line']['delay_ps_per_mm']:.3f} ps/mm`, "
        f"U-bend ΔL = `{ind['bend_mismatch_mm']:.3f} mm`, nominal skew = `{ind['nominal_single_line_skew_ps']:.2f} ps`)."
    )
    lines.append("- **Via and launch transition cases:**")
    for vc in suite["via_and_launch_cases"]:
        lines.append(f"  - `{vc['case_id']}` ({vc['kind']}): {vc['description']}")
    lines.append("")
    if "analytical_mtl_synthetic_sanity" in suite:
        lines.append(
            "Analytical MTL synthetic sanity checks (passive/reciprocal pipeline check only — **not** 3D EM field solutions):"
        )
        lines.append("")
        lines.append("| Synthetic case | Port conv. | Quality | |S_dd11| max (dB) | Z_diff min–max (Ω) | Skew 50 ps (ps) |")
        lines.append("|---|---|---|---:|---:|---:|")
        for cid, sr in suite["analytical_mtl_synthetic_sanity"].items():
            lines.append(
                f"| `{cid}` | `{sr['port_convention']}` | {'PASS' if sr['quality_pass'] else 'FAIL'} | "
                f"{sr['sdd11_max_db_20ghz']:.1f} | {sr['z_diff_min_ohm']:.1f}–{sr['z_diff_max_ohm']:.1f} | "
                f"{sr['skew_50ps']:.2f} |"
            )
        lines.append("")

    fc = suite["fieldcraft"]
    lines.append("## FieldCraft independent solver status and Variant A control specification")
    lines.append("")
    lines.append(
        f"- Checked **{fc['checked_date']}**: latest stable release `{fc['latest_stable_release']['tag']}` "
        f"({fc['latest_stable_release']['published_at']}), latest nightly `{fc['latest_nightly_release']['tag']}` "
        f"({fc['latest_nightly_release']['published_at']})."
    )
    lines.append(
        f"- **Can solve driven 4-port PCB differential pair today:** **{fc['can_solve_driven_pcb_diffpair_4port']}**."
    )
    lines.append("- Verified blockers preventing an independent FieldCraft PCB sweep today:")
    for b in fc["blockers"]:
        lines.append(f"  - `{b['id']}` ({b['source']}): {b['detail']}")
    ctrl = fc["straight_pair_control_spec"]
    lines.append(
        f"- **Ready-to-run control specification (`{ctrl['case_id']}`):** stored in `validation.json` matching "
        "Variant A's stackup (`h=200 µm, Er=4.3, tan_d=0.02@5GHz, t_cu=35 µm`), pair geometry (`w=250 µm, "
        "pitch=508 µm, L=29.510 mm`), 4 single-ended 50 Ω ports (`1-2/3-4`), frequency sweep (`0.1–30 GHz`), "
        "mesh refinement levels (`60 / 40 / 27 µm`), and acceptance gates."
    )
    lines.append("")

    gate = rk["surrogate_model_gate"]
    lines.append("## Surrogate-model readiness gate (for Plan item 60 / Step D5)")
    lines.append("")
    lines.append(f"- `justified_for_item_60_topology_selection`: **{gate['justified_for_item_60_topology_selection']}**")
    lines.append(f"- `requires_independent_second_solver_cross_check`: **{gate['requires_independent_second_solver_cross_check']}** (`{gate['second_solver_status']}`)")
    lines.append(f"- `hardware_calibrated`: **{gate['hardware_calibrated']}** (`hardware_accuracy_claim_withheld: {gate['hardware_accuracy_claim_withheld']}`)")
    lines.append(f"- Rationale: {gate['rationale']}")
    lines.append("")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# CLI entry point
# ---------------------------------------------------------------------------


def _parse_rise_times(raw: str) -> list[float]:
    vals = [float(x.strip()) for x in raw.split(",") if x.strip()]
    if not vals or any(v <= 0.0 for v in vals):
        raise ValueError(f"Invalid rise-times list: {raw!r}")
    return vals


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="meander_validation.py",
        description="Offline differential-pair meander validation and four-port S-parameter analysis (Plan item 59).",
    )
    sub = p.add_subparsers(dest="command", required=True)

    p_an = sub.add_parser("analyze-s4p", help="Analyze a single four-port Touchstone .s4p file.")
    p_an.add_argument("s4p", help="Path to .s4p file.")
    p_an.add_argument("--port-order", choices=("1-2/3-4", "1-3/2-4"), default="1-2/3-4")
    p_an.add_argument("--rise-times", default="20,35,50,100,200,300", help="Comma-separated rise times in ps.")
    p_an.add_argument("--n-fft", type=int, default=32768)
    p_an.add_argument("--out-json", help="Optional path to write JSON report.")

    p_val = sub.add_parser("validate-copperhead", help="Validate a local checkout of copperhead-research/diffpair-meanders.")
    p_val.add_argument("--study-dir", required=True, help="Directory containing build/sparams/{coarse,medium,fine,xfine}.")
    p_val.add_argument("--rise-times", default="20,35,50,100,200,300")
    p_val.add_argument("--n-fft", type=int, default=32768)
    p_val.add_argument("--out-json", required=True, help="Output validation.json path.")
    p_val.add_argument("--out-md", help="Optional output Markdown README.md path.")

    p_gen = sub.add_parser("generate-cases", help="Generate offline independent stackup, via/launch, and FieldCraft specs.")
    p_gen.add_argument("--out-json", required=True, help="Output JSON path.")
    p_gen.add_argument("--no-synthetic", action="store_true", help="Skip analytical MTL synthetic sanity baselines.")

    p_chk = sub.add_parser("check-report", help="Verify invariants and guardrails on a saved validation.json.")
    p_chk.add_argument("report_json", help="Path to validation.json.")
    return p


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.command == "analyze-s4p":
        net = read_s4p(args.s4p)
        res = analyze_s4p(
            net,
            port_convention=args.port_order,
            rise_times_ps=_parse_rise_times(args.rise_times),
            n_fft=args.n_fft,
        )
        text = json.dumps(res, indent=2)
        if args.out_json:
            Path(args.out_json).write_text(text + "\n", encoding="utf-8", newline="\n")
        else:
            print(text)
        return 0 if res["quality"]["quality_pass"] else 2

    if args.command == "validate-copperhead":
        report = validate_copperhead_directory(
            args.study_dir,
            rise_times_ps=_parse_rise_times(args.rise_times),
            n_fft=args.n_fft,
        )
        out_json = Path(args.out_json)
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8", newline="\n")
        if args.out_md:
            out_md = Path(args.out_md)
            out_md.parent.mkdir(parents=True, exist_ok=True)
            out_md.write_text(render_markdown_report(report), encoding="utf-8", newline="\n")
        errs = check_validation_report(report)
        if errs:
            for e in errs:
                print(f"FAIL: {e}", file=sys.stderr)
            return 1
        print(
            f"Validated {report['provenance']['validated_s4p_count']} .s4p files; "
            f"microstrip ranking reproduced={report['ranking_microstrip']['skew_ranking_reproduced']}"
        )
        return 0

    if args.command == "generate-cases":
        suite = build_offline_case_suite(include_synthetic_sanity=not args.no_synthetic)
        out_json = Path(args.out_json)
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(suite, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(f"Wrote offline case suite to {out_json}")
        return 0

    if args.command == "check-report":
        report = json.loads(Path(args.report_json).read_text(encoding="utf-8"))
        errs = check_validation_report(report)
        if errs:
            for e in errs:
                print(f"FAIL: {e}", file=sys.stderr)
            return 1
        print(f"OK: {args.report_json} passes all Step D4 validation invariants")
        return 0

    return 2  # pragma: no cover


if __name__ == "__main__":  # pragma: no cover
    sys.exit(main())
