# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the item 116 audit with KiCad on copies of the saved boards."""
import cmath
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import pcbnew as k

HERE = Path(__file__).resolve().parent


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def blob(path):
    data = path.read_bytes()
    return hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()


def audit(driver, paths, section=None):
    cmd = [driver]
    if section:
        cmd.extend(["--section", *section])
    output = subprocess.check_output(cmd + paths, encoding="utf-8")
    rows = [json.loads(line) for line in output.splitlines()]
    require(len(rows) == len(paths), "Missing board report")
    return rows


def xy(point):
    return complex(point.x, point.y)


def edges(poly):
    for i in range(poly.OutlineCount()):
        rings = [poly.COutline(i)] + [poly.CHole(i, j) for j in range(poly.HoleCount(i))]
        for ring in rings:
            prev = xy(ring.CPoint(ring.PointCount() - 1))
            for j in range(ring.PointCount()):
                end = xy(ring.CPoint(j))
                if prev != end:
                    yield prev, end
                prev = end


def inside_length(track, poly, sides):
    """Split at ring crossings. Ask KiCad which open intervals are inside."""
    if isinstance(track, k.PCB_VIA):
        return 0, False
    start, end = xy(track.GetStart()), xy(track.GetEnd())
    if start == end:
        return 0, False
    stops = {0.0, 1.0}
    if isinstance(track, k.PCB_ARC):
        centre = xy(track.GetCenter())
        radius = start - centre
        sweep = track.GetAngle().AsRadians()

        def point(t):
            return centre + radius * cmath.exp(1j * sweep * t)

        # Solve the circle equation along each finite edge in local coordinates.
        for a, b in sides:
            c = (centre - a) / (b - a)
            delta = abs(radius / (b - a)) ** 2 - c.imag ** 2
            if delta < 0:
                continue
            for u in (c.real - math.sqrt(delta), c.real + math.sqrt(delta)):
                if 0 <= u <= 1:
                    angle = cmath.phase((a + u * (b - a) - centre) / radius)
                    t = (angle % math.copysign(math.tau, sweep)) / sweep
                    if 0 < t < 1:
                        stops.add(t)
    else:
        def point(t):
            return start + t * (end - start)

        for a, b in sides:
            u, v = (a - start) / (end - start), (b - start) / (end - start)
            if u.imag == v.imag:
                if u.imag == 0:
                    stops.update(t for t in (u.real, v.real) if 0 < t < 1)
            elif u.imag * v.imag <= 0:
                t = u.real - u.imag * (v.real - u.real) / (v.imag - u.imag)
                if 0 < t < 1:
                    stops.add(t)

    length, cut = 0, False
    ordered = sorted(stops)
    for lo, hi in zip(ordered, ordered[1:]):
        mid = point((lo + hi) / 2)
        probe = k.VECTOR2I(round(mid.real), round(mid.imag))
        if not poly.Contains(probe) or poly.PointOnEdge(probe):
            continue
        length += (hi - lo) * track.GetLength()
        cut |= ((lo > 0 or poly.PointOnEdge(track.GetStart())) and
                (hi < 1 or poly.PointOnEdge(track.GetEnd())))
    return length / 1000, cut


def contacts(board, zone, layer, poly):
    hits, near = [], 0
    for track in board.GetTracks():
        if not track.IsOnLayer(layer) or track.GetNetname() == zone.GetNetname():
            continue
        shape = track.GetEffectiveShape(layer)
        if poly.Collide(shape):
            hits.append(track)
        elif poly.Collide(shape, zone.GetLocalClearance()):
            near += 1
    return hits, near


def compare(board, report, name):
    # All named copper zones in this fixed corpus (apart from teardrops) are power or ground.
    layers = {(i, k.LayerName(layer)): (z, layer)
              for i, z in enumerate(board.Zones())
              if z.GetNetname() and not z.GetIsRuleArea() and not z.IsTeardropArea()
              for layer in z.GetLayerSet().CuStack()}
    for row in report["pours"]:
        key = row["zone_index"], row["layer"]
        z, layer = layers.pop(key)
        # KiCad stores holes as rings joined by doubled edges. Restore
        # the separate rings before the collision and interval checks.
        poly = z.GetFilledPolysList(layer)
        if poly.OutlineCount():
            poly.Unfracture()
        else:
            poly = z.Outline()
        hits, near = contacts(board, z, layer, poly)
        sides = list(edges(poly))
        clips = [inside_length(t, poly, sides) for t in hits]
        length = sum(n for n, _ in clips)
        cut = any(c for _, c in clips)
        require(z.GetNetname() == row["net"] and len(hits) == row["intrusions"] and
                cut == row["cut"] and sorted({t.GetNetname() for t in hits}) == row["offending_nets"],
                (name, key, len(hits), cut))
        delta = length - row["length_inside_um"]
        print(name, *key, len(hits), near, cut, round(delta, 6))
        # KiCad rounds arc centres to integer nanometres. Only StickHub has arc hits.
        tolerance = 0.1 if any(isinstance(t, k.PCB_ARC) for t in hits) else 1e-6
        require(abs(delta) < tolerance, (name, key, delta))
    require(not layers, (name, list(layers)))


