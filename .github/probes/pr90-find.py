"""Find a deterministic synthetic fixture for the profile-endgame rejected-seed pair."""
import itertools
import json
from pathlib import Path
import subprocess

out = Path("probe-evidence")
out.mkdir()
for length, x, y, iterations, reverse in itertools.product(
        (6000, 4000, 8000), (7000, 3000), (5000, 9000), (1, 3), (0, 1)):
    geometry = [str(value) for value in (length, x, y, reverse)]
    board = out / "probe.dsn"
    board.write_bytes(subprocess.check_output(["./fixture", *geometry]))
    report = out / "probe.json"
    report.unlink(missing_ok=True)
    options = ["--input", str(board), "--output", str(out / "probe.ses"), "--report", str(report),
               "--edge-clearance-um", "300", "--grid-um", "50", "--max-iterations", str(iterations),
               "--repair-rounds", "0", "--threads", "1", "--profile-endgame"]
    result = subprocess.run(["build/hyperroute", *options], capture_output=True, timeout=30)
    if result.returncode not in (0, 2):
        raise RuntimeError(result.stderr.decode())
    data = json.loads(report.read_text())
    for phase in data["phases"]:
        for attempt in phase.get("endgame_attempts", []):
            if attempt["seeded"] is not None and attempt["whole"] is not None:
                assert type(attempt["seed_to_fallback_ns"]) is int
                assert attempt["seed_to_fallback_ns"] >= attempt["seeded"]["route_ns"]
                (out / "fixture.json").write_text(json.dumps(dict(geometry=geometry, options=options, pair=attempt), indent=2))
                print("Observed rejected seed and fallback", geometry, options, attempt, flush=True)
                raise SystemExit(0)
raise SystemExit("No rejected seed/fallback in these synthetic configurations")
