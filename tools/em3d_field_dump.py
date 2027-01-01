# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Convert saved peak phasors to the SI file that decode_em_field_dump reads.

Use NumPy for FDTD NPZ files. Install meshio for Palace VTU and VTK files.
The calculator never opens a file or runs this converter.
"""

import hashlib
import json
import math
from pathlib import Path
import re


def _check(ok, message):
    if not ok:
        raise ValueError(message)


def _tetra(path, names, scale):
    import meshio
    import numpy as np

    mesh = meshio.read(path)
    _check(mesh.cells and all(c.type == "tetra" for c in mesh.cells), "Expected linear tetrahedra")
    points = np.asarray(mesh.points)
    indices = mesh.cells_dict["tetra"]
    _check(points.shape[1:] == (3,) and np.all((indices >= 0) & (indices < len(points))), "Bad mesh")
    corners = points[indices] * scale
    cells = {k: v["tetra"] for k, v in mesh.cell_data_dict.items()}
    # Do not combine cell and point arrays or infer a missing imaginary part.
    fields = {}
    for key, (real, imag) in names.items():
        at_nodes = real in mesh.point_data
        data = mesh.point_data if at_nodes else cells
        _check(real in data and imag in data and real != imag, "Missing field pair")
        a, b = data[real], data[imag]
        _check(a.shape == b.shape == (len(points) if at_nodes else len(indices), 3)
               and np.isrealobj(a) and np.isrealobj(b), "Bad field pair")
        field = a + 1j * b
        fields[key] = field[indices] if at_nodes else field[:, None, :]
    return corners, fields, cells


def _cartesian(path):
    import numpy as np

    with np.load(path, allow_pickle=False) as data:
        axes = [data[k] for k in ("z_m", "y_m", "x_m")]
        for axis in axes:
            _check(axis.ndim == 1 and len(axis) > 1 and np.isrealobj(axis)
                   and np.all(axis[1:] > axis[:-1]), "Bad FDTD axis")

        # Use X as the first index that changes in both cells and corners.
        def grid(offset):
            xyz = np.meshgrid(*(a[offset:] if offset else a[:-1] for a in axes), indexing="ij")
            return np.stack(xyz[::-1], axis=-1).reshape(-1, 3)

        corners = np.stack([grid(0), grid(1)], axis=1)
        shape = tuple(len(a) for a in axes)
        cells = tuple(n - 1 for n in shape)
        fields = {}
        for k in ("E", "H", "J"):
            if k not in data:
                continue
            field = data[k]
            _check(np.iscomplexobj(field), "Expected complex peak phasors")
            if field.shape == cells + (3,):
                fields[k] = field.reshape(-1, 1, 3)
            else:
                _check(field.shape == shape + (3,), "Expected collocated FDTD fields")
                nodes = np.lib.stride_tricks.sliding_window_view(field, (2, 2, 2), axis=(0, 1, 2))
                fields[k] = np.moveaxis(nodes, 3, -1).reshape(-1, 8, 3)
        masks = {}
        for k in data:
            if k.lower() in ("calibrated", "absorbing", "pml"):
                mask = data[k]
                _check(mask.shape == cells, "Bad FDTD mask")
                masks[k] = mask.ravel()
        return corners, fields, masks


def field_dump(path, *, pose_id, run_id, board_sha256, frequency_hz, domains, materials,
               vtk_fields=None, metres_per_unit=1., calibrated=None, absorbing=None):
    """Return bytes for one solve. Supply one row per cell, in source order.

    Each material row gives epsilon, mu, sigma, sheet resistance and loss tangent.
    Supply both masks with the source or as arrays here. A second mask can only
    restrict access. Include all PML and absorbing cells in the absorbing mask.
    """
    import numpy as np

    path = Path(path)
    _check(re.fullmatch("[0-9a-f]{64}", board_sha256) and pose_id and run_id
           and math.isfinite(frequency_hz) and frequency_hz > 0, "Bad solve key")
    if path.suffix.lower() == ".npz":
        _check(vtk_fields is None and metres_per_unit == 1., "FDTD coordinates must be in metres")
        corners, fields, masks = _cartesian(path)
    else:
        _check(path.suffix.lower() in (".vtu", ".vtk") and vtk_fields
               and metres_per_unit > 0 and math.isfinite(metres_per_unit), "Bad VTK input")
        corners, fields, masks = _tetra(path, vtk_fields, metres_per_unit)
    count, vertices, _ = corners.shape
    _check(0 < count <= 0xffffffff and set(fields) in (set("EH"), set("EHJ")), "Expected E and H")
    order = "EHJ" if "J" in fields else "EH"
    values = np.stack([fields[k] for k in order], axis=2)
    materials = np.asarray(materials)
    _check(materials.shape == (count, 5) and np.isrealobj(materials) and np.all(materials >= 0)
           and all(np.isfinite(a).all() for a in (materials, corners, values)), "Bad SI values")

    def flag(name, extra):
        parts = [np.asarray(m) for k, m in masks.items() if k.lower() == name]
        if extra is not None:
            parts.append(np.asarray(extra))
        if name == "absorbing":
            parts.extend(np.asarray(m) for k, m in masks.items() if k.lower() == "pml")
        _check(parts and all(m.shape == (count,) and np.isin(m, [0, 1]).all() for m in parts),
               "Missing or invalid " + name + " mask")
        return np.all(parts, axis=0) if name == "calibrated" else np.any(parts, axis=0)

    # Little-endian IEEE binary64. Each complex component holds real then imaginary.
    samples = values.shape[1]
    rows = np.empty(count, dtype=[("layout", "u1", 3), ("material", "<f8", 5),
                                  ("corners", "<f8", (vertices, 3)),
                                  ("fields", "<c16", (samples, len(order), 3))])
    rows["layout"][:, :2] = vertices, samples
    rows["layout"][:, 2] = flag("calibrated", calibrated) + 2 * flag("absorbing", absorbing)
    rows["material"], rows["corners"], rows["fields"] = materials, corners, values
    header = dict(pose_id=pose_id, run_id=run_id, board_sha256=board_sha256,
                  frequency_hz=frequency_hz, domains=domains, cells=count, has_j="J" in fields)
    manifest = json.dumps(header, sort_keys=True, separators=(",", ":"), allow_nan=False)
    body = manifest.encode("ascii") + b"\n" + rows.tobytes()
    return b"kr.em3d.phasors.1\n" + hashlib.sha256(body).hexdigest().encode("ascii") + b"\n" + body
