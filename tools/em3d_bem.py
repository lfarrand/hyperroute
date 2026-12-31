#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline PEC EFIE worker. Read one JSON object on stdin, write one on stdout.

Supply vertices_m and triangles (rows of three, indices zero based), frequency_hz
and unit direction and polarization vectors. The optional Bempp-cl backend uses
its own RWG ordering and orientation. Return those coefficients as [real, imag]
pairs, with local-to-global maps and local multipliers for reconstruction.
The optional schema is kr.em3d.bem, version 1. Set routing to "auto" to
return status "native" through 3000 interior edges. Above that limit, use
Bempp-cl. The default "worker" keeps direct calls for small meshes valid.
Use only vacuum and PEC. Omit dielectric_layers or supply an empty list.
"""
import contextlib
import importlib
import json
import math
import sys


SCHEMA = "kr.em3d.bem"
NATIVE_LIMIT = 3000
FIELDS = {"schema", "schema_version", "routing", "vertices_m", "triangles",
          "frequency_hz", "direction", "polarization", "finite_dielectric_stack",
          "dielectric_layers"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def vector(row):
    require(isinstance(row, list) and len(row) == 3 and
            all(type(x) in (float, int) and math.isfinite(x) for x in row),
            "expected three finite coordinates")
    return row


def _validate(job):
    require(isinstance(job, dict) and job.get("finite_dielectric_stack", False) is False
            and job.get("dielectric_layers", []) == [], "PEC surfaces only")
    require(job.keys() <= FIELDS and job.get("schema", SCHEMA) == SCHEMA
            and type(job.get("schema_version", 1)) is int and job.get("schema_version", 1) == 1
            and job.get("routing", "worker") in ("worker", "auto"), "invalid PEC job schema")
    hz = job["frequency_hz"]
    require(type(hz) in (int, float) and math.isfinite(hz) and hz > 0, "invalid frequency")
    direction, pol = vector(job["direction"]), vector(job["polarization"])
    require(all(abs(math.hypot(*v) - 1) < 1e-10 for v in (direction, pol)) and
            abs(sum(a*b for a, b in zip(direction, pol))) < 1e-10, "invalid plane wave")
    require(isinstance(job["vertices_m"], list) and isinstance(job["triangles"], list),
            "expected vertex and face arrays")
    points = [vector(row) for row in job["vertices_m"]]
    faces = job["triangles"]
    edges, seen = set(), set()
    for face in faces:
        require(isinstance(face, list) and len(face) == 3 and
                all(type(i) is int and 0 <= i < len(points) for i in face), "invalid face")
        key = tuple(sorted(face))
        require(key not in seen, "duplicate face")
        seen.add(key)
        a, b, c = (points[i] for i in face)
        u, v = [x-y for x, y in zip(b, a)], [x-y for x, y in zip(c, a)]
        area2 = math.hypot(*(u[i]*v[i-1] - u[i-1]*v[i] for i in range(3)))
        require(math.isfinite(area2) and area2 > 0, "degenerate face")
        for i, j in zip(face, face[1:] + face[:1]):
            require((i, j) not in edges, "inconsistent winding or non-manifold edge")
            edges.add((i, j))
    count = sum(i < j and (j, i) in edges for i, j in edges)
    require(count > 0, "no RWG interior edge")
    k = 2*math.pi*hz/299792458
    require(math.isfinite(k) and k > 0, "invalid wave number")
    return (points, faces, direction, pol, k), count


def validate(job):
    return _validate(job)[0]


def solve(job):
    args, count = _validate(job)
    report = {"schema": SCHEMA, "schema_version": 1, "interior_edges": count}
    if job.get("routing") == "auto" and count <= NATIVE_LIMIT:
        return dict(report, status="native", backend="em3d_cma")
    return dict(report, backend="Bempp-cl", **_worker(*args, count))


def _worker(points, faces, direction, pol, k, count):
    try:
        try:
            api = importlib.import_module("bempp_cl.api")
        except ImportError:
            api = importlib.import_module("bempp.api")
        import numpy as np
    except ImportError:
        return {"status": "unavailable"}

    grid = api.Grid(np.asarray(points, dtype=float).T, np.asarray(faces, dtype=np.uint32).T)
    rwg = api.function_space(grid, "RWG", 0)
    require(rwg.global_dof_count == count, "invalid RWG dimension")
    snc = api.function_space(grid, "SNC", 0)
    d, e = np.asarray(direction, dtype=float), np.asarray(pol, dtype=float)

    @api.complex_callable
    def trace(x, normal, domain_index, result):
        # Bempp outgoing exp(+ikr) convention, electric tangential trace E x n.
        result[:] = np.cross(e, normal) * np.exp(1j*k*np.dot(x, d))

    rhs = api.GridFunction(rwg, dual_space=snc, fun=trace)
    op = api.operators.boundary.maxwell.electric_field(rwg, rwg, snc, k)
    solution, info = api.linalg.gmres(op, rhs, tol=1e-7, restart=300, maxiter=1500)
    if info != 0:
        return {"status": "unresolved", "gmres_info": int(info)}
    coeff = [[float(z.real), float(z.imag)] for z in solution.coefficients]
    require(len(coeff) == count and all(math.isfinite(x) for z in coeff for x in z),
            "invalid RWG solution")
    indices = rwg.local2global.tolist()
    signs = rwg.local_multipliers.tolist()
    require(len(indices) == len(signs) == len(faces), "invalid RWG maps")
    uses = set()
    for row, multipliers in zip(indices, signs):
        require(len(row) == len(multipliers) == 3, "invalid RWG row")
        for index, sign in zip(row, multipliers):
            require(type(index) is int and 0 <= index < count and sign in (-1, 0, 1),
                    "invalid RWG entry")
            if sign:
                require((index, sign) not in uses, "duplicate RWG entry")
                uses.add((index, sign))
    require(len(uses) == 2*count, "incomplete RWG maps")
    return {"status": "ok", "coefficients": coeff,
            "local_to_global": indices, "local_multipliers": signs}


def unique_fields(pairs):
    fields = dict(pairs)
    require(len(fields) == len(pairs), "duplicate field")
    return fields


def main():
    try:
        with contextlib.redirect_stdout(sys.stderr):
            response = solve(json.load(sys.stdin, object_pairs_hook=unique_fields))
        print(json.dumps(response, sort_keys=True, allow_nan=False))
    except Exception as exc:
        print(json.dumps({"schema": SCHEMA, "schema_version": 1,
                          "status": "refused", "reason": str(exc)}))
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
