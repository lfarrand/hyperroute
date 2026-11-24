# SPDX-License-Identifier: AGPL-3.0-or-later
"""Write the structured replay verdict and render the same findings in the CI summary."""
import argparse
import json
from pathlib import Path


def problem(stage, reason, *, arm=None, board=None, file=None):
    return dict(stage=stage, arm=arm, board=board, file=str(file) if file else None, reason=str(reason))


def publish(result, output):
    output.parent.mkdir(parents=True, exist_ok=True)
    result["status"] = ("incomplete_evidence" if result["evidence_errors"]
                        else "review_required" if result["review"] else "passed")
    tmp = output.with_suffix(".tmp")
    tmp.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    tmp.replace(output)
    lines = [f"Source run {result['source_run']}, scorer {result['scorer_commit']}, verdict {result['status']}"]
    for p in result["evidence_errors"]:
        context = " / ".join(str(p[k]) for k in ("stage", "arm", "board", "file") if p.get(k))
        lines.append(f"{context}: {p['reason']}")
    for side, arm in result["arms"].items():
        for name, board in arm["boards"].items():
            score = board["samples"]["original"]["score"]
            lines.append(f"{side}/{name}: KiCad {score['routed']}/{score['connections']}, "
                         f"router {board['router_routed']}/{board['router_total']}, expansions {board['expansions']}")
    lines.extend(result["review"])
    summary = "\n".join(lines) + "\n"
    output.with_name("summary.txt").write_text(summary, encoding="utf-8")
    print(summary, end="")
    return int(result["status"] != "passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--source-run", required=True)
    parser.add_argument("--scorer", required=True)
    parser.add_argument("--step", nargs=2, action="append", default=[], metavar=("STAGE", "OUTCOME"))
    parser.add_argument("--logs", type=Path)
    args = parser.parse_args()
    valid = False
    try:
        result = json.loads(args.output.read_text(encoding="utf-8"))
        valid = all(k in result for k in ("arms", "contrasts", "review", "evidence_errors", "status"))
    except (OSError, ValueError, TypeError):
        pass
    if not valid:
        result = dict(source_run=args.source_run, scorer_commit=args.scorer, arms={}, contrasts={}, review=[],
                      evidence_errors=[problem("adjudication", "no verdict was produced", file=args.output.name)])
    for stage, outcome in args.step:
        if stage == "adjudication" and valid and result["status"] in ("review_required", "incomplete_evidence"):
            continue  # The native adjudicator already recorded the reason for its nonzero exit.
        if outcome in ("failure", "cancelled"):
            log = args.logs / (stage + ".log") if args.logs else None
            reason = log.read_text(encoding="utf-8", errors="replace").strip()[-1600:] if log and log.exists() else ""
            result["evidence_errors"].append(problem(stage, reason or f"workflow step {outcome}",
                                                     file=log.name if log and log.exists() else None))
    return publish(result, args.output)


if __name__ == "__main__":
    raise SystemExit(main())
