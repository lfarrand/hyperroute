# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline study objects. Dimensions are nm in cutouts and SI in analysis APIs."""
from __future__ import annotations

import cmath
import copy
from dataclasses import dataclass
from importlib import import_module
import json
import math
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
from typing import Any, Callable, Literal, Sequence

# Reuse the repository's cutout validator, Touchstone ordering and singular-value bound.
_palace = import_module(__package__.rpartition(".")[0] + ".em3d_palace"
                        if "." in __package__ else "em3d_palace")
Document = dict[str, Any]
Mode = Literal["Driven", "Eigenmode", "FDTD", "PyPEEC", "CMA", "SBR"]
Matrix = list[list[complex]]


def _positive(*values: float) -> None:
    if not all(math.isfinite(x) and x > 0 for x in values):
        raise ValueError("expected positive finite values")


@dataclass(frozen=True)
class Board:
    path: Path

    def __post_init__(self) -> None:
        if self.path.suffix != ".kicad_pcb" or not self.path.is_file():
            raise ValueError("expected a local KiCad board")


@dataclass(frozen=True)
class CutoutBuilder:
    box_nm: tuple[int, int, int, int]
    ports: Sequence[Document]
    boundary_padding_nm: int
    plating_nm: int
    margin_nm: int = 0

    def request(self) -> Document:
        x, y, right, bottom = self.box_nm
        _positive(right-x, bottom-y, self.boundary_padding_nm, self.plating_nm)
        if self.margin_nm < 0 or not self.ports:
            raise ValueError("invalid margin or missing ports")
        return dict(box_nm=list(self.box_nm), ports=list(self.ports), margin_nm=self.margin_nm,
                    boundary_padding_nm=self.boundary_padding_nm, plating_nm=self.plating_nm)


@dataclass(frozen=True)
class Project:
    board: Board
    router: str = "hyperroute"

    def export(self, builder: CutoutBuilder) -> bytes:
        """Return the native CLI bytes, preserving its request and board hashes."""
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "request.json"
            path.write_text(json.dumps(builder.request(), allow_nan=False), encoding="utf-8")
            cmd = [self.router, "--pcb-in", str(self.board.path), "--em-cutout", str(path)]
            return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, timeout=120).stdout

    def extract(self, spec: Path, output: Path, ohm: float = 50) -> TouchstoneNetwork:
        subprocess.run([self.router, "--pcb-in", str(self.board.path), "--fdtd-extract", str(spec),
                        "--output", str(output)], check=True, timeout=1800)
        return TouchstoneNetwork.read(output, 2, ohm)


@dataclass(frozen=True)
class StackupMaterials:
    cutout: Document

    def dielectric(self, layer: int, eps_r: float, tan_delta: float) -> Document:
        _positive(eps_r)
        if layer < 0 or eps_r < 1 or not math.isfinite(tan_delta) or tan_delta < 0:
            raise ValueError("invalid material")
        result = copy.deepcopy(self.cutout)
        ply = result["stackup"][layer]
        if "dk" not in ply or "df" not in ply:
            raise ValueError("expected dielectric ply")
        ply.update(dk=eps_r, df=tan_delta)
        return result


@dataclass(frozen=True)
class WavePort:
    attribute: int  # External modal surface in the supplied mesh.
    mode: int = 1
    offset_nm: int = 0


@dataclass(frozen=True)
class LumpedPort:
    attribute: int
    ohm: float = 50


@dataclass(frozen=True)
class FloquetPort:
    attribute: int
    order: tuple[int, int]
    polarization: Literal["TE", "TM", "RHCP", "LHCP"]


