"""Target a retained connection inside the other net's wider clearance disk."""
import itertools
import json
from pathlib import Path
import subprocess

out = Path("probe-evidence")
out.mkdir(exist_ok=True)
checks = []
for geometry in itertools.product((0, 1, 2), (1000, 950, 975, 1025, 900, 850, 1050), (0, 1)):
    board = out / "probe.dsn"
    board.write_bytes(subprocess.check_output(["./fixture", *map(str, geometry)]))
    report = out / "probe.json"
    report.unlink(missing_ok=True)
    options = ["--input", str(board), "--output", str(out / "probe.ses"), "--report", str(report),
               "--edge-clearance-um", "300", "--grid-um", "50", "--max-iterations", "1",
               "--repair-rounds", "0", "--threads", "1", "--profile-endgame"]
    result = subprocess.run(["build/hyperroute", *options], capture_output=True, timeout=30)
    if result.returncode not in (0, 2):
        raise RuntimeError(result.stderr.decode())
    rows = [r for phase in json.loads(report.read_text())["phases"] for r in phase.get("endgame_attempts", [])]
    checks.append(dict(geometry=geometry, choices=[(r["net"], r["has_seed"], r["kept"], r["whole"] is not None) for r in rows]))
    (out / "cases.json").write_text(json.dumps(checks))
    for row in rows:
        if row["seeded"] is not None and row["whole"] is not None:
            assert row["seed_to_fallback_ns"] >= row["seeded"]["route_ns"]
            (out / "fixture.json").write_text(json.dumps(dict(geometry=geometry, options=options, pair=row), indent=2))
            print("Observed pair", geometry, row, flush=True)
            raise SystemExit(0)
print("No qualifying pair in", len(checks), "targeted configurations")
