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

    def test_auto_route_counts_only_shared_edges(self):
        # Each new triangle shares one edge with the preceding triangle.
        points = [[i, y, 0] for i in range(1502) for y in (0, 1)]
        faces = []
        for i in range(0, 3002, 2):
            faces.extend([[i, i+2, i+1], [i+1, i+2, i+3]])
        request = dict(job(), vertices_m=points, triangles=faces[:-1], routing="auto",
                       schema="kr.em3d.bem", schema_version=1)
        with patch.object(bem.importlib, "import_module", side_effect=ImportError) as load:
            self.assertEqual(bem.solve(request), {
                "schema": "kr.em3d.bem", "schema_version": 1, "status": "native",
                "backend": "em3d_cma", "interior_edges": 3000})
            load.assert_not_called()
            request["triangles"] = faces
            result = bem.solve(request)
            self.assertEqual(result["status"], "unavailable")
            self.assertEqual(result["interior_edges"], 3001)
            self.assertEqual(result["backend"], "Bempp-cl")
            self.assertEqual(load.call_args_list[0].args, ("bempp_cl.api",))
        run = subprocess.run([sys.executable, "-I", "-S", bem.__file__],
                             input=json.dumps(request), capture_output=True, text=True, check=True)
        self.assertEqual(json.loads(run.stdout), result)
        with patch.object(bem, "_worker", return_value={"status": "ok"}) as worker:
            self.assertEqual(bem.solve(request)["status"], "ok")
            self.assertEqual(worker.call_args.args[-1], 3001)
        for flag in ({"finite_dielectric_stack": True}, {"dielectric_layers": [2, 4]}):
            with patch.object(bem, "_worker") as worker, self.assertRaisesRegex(ValueError, "PEC"):
                bem.solve(dict(request, **flag))
            worker.assert_not_called()

    def test_schema_refuses_unknown_materials_and_duplicate_fields(self):
        for change in (dict(schema="other"), dict(schema_version=True), dict(schema_version=2),
                       dict(routing="fallback"), dict(stackup={"layers": 2}),
                       dict(dielectric_layers=0), dict(finite_dielectric_stack=0),
                       dict(vertices_m={}), dict(triangles={}), dict(frequency_hz=1e308)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                bem.solve(dict(job(), **change))
        payload = json.dumps(dict(job(), finite_dielectric_stack=True))
        for message in (payload, payload[:-1] + ', "finite_dielectric_stack": false}'):
            run = subprocess.run([sys.executable, "-I", "-S", bem.__file__],
                                 input=message, capture_output=True, text=True)
            self.assertEqual(run.returncode, 2)
            result = json.loads(run.stdout)
            self.assertEqual(result["status"], "refused")
            self.assertEqual(result["schema_version"], 1)
            self.assertIn("PEC" if message == payload else "duplicate", result["reason"])
        self.assertEqual(bem.validate(job())[:2], (job()["vertices_m"], job()["triangles"]))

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
        space.local2global.tolist.return_value = [[0, 0, 0], [0, 0, 0]]
        space.local_multipliers.tolist.return_value = [[0, 1, 0], [-1, 0, 0]]
        solution.coefficients = [2-3j]
        api.linalg.gmres.return_value = (solution, 0)
        with patch.dict(sys.modules, {"numpy": np}), patch.object(
                bem.importlib, "import_module", return_value=api):
            with patch.object(sys, "stdin", io.StringIO(json.dumps(job()))), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(bem.main(), 0)
            result = json.loads(out.getvalue())
            self.assertEqual(result["coefficients"], [[2, -3]])
            self.assertEqual(result["local_multipliers"], [[0, 1, 0], [-1, 0, 0]])
            self.assertEqual(result["local_to_global"], [[0, 0, 0], [0, 0, 0]])
            self.assertEqual(result["interior_edges"], 1)
            self.assertEqual(result["backend"], "Bempp-cl")
            self.assertEqual(result["status"], "ok")
            trace = api.GridFunction.call_args.kwargs["fun"]
            field = MagicMock()
            trace([0, 0, 0], [0, 1, 0], 0, field)
            field.__setitem__.assert_called_once()
            self.assertAlmostEqual(api.operators.boundary.maxwell.electric_field.call_args.args[3],
                                   2*math.pi*1e9/299792458)
            for signs in ([], [[1], [-1]], [[0, 2, 0], [-1, 0, 0]],
                          [[0, 1, 0], [1, 0, 0]], [[0, 1, 0], [0, 0, 0]]):
                space.local_multipliers.tolist.return_value = signs
                with self.subTest(signs=signs), self.assertRaisesRegex(ValueError, "RWG"):
                    bem.solve(job())
            space.global_dof_count = 2
            with self.assertRaisesRegex(ValueError, "dimension"):
                bem.solve(job())
            space.global_dof_count = 1
            solution.coefficients = [complex(math.inf)]
            with self.assertRaises(ValueError):
                bem.solve(job())
            api.linalg.gmres.return_value = (solution, 1)
            self.assertEqual(bem.solve(job())["status"], "unresolved")


if __name__ == "__main__":
    unittest.main()