@dataclass(frozen=True)
class Setup:
    mode: Mode
    hz: tuple[float, ...]
    ports: tuple[WavePort | LumpedPort | FloquetPort, ...] = ()
    amr_tol: float = 0.01
    max_iterations: int = 5

    def __post_init__(self) -> None:
        if self.mode not in ("Driven", "Eigenmode", "FDTD", "PyPEEC", "CMA", "SBR"):
            raise ValueError("unknown setup")
        _positive(self.amr_tol, self.max_iterations, *self.hz)
        if not self.hz or any(b <= a for a, b in zip(self.hz, self.hz[1:])):
            raise ValueError("expected increasing frequencies")

    def palace(self, cutout: Document, drive: int = 1) -> Document:
        """Build a deck for an externally prepared mesh with the declared face IDs."""
        model = _palace.Model(cutout)
        if self.mode not in ("Driven", "Eigenmode"):
            raise ValueError("expected Palace setup")
        if self.mode == "Eigenmode":
            return dict(Problem=dict(Type=self.mode), Model=dict(Mesh="mesh.msh", L0=0.001),
                        Domains=dict(Materials=[dict(Attributes=[_palace.AIR], Permittivity=1.0)]
                                     + [dict(Attributes=[i], Permittivity=ply["dk"], LossTan=ply["df"])
                                        for i, (_, _, ply) in enumerate(model.plies, 2)]),
                        Boundaries=dict(PEC=dict(Attributes=list(range(1, len(model.nets)+2)))),
                        Solver=dict(Order=2, Eigenmode=dict(Target=self.hz[0]/1e9)))
        if len(self.hz) < 2 or not 1 <= drive <= len(self.ports) or len(self.ports) != len(model.ports):
            raise ValueError("incomplete driven setup")
        config: Document = _palace.config(model, self.mode, self.hz, 50, drive, order=2)
        config["Model"]["Refinement"] = dict(Tol=self.amr_tol, MaxIts=self.max_iterations)
        config["Solver"]["Driven"] = dict(Samples=[dict(Type="Point", Freq=[f/1e9 for f in self.hz])])
        boundaries = config["Boundaries"]
        original = boundaries.pop("LumpedPort")
        for index, port in enumerate(self.ports, 1):
            _positive(port.attribute)
            row = dict(Index=index, Attributes=[port.attribute], Excitation=index == drive)
            if isinstance(port, WavePort):
                _positive(port.mode)
                row.update(Mode=port.mode, Offset=port.offset_nm/1e6)
                kind = "WavePort"
            elif isinstance(port, LumpedPort):
                _positive(port.ohm)
                row.update(Direction=original[index-1]["Direction"], R=port.ohm)
                kind = "LumpedPort"
            else:
                if port.polarization not in ("TE", "TM", "RHCP", "LHCP") or len(port.order) != 2:
                    raise ValueError("invalid Floquet mode")
                row.update(Order=list(port.order), Polarization=port.polarization)
                kind = "FloquetPort"
            boundaries.setdefault(kind, []).append(row)
        return config

    def pypeec(self, cutout: Document, analysis: Document, python: str = sys.executable) -> Document:
        """Run the repository adapter. Preserve escalation and unresolved diagnostics."""
        if self.mode != "PyPEEC":
            raise ValueError("expected PyPEEC setup")
        adapter = Path(__file__).resolve().parents[1] / "em3d_pypeec.py"
        with tempfile.TemporaryDirectory() as work:
            board, spec = Path(work)/"board.json", Path(work)/"analysis.json"
            board.write_text(json.dumps(cutout, allow_nan=False), encoding="utf-8")
            spec.write_text(json.dumps(dict(analysis, frequencies_hz=list(self.hz)), allow_nan=False),
                            encoding="utf-8")
            proc = subprocess.run([sys.executable, str(adapter), str(board), str(spec), "--python", python],
                                  capture_output=True, timeout=1900)
            if proc.returncode not in (0, 2) or not proc.stdout:
                raise RuntimeError(proc.stderr.decode(errors="replace"))
            result: Document = json.loads(proc.stdout)
            return result

    def fdtd(self, delay_s: float, line_ohm: float, load_ohm: float | None = None,
             reference: float = 50, cells: int = 32) -> TouchstoneNetwork:
        """One-dimensional TEM Yee line. Specify antenna radiation resistance for S11,
        or omit it for a reciprocal through coupon. No inferred 3D radiation pattern.
        """
        _positive(delay_s, line_ohm, reference)
        if self.mode != "FDTD" or not 2 <= cells <= 512 or len(self.hz) > 1024:
            raise ValueError("invalid FDTD setup or budget")
        load = reference if load_ohm is None else load_ohm
        _positive(load)
        dt = delay_s/cells
        if self.hz[-1]*dt >= 0.5:
            raise ValueError("frequency above Nyquist")
        # At CFL=1 each impulse advances one cell per step. The two half-cell
        # boundary capacitances use trapezoidal source and load conductances.
        left, right = line_ohm/reference, line_ohm/load
        v, current = [0.0]*(cells+1), [0.0]*cells
        reflected: list[float] = []
        transmitted: list[float] = []
        for tick in range(64*cells):
            for i in range(cells):
                current[i] += v[i]-v[i+1]  # scaled by characteristic impedance
            for i in range(1, cells):
                v[i] += current[i-1]-current[i]
            incident = 1.0 if tick == 0 else 0.0
            source = 1.0 if tick < 2 else 0.0  # endpoint sum of the incident impulse
            v[0] = ((1-left)*v[0] + 2*(left*source-current[0]))/(1+left)
            v[-1] = ((1-right)*v[-1] + 2*current[-1])/(1+right)
            reflected.append(v[0]-incident)
            transmitted.append(v[-1])
        if max(map(abs, v+current)) > 1e-9:
            raise ValueError("truncated FDTD response")

        def dft(trace: list[float], f: float) -> complex:
            return sum((x*cmath.exp(-2j*math.pi*f*k*dt) for k, x in enumerate(trace) if x), 0j)

        samples: list[tuple[float, Matrix]] = []
        for f in self.hz:
            r, t = dft(reflected, f), dft(transmitted, f)
            samples.append((f, [[r, t], [t, r]] if load_ohm is None else [[r]]))
        return TouchstoneNetwork(samples, reference)


@dataclass(frozen=True)
class OptimetricsStudy:
    budget: int

    def run(self, trials: Sequence[Document], solve: Callable[[Document], bool]) -> list[bool | None]:
        if not 0 < len(trials) <= self.budget:
            raise ValueError("study exceeds solve budget")
        outcomes: list[bool | None] = []
        for trial in trials:
            try:
                outcomes.append(solve(copy.deepcopy(trial)))
            except (TimeoutError, subprocess.TimeoutExpired):
                outcomes.append(None)
        return outcomes

    @staticmethod
    def yield_fraction(outcomes: Sequence[bool | None]) -> float:
        if not outcomes:
            raise ValueError("empty study")
        return outcomes.count(True)/len(outcomes)