def width_um(fill, x):
    # Intersect the filled rings with a vertical line. Pair crossings by parity.
    # The half-open interval counts a shared vertex once.
    cuts = sorted(a.imag + (x - a.real) * (b.imag - a.imag) / (b.real - a.real)
                  for a, b in edges(fill) if min(a.real, b.real) <= x < max(a.real, b.real))
    require(len(cuts) % 2 == 0, ("Open fill", x))
    return sum(hi - lo for lo, hi in zip(cuts[::2], cuts[1::2])) / 1000


def refill(path, index, x, remove, save=None):
    board = k.LoadBoard(str(path))
    zone = board.Zones()[index]
    layer = zone.GetLayer()
    hits, near = contacts(board, zone, layer, zone.Outline())
    if remove:
        for track in hits:
            board.Delete(track)
    for z in board.Zones():
        z.UnFill()
    board.BuildConnectivity()
    require(k.ZONE_FILLER(board).Fill(board.Zones()), ("Cannot fill", path))
    fill = zone.GetFilledPolysList(layer)
    pieces = fill.OutlineCount()
    islands = sum(zone.IsIsland(layer, i) for i in range(pieces))
    width = width_um(fill, x)
    if save:
        require(k.SaveBoard(str(save), board), ("Cannot save", save))
    return len(hits), near, pieces, islands, round(width, 6)


def sections(driver, path, index, x, pins):
    fixture = path.stem == "cutout"
    clean = path.with_name("clean-" + path.name) if fixture else None
    saved = path.with_name("filled-" + path.name) if fixture else None
    base = refill(path, index, x, True, clean)
    loaded = refill(path, index, x, False, saved)
    report = audit(driver, [path], pins)[0]
    row, = [r for r in report["pours"] if r["zone_index"] == index]
    section, = row["cross_sections"]
    require(section["error"] is None, section)
    areas = section["without_foreign_mm2"], section["with_foreign_mm2"]
    print(path.stem, base, loaded, areas)
    if path.stem == "ecc83-pp":
        require(base[4] > loaded[4] > 0 and areas[0] == areas[1] > 0, path.name)
    if path.stem == "StickHub":
        require(base[4] == loaded[4] > 0 and areas[0] == areas[1] > 0, path.name)
    if fixture:
        require(base[:4] == (2, 1, 1, 0) and loaded[:4] == (2, 1, 3, 1), (base, loaded))
        require(base[4] > 0 and loaded[4] == 0 and areas[0] > 0 and areas[1] == 0, areas)
        require(row["cut"] and row["intrusions"] == 2 and row["length_inside_um"] == 8000, row)
        compare(k.LoadBoard(str(path)), report, path.stem)
        filled = audit(driver, [saved])[0]
        require(filled["intrusions"] == 0, filled)
        board = k.LoadBoard(str(saved))
        zone = board.Zones()[0]
        require(zone.Outline().HoleCount(0) == 1, "Lost the cutout")
        count = zone.GetFilledPolysList(k.F_Cu).OutlineCount()
        require(count == 3 and sum(zone.IsIsland(k.F_Cu, i) for i in range(count)) == 1,
                "Lost the island")
        compare(board, filled, saved.stem)
        control = audit(driver, [clean])[0]
        require(control["segments"] == 2 and control["intrusions"] == 0, control)
        compare(k.LoadBoard(str(clean)), control, clean.stem)


def main(driver, demos, krt):
    require(k.GetBuildVersion().split("-", 1)[0] == "10.0.9", k.GetBuildVersion())
    records = json.loads((HERE / "counts.json").read_text(encoding="utf-8"))
    require(len(records) == 29, "Expected 29 saved boards")
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        paths = []
        for record in records:
            name = Path(record["file"]).name
            path = root / name
            origin = demos if record["suite"] == "demos" else krt
            shutil.copyfile(origin / record["file"], path)
            require(blob(path) == record["git_blob"], name)
            paths.append(path)
        # KiCad can cache project rules at first load. Copy both projects first.
        for name, expected in (("ecc83-pp", "31b3f6be9bdea4b1a169b986869ec0e1b2df198d"),
                               ("StickHub", "492338c502f5fa5e79c84f7873a0795b4c74bd3d")):
            project = root / (name + ".kicad_pro")
            shutil.copyfile(demos / ("ecc83" if name == "ecc83-pp" else "stickhub") / project.name, project)
            require(blob(project) == expected, project.name)
        print("Board zone layer hits clearance_only cut length_delta_um")
        for path, record, report in zip(paths, records, audit(driver, paths)):
            expected = {key: value for key, value in record.items()
                        if key not in ("file", "suite", "git_blob")}
            require(report == expected, path.name)
            compare(k.LoadBoard(str(path)), report, path.stem)

        print("Board without/with (hits near pieces islands width_um) DC_mm2")
        sections(driver, root / "ecc83-pp.kicad_pcb", 0, 135000000, ("GND", "C1-2", "P3-2"))
        sections(driver, root / "StickHub.kicad_pcb", 4, 148300000, ("+1V8", "C13-1", "C4-1"))
        shutil.copyfile(HERE / "cutout.kicad_pcb", root / "cutout.kicad_pcb")
        sections(driver, root / "cutout.kicad_pcb", 0, 3000000, ("GND", "J1-1", "J2-1"))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit("Usage: replay.py COUNTS_EXE KICAD_DEMOS KRT")
    main(*(Path(arg).resolve() for arg in sys.argv[1:]))
