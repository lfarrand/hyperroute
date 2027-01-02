#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Choose between a control board and a bypass trial board after a KiCad zone refill (plan item 205).

The router measures pour outlines when it tries `reserve_before_routing`. A filled zone can have
gaps that its outline does not show. This tool refills a copy of each board with KiCad, checks the
two copies, and measures each decoupling loop again with `hyperroute --audit-board`.

    python tools/bypass_refill.py --control control.kicad_pcb --trial trial.kicad_pcb \\
        --plan plan.json --router build/hyperroute --output chosen.kicad_pcb --report chosen.json

The output is the trial only if it recovers a marked loop, keeps each compliant loop, and adds no
violation and no open connection. Otherwise it is the control. The tool copies the file byte for
byte, so refill the zones in KiCad before you use the board.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import kicad_noswig  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402


def refill(board, workdir):
    """Refill the zones of a copy. Return the copy and its DRC result."""
    copy = os.path.join(workdir, os.path.basename(board))
    shutil.copyfile(board, copy)
    rt.copy_project_rules(board, copy)
    report = os.path.join(workdir, "drc.json")
    proc = rt.run_hidden(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", "--severity-warning",
                          "--all-track-errors", "--refill-zones", "--save-board", "--output", report, copy],
                         check=False, capture_output=True, text=True)
    if proc.returncode != 0 or not os.path.exists(report):
        raise SystemExit(f"kicad-cli drc failed ({proc.returncode}): {(proc.stderr or '').strip()[-500:]}")
    with open(report, encoding="utf-8") as f:
        data = json.load(f)
    unconnected = data.get("unconnected_items", [])
    return copy, {"physical_report": data,
                  "signatures": [rt.violation_signature(v) for v in data.get("violations", [])],
                  "open": rt.open_nets(unconnected),
                  "open_cut": len(unconnected) >= kicad_noswig.DRC_UNCONNECTED_CAP}


def measure(board, plan, router, workdir):
    """Measure the decoupling loops of the plan on a refilled board."""
    audit = os.path.join(workdir, "audit.json")
    # The audit returns a nonzero code for each board with findings. The JSON file shows that it ran.
    proc = rt.run_hidden([router, "--pcb-in", board, "--audit-board", "--plan", plan, "--audit-json", audit],
                         check=False, capture_output=True, text=True)
    if not os.path.exists(audit):
        raise SystemExit(f"The loop audit failed ({proc.returncode}): {(proc.stderr or '').strip()[-500:]}")
    with open(audit, encoding="utf-8") as f:
        data = json.load(f)
    if "sense_tap_audit" not in data:
        raise SystemExit("The loop audit gave no decoupling loop. Use a router with plan item 205.")
    return data["sense_tap_audit"]["decoupling_loops"]


def choose(control, trial, marked):
    """Return (True, "") to use the trial, or (False, cause) to keep the control."""
    missed = [i for i in marked if not control["loops"][i]["passed"]]
    if not missed:
        return False, "The control meets the limit of each marked loop"
    added, audit = rt.drc_comparison({"drc": trial, "unrouted_baseline": control})
    if added is None:
        return False, "KiCad DRC evidence was incomplete or reached a reporting limit: " + " ".join(audit["reasons"])
    if added:
        return False, f"The trial adds {len(added)} violation(s) after the refill"
    if control["open_cut"] or trial["open_cut"]:
        return False, "KiCad cut the list of open connections"
    for net, count in sorted(trial["open"].items()):
        if count > control["open"].get(net, 0):
            return False, f"The trial opens a connection on net {net} after the refill"
    for was, now in zip(control["loops"], trial["loops"], strict=True):
        if was["passed"] and not now["passed"]:
            return False, f"The trial breaks loop {now['name'] or now['ic_supply_pin']}: {now['reason']}"
    if not any(trial["loops"][i]["passed"] for i in missed):
        return False, "No marked loop meets its limit after the refill: " + trial["loops"][missed[0]]["reason"]
    return True, ""


def check(board, plan, router):
    with tempfile.TemporaryDirectory(prefix="hr-bypass-") as work:
        copy, result = refill(board, work)
        result["loops"] = measure(copy, plan, router, work)
    return result


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    for name in ("control", "trial", "plan", "router", "output"):
        ap.add_argument("--" + name, required=True)
    ap.add_argument("--report", help="write the checks and the decision as JSON")
    args = ap.parse_args(argv)
    inputs = (args.control, args.trial, args.plan)
    for out in filter(None, (args.output, args.report)):
        if any(rt.same_file(out, path) for path in inputs):
            ap.error(f"{out} is an input file")
    if args.report and rt.same_file(args.output, args.report):
        ap.error("--output and --report name the same file")
    with open(args.plan, encoding="utf-8") as f:
        loops = json.load(f).get("decoupling_loops", [])
    marked = [i for i, loop in enumerate(loops) if loop.get("reserve_before_routing")]
    if not marked:
        ap.error("the plan has no loop with reserve_before_routing")

    control = check(args.control, args.plan, args.router)
    trial = check(args.trial, args.plan, args.router)
    use_trial, reason = choose(control, trial, marked)
    shutil.copyfile(args.trial if use_trial else args.control, args.output)
    kept = "trial" if use_trial else "control"
    if args.report:
        with open(args.report, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"kept": kept, "reason": reason, "control": control, "trial": trial}, f, indent=2, sort_keys=True)
            f.write("\n")
    print(f"kept {kept}" + (f". {reason}" if reason else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