class FieldsCalculator:
    @staticmethod
    def energy(electric: Sequence[complex], epsilon: Sequence[float], volume: Sequence[float]) -> float:
        """Time-average electric energy for peak phasors and absolute permittivities."""
        if not electric or len(electric) != len(volume) or len(electric) != len(epsilon):
            raise ValueError("incompatible quadrature")
        _positive(*volume, *epsilon)
        if not all(map(cmath.isfinite, electric)):
            raise ValueError("invalid field")
        return math.fsum(abs(e)**2*eps*dv/4 for e, eps, dv in zip(electric, epsilon, volume))


@dataclass(frozen=True)
class TouchstoneNetwork:
    samples: list[tuple[float, Matrix]]
    ohm: float = 50

    def __post_init__(self) -> None:
        _positive(self.ohm)
        if not self.samples or not self.samples[0][1]:
            raise ValueError("empty network")
        n = len(self.samples[0][1])
        last = -1.0
        for f, matrix in self.samples:
            if not (math.isfinite(f) and f >= 0 and f > last and len(matrix) == n
                    and all(len(row) == n and all(cmath.isfinite(v) for v in row) for row in matrix)):
                raise ValueError("invalid network")
            last = f

    @classmethod
    def read(cls, path: Path, ports: int, ohm: float = 50) -> TouchstoneNetwork:
        _positive(ports)
        return cls(_palace.touchstone(path, ports, ohm), ohm)

    def write(self, path: Path) -> None:
        _palace.write_touchstone(path, self.samples, self.ohm)

    def deembed(self, delays_s: Sequence[float]) -> TouchstoneNetwork:
        if len(delays_s) != len(self.samples[0][1]):
            raise ValueError("supply one matched fixture delay per port")
        return TouchstoneNetwork([(f, [[v*cmath.exp(2j*math.pi*f*(delays_s[i]+delays_s[j]))
                                        for j, v in enumerate(row)] for i, row in enumerate(s)])
                                  for f, s in self.samples], self.ohm)

    def series_match(self, henry: float = 0, farad: float = 0) -> TouchstoneNetwork:
        if len(self.samples[0][1]) != 1 or min(henry, farad) < 0:
            raise ValueError("expected a passive one-port matching network")
        result: list[tuple[float, Matrix]] = []
        for f, s in self.samples:
            w = 2*math.pi*f
            if farad and not w:
                raise ValueError("capacitive match requires positive frequency")
            z = 1j*(w*henry - (1/(w*farad) if farad else 0))/self.ohm
            r = s[0][0]
            result.append((f, [[(2*r+z*(1-r))/(2+z*(1-r))]]))
        return TouchstoneNetwork(result, self.ohm)


@dataclass(frozen=True)
class SerdesChannel:
    """Sampled NRZ margin with Gaussian receiver noise and uncorrelated ISI taps."""
    cursor_v: float
    noise_rms_v: float
    isi_v: tuple[float, ...] = ()

    def com_db(self, error_ratio: float = 1e-5) -> float:
        _positive(self.cursor_v, self.noise_rms_v)
        if not 0 < error_ratio < 0.5:
            raise ValueError("invalid detector error ratio")
        interference = math.hypot(self.noise_rms_v, *self.isi_v)
        return 20*math.log10(self.cursor_v / (-statistics.NormalDist().inv_cdf(error_ratio)*interference))

    def assert_com(self, minimum_db: float) -> None:
        if not self.com_db() >= minimum_db:
            raise AssertionError("insufficient channel operating margin")


def assert_passive(network: TouchstoneNetwork, tolerance: float = 1e-9) -> None:
    if not 0 <= tolerance < 1 or any(not _palace.spectral_bound(s) <= 1+tolerance
                                     for _, s in network.samples):
        raise AssertionError("non-passive scattering matrix")


def assert_converged(report: Document) -> None:
    if report.get("verdict") != "pass":
        raise AssertionError(f"unverified solution: {report.get('diagnostics')}")


def assert_s_mask(network: TouchstoneNetwork, receive: int, drive: int, maximum_db: float) -> None:
    """One-based port numbers in solver order."""
    n = len(network.samples[0][1])
    if not (1 <= receive <= n and 1 <= drive <= n and math.isfinite(maximum_db)):
        raise ValueError("invalid mask")
    for f, s in network.samples:
        if not abs(s[receive-1][drive-1]) <= 10**(maximum_db/20):
            raise AssertionError(f"S{receive}{drive} mask failed at {f} Hz")


@dataclass(frozen=True)
class VerificationSuite:
    masks: tuple[tuple[int, int, float], ...] = ()

    def check(self, network: TouchstoneNetwork, report: Document) -> None:
        assert_converged(report)
        assert_passive(network)
        for mask in self.masks:
            assert_s_mask(network, *mask)
