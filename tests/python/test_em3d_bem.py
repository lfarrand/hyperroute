# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline protocol and backend contract tests. No installed Bempp required."""
import contextlib
import io
import json
import math
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_bem as bem


def job():
    return dict(vertices_m=[[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]],
                triangles=[[0, 1, 2], [0, 2, 3]], frequency_hz=1e9,
                direction=[0, 0, 1], polarization=[1, 0, 0])


class TestWorker(unittest.TestCase):
    def test_standalone_without_site_packages(self):
        run = subprocess.run([sys.executable, "-I", "-S", bem.__file__],
                             input=json.dumps(job()), capture_output=True, text=True, check=True)
        self.assertEqual(json.loads(run.stdout)["status"], "unavailable")

    def test_unavailable_large_surface(self):
        n = 34
        points = [[i, j, 0] for i in range(n) for j in range(n)]
        faces = []
        for i in range(n-1):
            for j in range(n-1):
                a = n*i+j
                faces.extend([[a, a+n, a+n+1], [a, a+n+1, a+1]])
        with patch.object(bem.importlib, "import_module", side_effect=ImportError):
            result = bem.solve(dict(job(), vertices_m=points, triangles=faces))
            self.assertEqual(result["status"], "unavailable")

    def test_refusals(self):
        for change in (dict(finite_dielectric_stack=True), dict(dielectric_layers=[2]),
                       dict(frequency_hz=math.nan), dict(polarization=[0, 0, 1]),
                       dict(direction=[0]), dict(triangles=[[1, 1, 2]]),
                       dict(triangles=[[0, 1, 2], [2, 1, 0]]),
                       dict(triangles=[[0, 1, 2], [2, 0, 3]]),
                       dict(triangles=[[0, 1, 2]]), dict(triangles=[[0, 1, -1]])):
            with self.subTest(change=change), self.assertRaises(ValueError):
                bem.solve(dict(job(), **change))
        with patch.object(sys, "stdin", io.StringIO("{")), contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(bem.main(), 2)
            self.assertEqual(json.loads(out.getvalue())["status"], "refused")

    def test_solver_protocol(self):
        api, np, solution = MagicMock(), MagicMock(), MagicMock()
        api.complex_callable.side_effect = lambda fun: fun
        space = api.function_space.return_value
        space.global_dof_count = 1
        space.local2global.tolist.return_value = [[0], [0]]
        space.local_multipliers.tolist.return_value = [[1], [-1]]
        solution.coefficients = [2-3j]
        api.linalg.gmres.return_value = (solution, 0)
        with patch.dict(sys.modules, {"numpy": np}), patch.object(
                bem.importlib, "import_module", return_value=api):
            with patch.object(sys, "stdin", io.StringIO(json.dumps(job()))), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(bem.main(), 0)
            result = json.loads(out.getvalue())
            self.assertEqual(result["coefficients"], [[2, -3]])
            self.assertEqual(result["local_multipliers"], [[1], [-1]])
            trace = api.GridFunction.call_args.kwargs["fun"]
            field = MagicMock()
            trace([0, 0, 0], [0, 1, 0], 0, field)
            field.__setitem__.assert_called_once()
            self.assertAlmostEqual(api.operators.boundary.maxwell.electric_field.call_args.args[3],
                                   2*math.pi*1e9/299792458)
            solution.coefficients = [complex(math.inf)]
            with self.assertRaises(ValueError):
                bem.solve(job())
            api.linalg.gmres.return_value = (solution, 1)
            self.assertEqual(bem.solve(job())["status"], "unresolved")


if __name__ == "__main__":
    unittest.main()
