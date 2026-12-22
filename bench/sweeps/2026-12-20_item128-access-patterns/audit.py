# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Audit the Item 128 Kill gate from the committed Item 127 pad-access ledger."""

from __future__ import annotations

import argparse
import csv
import json
import math
from collections import Counter
from pathlib import Path
import sys

KILL_THRESHOLD = 20
ITEM127_DIR = Path("bench/sweeps/2026-12-19_item127-pad-access")
PC_RECORD = Path("bench/history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json")
KRT_RECORD = Path("bench/history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json")
ACCESS_CLASSES = ("grid-only", "walled", "neck-down", "other")


def load_csv(path: Path) -> list[dict[str, str]]:
    """Read a UTF-8 CSV file into a list of row dictionaries."""
    with path.open(encoding="utf-8", newline="") as handle:
        return list(csv.DictReader(handle))


def load_suite_map(root: Path) -> dict[str, str]:
    """Map each of the 29 benchmark boards to its suite from pc/0034 and krt-boards/0027."""
    pc_data = json.loads((root / PC_RECORD).read_text(encoding="utf-8"))
    krt_data = json.loads((root / KRT_RECORD).read_text(encoding="utf-8"))
    demos = {entry["board"] for entry in pc_data["routers"]["hyperroute"]}
    krt = {entry["board"] for entry in krt_data["routers"]["hyperroute"]}
    if demos & krt:
        raise ValueError(f"Duplicate board across suites: {sorted(demos & krt)}")
    suite_map = {board: "demos" for board in demos}
    suite_map.update({board: "krt" for board in krt})
    return suite_map


def evaluate_kill_gate(
    grid_only_count: int,
    mutual_blocking_detected: bool = False,
    threshold: int = KILL_THRESHOLD,
) -> dict[str, object]:
    """Return the Item 128 Kill-gate verdict for a measured pad-access count."""
    if grid_only_count >= threshold:
        return {
            "decision": "proceed",
            "grid_only": grid_only_count,
            "threshold": threshold,
            "mutual_blocking_detected": mutual_blocking_detected,
            "reason": "grid-only open connections meet or exceed the 20-connection threshold",
        }
    if mutual_blocking_detected:
        return {
            "decision": "proceed",
            "grid_only": grid_only_count,
            "threshold": threshold,
            "mutual_blocking_detected": True,
            "reason": "neighbour-stub mutual blocking detected on dense pad arrays",
        }
    return {
        "decision": "close_at_kill_gate",
        "grid_only": grid_only_count,
        "threshold": threshold,
        "mutual_blocking_detected": False,
        "reason": "grid-only open connections are below the 20-connection Kill-gate threshold",
    }


def _count_rows(rows: list[dict[str, str]]) -> dict[str, int]:
    access = Counter(row["access"] for row in rows)
    evidence = Counter(row["evidence"] for row in rows)
    no_term = [row for row in rows if row["reason"] == "no terminal"]
    no_term_access = Counter(row["access"] for row in no_term)
    return {
        "open": len(rows),
        "grid-only": access["grid-only"],
        "walled": access["walled"],
        "neck-down": access["neck-down"],
        "other": access["other"],
        "no_terminal": len(no_term),
        "no_terminal_grid_only": no_term_access["grid-only"],
        "no_terminal_walled": no_term_access["walled"],
        "full_width": evidence["full-width"],
        "static_wall": evidence["static wall"],
        "bare_only": evidence["bare only"],
        "rim": evidence["rim"],
    }


