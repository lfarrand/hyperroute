# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check the offline phasor conversion and the binary contract with the C++ tests."""

import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

try:
    import numpy as np
except ImportError:
    if os.environ.get("KR_REQUIRE_LIVE") == "1":
        raise
    np = None

try:
    import meshio
except ImportError:
    if os.environ.get("KR_REQUIRE_LIVE") == "1":
        raise
    meshio = None

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from em3d_field_dump import field_dump


def settings():
    return dict(pose_id="p0", run_id="sweep", board_sha256=hashlib.sha256(b"board").hexdigest(),
                frequency_hz=13560000, materials=[[2, 3, 0, .25, .01]],
                domains=[[dict(cell=0, vertices=[[0, 0, 0], [1, 0, 0], [0, 1, 0]])]])


def fdtd():
    return dict(x_m=[0, 2], y_m=[0, 3], z_m=[0, 4],
                calibrated=[[[1]]], absorbing=[[[0]]],
                E=np.tile([3+4j, 0, 0], (2, 2, 2, 1)), H=np.tile([0, 6+8j, 9], (2, 2, 2, 1)),
                J=np.arange(24, dtype=complex).reshape(2, 2, 2, 3))


def unpack(data):
    magic, digest, rest = data.split(b"\n", 2)
    assert magic == b"kr.em3d.phasors.1"
    assert digest.decode() == hashlib.sha256(rest).hexdigest()
    header, payload = rest.split(b"\n", 1)
    return digest.decode(), json.loads(header), payload


class Em3dFieldDumpTest(unittest.TestCase):
    @unittest.skipUnless(np is not None, "Install NumPy for FDTD field conversion tests")
    def test_fdtd(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fields.npz"
            data = fdtd()
            np.savez(path, **data)
            dump = field_dump(path, **settings())
            self.assertEqual(dump, field_dump(path, **settings()))
            digest, header, payload = unpack(dump)
            self.assertTrue(header["has_j"])
            self.assertEqual(payload[:3], bytes([2, 8, 1]))
            self.assertEqual(digest, "6fe150cd764b12d46608328c3c90877ed845df977bf18586b72240fdc64d1668")
            self.assertEqual(unpack(field_dump(path, **settings(), absorbing=[1]))[2][2], 3)
            self.assertEqual(unpack(field_dump(path, **settings(), calibrated=[0]))[2][2], 0)
            # A second mask must never clear a PML cell or restore calibration.
            np.savez(path, **data, PML=[[[1]]], Calibrated=[[[0]]])
            self.assertEqual(unpack(field_dump(path, **settings(), absorbing=[0], calibrated=[1]))[2][2], 2)
            for k in "EHJ":
                data[k] = data[k][:1, :1, :1]
            data["absorbing"] = [[[1]]]
            np.savez(path, **data)
            self.assertEqual(unpack(field_dump(path, **settings(), absorbing=[0]))[2][:3], bytes([2, 1, 3]))
            del data["J"]
            np.savez(path, **data)
            self.assertIs(unpack(field_dump(path, **settings()))[1]["has_j"], False)

    @unittest.skipUnless(np is not None and meshio is not None,
                         "Install NumPy and meshio for Palace field conversion tests")
    def test_palace(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            cell = [("tetra", [[0, 1, 2, 3]])]
            points = np.array([[0, 0, 0], [2, 0, 0], [0, 3, 0], [0, 0, 4]], dtype=float)
            fields = {k: np.tile(v, (4, 1)).astype(float) for k, v in
                      dict(Er=[3, 0, 0], Ei=[4, 0, 0], Hr=[0, 6, 9], Hi=[0, 8, 0]).items()}
            opts = dict(**settings(), vtk_fields={"E": ("Er", "Ei"), "H": ("Hr", "Hi")})
            masks = dict(calibrated=[np.array([1])], absorbing=[np.array([0])])
            for ext in (".vtu", ".vtk"):
                path = tmp_path / ("fields" + ext)
                meshio.write(path, meshio.Mesh(points, cell, point_data=fields, cell_data=masks))
                digest, header, payload = unpack(field_dump(path, **opts))
                self.assertFalse(header["has_j"])
                self.assertEqual(payload[:3], bytes([4, 4, 1]))
                self.assertEqual(digest, "3ca2a790e543945723e75338c01e24b71ef661c9aec5f279d5a418014ae74b78")
            meshio.write(path, meshio.Mesh(points, cell, cell_data={k: [v[:1]] for k, v in fields.items()}))
            with self.assertRaises(ValueError):
                field_dump(path, **opts)
            self.assertEqual(unpack(field_dump(path, **opts, calibrated=[1], absorbing=[0]))[2][:3],
                             bytes([4, 1, 1]))
            with self.assertRaises(ValueError):
                field_dump(path, **settings(), vtk_fields={"E": ("Er", "missing")})

    @unittest.skipUnless(np is not None, "Install NumPy for FDTD field conversion tests")
    def test_reject_bad_arrays(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fields.npz"
            for change in [dict(x_m=[0, 0]), dict(H=[1.]), dict(E=[1j]), dict(absorbing=[[[2]]]),
                           dict(calibrated=[1]), dict(z_m=[0, float("inf")])]:
                np.savez(path, **(fdtd() | change))
                with self.assertRaises(ValueError):
                    field_dump(path, **settings())


if __name__ == "__main__":
    unittest.main()
