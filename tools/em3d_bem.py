#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline PEC EFIE worker. Read one JSON object on stdin, write one on stdout.

Supply vertices_m and triangles (rows of three, indices zero based), frequency_hz
and unit direction and polarization vectors. The optional Bempp-cl backend uses
its own RWG ordering and orientation. Return those coefficients as [real, imag]
pairs, with local-to-global maps and local multipliers for reconstruction.
No package installation, network service, or fallback dielectric model.
"""
import contextlib
import importlib
import json
import math
import sys


def require(ok, message):
    if not ok:
        raise ValueError(message)


def vector(row):
    require(isinstance(row, list) and len(row) == 3 and
            all(type(x) in (float, int) and math.isfinite(x) for x in row),
            "expected three finite coordinates")
    return row


def validate(job):
    require(isinstance(job, dict) and job.get("finite_dielectric_stack", False) is False
            and not job.get("dielectric_layers"), "PEC surfaces only")
    hz = job["frequency_hz"]
    require(type(hz) in (int, float) and math.isfinite(hz) and hz > 0, "invalid frequency")
    direction, pol = vector(job["direction"]), vector(job["polarization"])
    require(all(abs(math.hypot(*v) - 1) < 1e-10 for v in (direction, pol)) and
            abs(sum(a*b for a, b in zip(direction, pol))) < 1e-10, "invalid plane wave")
    points = [vector(row) for row in job["vertices_m"]]
    faces = job["triangles"]
    edges, seen = {}, set()
    for face in faces:
        require(isinstance(face, list) and len(face) == 3 and
                all(type(i) is int and 0 <= i < len(points) for i in face), "invalid face")
        key = tuple(sorted(face))
        require(key not in seen, "duplicate face")
        seen.add(key)
        a, b, c = (points[i] for i in face)
        u, v = [x-y for x, y in zip(b, a)], [x-y for x, y in zip(c, a)]
        require(any(u[i]*v[i-1] != u[i-1]*v[i] for i in range(3)), "degenerate face")
        for i, j in zip(face, face[1:] + face[:1]):
            require((i, j) not in edges, "inconsistent winding or non-manifold edge")
            edges[i, j] = True
    require(any((j, i) in edges for i, j in edges), "no RWG interior edge")
    return points, faces, direction, pol, 2*math.pi*hz/299792458


def solve(job):
    points, faces, direction, pol, k = validate(job)
    try:
        try:
            api = importlib.import_module("bempp_cl.api")
        except ImportError:
            api = importlib.import_module("bempp.api")
        import numpy as np
    except ImportError:
        return {"status": "unavailable", "backend": "Bempp-cl"}

    grid = api.Grid(np.asarray(points, dtype=float).T, np.asarray(faces, dtype=np.uint32).T)
    rwg = api.function_space(grid, "RWG", 0)
    snc = api.function_space(grid, "SNC", 0)
    d, e = np.asarray(direction, dtype=float), np.asarray(pol, dtype=float)

    @api.complex_callable
    def trace(x, normal, domain_index, result):
        # Bempp outgoing exp(+ikr) convention, electric tangential trace E x n.
        result[:] = np.cross(e, normal) * np.exp(1j*k*np.dot(x, d))

    rhs = api.GridFunction(rwg, dual_space=snc, fun=trace)
    op = api.operators.boundary.maxwell.electric_field(rwg, rwg, snc, k)
    solution, info = api.linalg.gmres(op, rhs, tol=1e-7, maxiter=300)
    if info != 0:
        return {"status": "unresolved", "gmres_info": int(info)}
    coeff = [[float(z.real), float(z.imag)] for z in solution.coefficients]
    require(len(coeff) == rwg.global_dof_count and all(math.isfinite(x) for z in coeff for x in z),
            "invalid RWG solution")
    return {"status": "ok", "backend": "Bempp-cl", "coefficients": coeff,
            "local_to_global": rwg.local2global.tolist(),
            "local_multipliers": rwg.local_multipliers.tolist()}


def main():
    try:
        with contextlib.redirect_stdout(sys.stderr):
            response = solve(json.load(sys.stdin))
        print(json.dumps(response, sort_keys=True, allow_nan=False))
    except Exception as exc:
        print(json.dumps({"status": "refused", "reason": str(exc)}))
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
