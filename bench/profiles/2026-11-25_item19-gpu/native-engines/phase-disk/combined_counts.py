# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the per-phase audit against the original whole-route via rejection counts."""
FIELDS = ("via_sites", "rejected_sites", "rejected_with_destination", "track_flag_reads", "via_flag_reads")


def via_totals(log):
    workers = [list(map(int, line.split()[3:])) for line in log.splitlines()
               if line.startswith("cached via audit ")]
    if not workers or any(len(row) != 4 or min(row) < 0 for row in workers):
        raise ValueError("missing or invalid original via audit")
    return tuple(map(sum, zip(*workers)))


def checked_counts(log, report, original_log):
    phases = []
    for line in log.splitlines():
        if not line.startswith("hr_combined "):
            continue
        phase, *values = line.removeprefix("hr_combined ").rsplit(" ", len(FIELDS))
        counts = dict(zip(FIELDS, map(int, values), strict=True))
        if min(counts.values()) < 0 or not counts["rejected_with_destination"] <= counts["rejected_sites"] <= counts["via_sites"]:
            raise ValueError("invalid combined phase counts")
        phases.append(dict(phase=phase, **counts))
    if [p["phase"] for p in phases] != [p["phase"] for p in report["phases"]]:
        raise ValueError("combined phase sequence differs from route")
    full = via_totals(log)
    if full != via_totals(original_log) or tuple(sum(p[f] for p in phases) for f in FIELDS[:3]) != (
            full[0], full[1] + full[2], full[3]):
        raise ValueError("combined counts differ from original cached-rejection audit")
    return phases


def target_totals(phases):
    result = {}
    for label in ("negotiation", "second chance"):
        rows = [p for p in phases if (p["phase"].startswith("negotiate ") if label == "negotiation"
                                       else p["phase"] == label)]
        result[label] = {field: sum(row[field] for row in rows) for field in FIELDS}
    return result
