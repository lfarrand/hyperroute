# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile a dominance audit with the independent per-phase via scan counts."""
FIELDS = ("sites", "failed", "all_seen", "both", "either", "cached_reject_overlap",
          "destination_layers", "empty", "complete_observations")


def check_video(log, report, independent, layers=4):
    if layers < 1:
        raise ValueError("expected a positive copper layer count")
    rows = []
    for line in log.splitlines():
        if line.startswith("hr_via_dominance "):
            phase, *values = line.removeprefix("hr_via_dominance ").rsplit(" ", len(FIELDS))
            rows.append(dict(phase=phase, **dict(zip(FIELDS, map(int, values), strict=True))))
    if not rows or [r["phase"] for r in rows] != [p["phase"] for p in report["phases"]]:
        raise ValueError("phase sequence differs from router report")
    for r, old in zip(rows, independent, strict=True):
        if (r["phase"] != old["phase"] or r["sites"] != old["via_sites"] or
                any(r[k] < 0 for k in FIELDS) or r["both"] > min(r["failed"], r["all_seen"]) or
                r["failed"] + r["all_seen"] - r["both"] != r["either"] or
                not r["either"] <= r["empty"] <= r["sites"] or r["complete_observations"] > r["sites"] or
                r["cached_reject_overlap"] > min(r["either"], old["rejected_sites"] - old["rejected_with_destination"]) or
                r["destination_layers"] != (layers - 1) * r["either"]):
            raise ValueError(f"counts differ in {r['phase']}")
    return rows