def build_audit(root: Path, threshold: int = KILL_THRESHOLD) -> dict[str, object]:
    """Compute the complete Item 128 Kill-gate audit from Item 127's committed files."""
    audit_dir = root / ITEM127_DIR
    ledger = load_csv(audit_dir / "ledger.csv")
    boards_csv = load_csv(audit_dir / "boards.csv")
    kinds_csv = load_csv(audit_dir / "kinds.csv")
    suite_map = load_suite_map(root)

    rows_by_board: dict[str, list[dict[str, str]]] = {b["board"]: [] for b in boards_csv}
    for row in ledger:
        rows_by_board[row["board"]].append(row)

    board_entries: list[dict[str, object]] = []
    for entry in boards_csv:
        board = entry["board"]
        subset = rows_by_board[board]
        counts = _count_rows(subset)
        if counts["open"] != int(entry["open"]):
            raise ValueError(f"Open count mismatch for {board}")
        for cls in ACCESS_CLASSES:
            if counts[cls] != int(entry[cls]):
                raise ValueError(f"Access count mismatch for {board} ({cls})")
        board_entries.append({
            "suite": suite_map[board],
            "board": board,
            "open": counts["open"],
            "grid-only": counts["grid-only"],
            "walled": counts["walled"],
            "neck-down": counts["neck-down"],
            "other": counts["other"],
            "no_terminal": counts["no_terminal"],
            "full_width": counts["full_width"],
            "bare_only": int(entry["bare_only"]),
            "same_bus": int(entry["same_bus"]),
        })

    suites: dict[str, dict[str, int]] = {}
    for suite in ("demos", "krt"):
        suite_boards = [b for b in board_entries if b["suite"] == suite]
        suite_rows = [row for row in ledger if suite_map[row["board"]] == suite]
        counts = _count_rows(suite_rows)
        suites[suite] = {
            "boards": len(suite_boards),
            "complete_boards": sum(1 for b in suite_boards if b["open"] == 0),
            **counts,
        }

    kinds: list[dict[str, object]] = []
    for entry in kinds_csv:
        kind = entry["kind"]
        subset = [row for row in ledger if row["kind"] == kind]
        counts = _count_rows(subset)
        if counts["open"] != int(entry["open"]):
            raise ValueError(f"Kind count mismatch for {kind}")
        kinds.append({
            "kind": kind,
            "open": counts["open"],
            "grid-only": counts["grid-only"],
            "walled": counts["walled"],
            "neck-down": counts["neck-down"],
            "other": counts["other"],
            "bare_only": int(entry["bare_only"]),
            "same_bus": int(entry["same_bus"]),
        })

    grid_only_rows: list[dict[str, object]] = []
    for row in ledger:
        if row["access"] != "grid-only":
            continue
        component = row["pad"].split("-", 1)[0]
        x0 = float(row["x0_um"])
        y0 = float(row["y0_um"])
        x1 = float(row["x1_um"])
        y1 = float(row["y1_um"])
        neighbours = [
            {
                "edge": int(other["edge"]),
                "pad": other["pad"],
                "net": other["net"],
                "access": other["access"],
                "evidence": other["evidence"],
                "reason": other["reason"],
                "layer": other["layer"],
            }
            for other in rows_by_board[row["board"]]
            if other["pad"] != row["pad"] and other["pad"].split("-", 1)[0] == component
        ]
        grid_only_rows.append({
            "board": row["board"],
            "suite": suite_map[row["board"]],
            "edge": int(row["edge"]),
            "net": row["net"],
            "component": component,
            "pad": row["pad"],
            "kind": row["kind"],
            "cause": row["cause"],
            "reason": row["reason"],
            "endpoints": row["endpoints"],
            "evidence": row["evidence"],
            "layer": row["layer"],
            "width_um": float(row["width_um"]),
            "narrow_um": float(row["narrow_um"]),
            "stub_um": float(row["stub_um"]),
            "x0_um": x0,
            "y0_um": y0,
            "x1_um": x1,
            "y1_um": y1,
            "stub_length_um": round(math.hypot(x1 - x0, y1 - y0), 3),
            "same_component_open_pads": neighbours,
        })

    totals = {
        "boards": len(board_entries),
        "complete_boards": sum(1 for b in board_entries if b["open"] == 0),
        **_count_rows(ledger),
    }

    return {
        "item": 128,
        "date": "2026-12-20",
        "sources": {
            "item127_dir": ITEM127_DIR.as_posix(),
            "pc_record": PC_RECORD.as_posix(),
            "krt_record": KRT_RECORD.as_posix(),
        },
        "kill_gate": evaluate_kill_gate(totals["grid-only"], False, threshold),
        "totals": totals,
        "suites": suites,
        "kinds": kinds,
        "grid_only_rows": grid_only_rows,
        "boards": board_entries,
        "large_board_reopen": {
            "target_geometry": (
                "Dense fine-pitch (<= 0.5 mm pitch) BGA, mezzanine, and off-grid "
                "connector arrays on larger boards such as Item 132's public "
                "large-board corpus where adjacent pin stubs compete for sub-grid exits."
            ),
            "reopen_conditions": [
                "At least 20 grid-only open connections in the continuous-geometry pad-access audit on the large-board corpus.",
                "Measurable neighbour-stub mutual blocking between adjacent off-grid exits on the same component.",
            ],
        },
    }


def main(argv: list[str] | None = None) -> int:
    """Run the Item 128 Kill-gate audit from the command line."""
    default_root = Path(__file__).resolve().parents[3]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=default_root, help="Repository root path.")
    parser.add_argument("--write", type=Path, help="Write the audit JSON to this path.")
    parser.add_argument("--check", type=Path, help="Compare the live audit against this JSON file.")
    args = parser.parse_args(argv)

    result = build_audit(args.root)
    payload = json.dumps(result, indent=2) + "\n"

    if args.write is not None:
        args.write.write_text(payload, encoding="utf-8", newline="\n")
        return 0
    if args.check is not None:
        expected = json.loads(args.check.read_text(encoding="utf-8"))
        if expected != result:
            print(f"Mismatch between live audit and {args.check}", file=sys.stderr)
            return 1
        return 0
    sys.stdout.write(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
