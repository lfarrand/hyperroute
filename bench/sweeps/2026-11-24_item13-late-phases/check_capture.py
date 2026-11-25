"""Verify and summarize a step 23 capture. Run against the unpacked evidence folder."""
import argparse
import csv
import hashlib
import json
from math import fsum
from pathlib import Path
from statistics import median

TARGET = ("endgame", "repair", "cleanup")
LATE = (*TARGET, "second chance", "cleanup second chance")
MIB = 1024**2


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def session_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for line in source:
            if not line.lstrip().startswith((b"(session ", b"(base_design ")):
                digest.update(line)
    return digest.hexdigest()


def stats(out, field, values):
    out[field + "_min"] = min(values)
    out[field + "_median"] = median(values)
    out[field + "_max"] = max(values)


def summarize(directory, sessions=False):
    ab = directory / "ab"
    summary = read(ab / "summary.json")
    manifest = read(directory / "input-manifest.json")
    boards = list(manifest["boards"])
    if len(boards) != 29 or summary["rounds"] != 3 or summary["variants"] != ["t1", "t8"]:
        raise ValueError("expected three 1/8-thread rounds over the 29 input boards")
    expected = [(i + 1, name, v) for i in range(3)
                for name in (boards if i % 2 == 0 else reversed(boards))
                for v in (("t1", "t8") if i % 2 == 0 else ("t8", "t1"))]
    runs = summary["runs"]
    if expected != [(r["round"], r["board"], r["variant"]) for r in runs] or summary["failures"]:
        raise ValueError("missing, reordered or failed runs")
    out = []
    errors = list(summary["differences"])
    for name in boards:
        row = {"board": name, "suite": manifest["boards"][name]["suite"]}
        by_variant = {}
        identity = phase_identity = None
        for variant in ("t1", "t8"):
            role = []
            by_variant[variant] = role
            for run in (r for r in runs if r["board"] == name and r["variant"] == variant):
                path = ab / ("r%d_%s" % (run["round"], variant)) / (name + ".json")
                report = read(path)
                if run["returncode"] not in (0, 2) or run["stopped_early"] or "crew_profile" in report["work"]:
                    raise ValueError(f"failed, incomplete or traced run: {path}")
                fields = ("connections", "connections_routed", "expansions", "searches", "stopped_early")
                if any(run[k] != report[k] for k in fields) or run["router_seconds"] != report["seconds"]:
                    raise ValueError(f"report disagrees with harness: {path}")
                if sessions and session_hash(path.with_suffix(".ses")) != run["session_sha256"]:
                    raise ValueError(f"saved session disagrees with harness: {path}")
                sig = (run["session_sha256"], *(run[k] for k in fields))
                phases = report["phases"]
                work = [(p["phase"], p["expansions"], p["coarse_expansions"], p["searches"]) for p in phases]
                if identity is not None and identity != sig:
                    errors.append(f"{path.name} {variant} r{run['round']}: session or total logical work differs")
                if phase_identity is not None and phase_identity != work:
                    errors.append(f"{path.name} {variant} r{run['round']}: phase work differs")
                if identity is None:
                    identity, phase_identity = sig, work
                times = {p["phase"]: p["seconds"] for p in phases}
                scratch = {a["name"]: a for a in report["large_pages"]["arrays"]}
                # Reported node blocks count allocated search contexts, not simultaneously busy threads.
                if not report["large_pages"]["requested"] or not run["peak_process_commit_bytes"]:
                    raise ValueError(f"missing memory observation: {path}")
                observed = {
                    "target_s": fsum(times[k] for k in TARGET),
                    "five_late_s": fsum(times[k] for k in LATE),
                    "wall_s": run["wall_s"], "cpu_s": run["cpu_s"], "in_exe_s": report["seconds"],
                    "process_peak_commit_mib": run["peak_process_commit_bytes"] / MIB,
                    "workers_after_cap": report["workers"], "replicas_built": report["work"]["spec_replicas"],
                    "allocated_node_contexts": scratch.get("nodes", {}).get("blocks", 0),
                    "node_site_forbid_mib": sum(scratch.get(k, {}).get("bytes", 0) for k in ("nodes", "sites", "forbid")) / MIB,
                    "main_page_pool_mib": report["large_pages"]["bytes"] / MIB,
                    "main_large_page_mib": report["large_pages"]["large_bytes"] / MIB,
                    "max_busy_pool_threads_in_any_phase": max(sum(v > 0 for v in p["worker_busy_seconds"]) for p in phases),
                    "accepted_spec_units": sum(p["speculation"]["used"] for p in phases),
                    "wasted_spec_expansions": sum(p["speculation"]["wasted_expansions"] for p in phases),
                }
                observed.update({k.replace(" ", "_") + "_s": times[k] for k in LATE})
                role.append(observed)
            for metric in role[0]:
                stats(row, variant + "_" + metric, [r[metric] for r in role])
        row.update(session_sha256=identity[0], connections=identity[1], routed=identity[2],
                   expansions=identity[3], searches=identity[4])
        for metric in ("target_s", "five_late_s", "wall_s"):
            v1 = [r[metric] for r in by_variant["t1"]]
            v8 = [r[metric] for r in by_variant["t8"]]
            row[metric + "_ratio_of_medians"] = median(v1) / median(v8) if median(v8) else None
            ratios = [a / b for a, b in zip(v1, v8) if b]
            if len(ratios) == 3:
                stats(row, metric + "_paired_ratio", ratios)
            else:
                for k in ("min", "median", "max"):
                    row[metric + "_paired_ratio_" + k] = None
            row[metric + "_range_verdict"] = ("8 faster" if max(v8) < min(v1) else
                                             "8 slower" if max(v1) < min(v8) else "not resolved")
        out.append(row)
    return out, errors


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("directory", type=Path)
    ap.add_argument("--sessions", action="store_true", help="rehash all 174 SES files in the full PC archive")
    ap.add_argument("--csv", required=True, type=Path)
    args = ap.parse_args()
    rows, errors = summarize(args.directory, args.sessions)
    with args.csv.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    if errors:
        raise SystemExit("\n".join(errors))
    print("Verified 174 runs on 29 boards: sessions, counts and ordered phase work match.")


if __name__ == "__main__":
    main()
