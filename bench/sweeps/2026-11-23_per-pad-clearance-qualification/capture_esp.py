# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture the esp_prog physical control from the filed Windows board/report pair."""
from collections import Counter
import argparse
import json
from pathlib import Path
import sys

import pcbnew
from native_contacts import difference, sha, snapshot

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
from kicad_roundtrip import violation_signature


def capture(boards):
    inventory = json.loads((HERE / "inventory.json").read_text(encoding="utf-8"))
    baseline = next(row["baseline"] for row in inventory["boards"] if row["board"] == "esp_prog")
    stripped, routed, before, after, ses = [boards / ("esp_prog" + ext) for ext in
                                            (".kicad_pcb", ".routed.kicad_pcb", ".unrouted.drc.json",
                                             ".routed.drc.json", ".ses")]
    if pcbnew.Version() != inventory["kicad"] or sha(ses) != baseline["ses_sha256"]:
        raise ValueError("KiCad version or Windows SES differs from inventory")
    raw = [json.loads(p.read_text(encoding="utf-8"))["violations"] for p in (before, after)]
    counts = difference(*(Counter(map(violation_signature, values)) for values in raw))
    if (sum(counts["only_right"].values()), len(raw[0]), len(raw[1])) != (6, 1, 7):
        raise ValueError("esp_prog native reports differ from Windows control")
    native = snapshot(*raw, stripped, routed, "esp_prog")
    native.update(board_sha256=sha(routed), report_sha256=sha(after), stripped_to_routed_uuid=counts,
                  stripped_total=len(raw[0]), routed_total=len(raw[1]), new_count=6, gone_count=0)
    return dict(kicad=pcbnew.Version(), ses_sha256=sha(ses), stripped_sha256=sha(stripped),
                stripped_report_sha256=sha(before), controls={"windows": native})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("windows_boards", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(capture(args.windows_boards), indent=2) + "\n", encoding="utf-8")
