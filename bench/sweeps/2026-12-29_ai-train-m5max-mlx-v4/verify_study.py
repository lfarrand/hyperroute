# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check training evidence and the archived accounting without reading sealed inputs."""
from collections import Counter
from pathlib import Path
import math

from audit import sources
from data import CHOICES, MISSING, circuit_id, fresh, previous, split
from evidence import SPLIT, check, read
from qualify import ARMS, live, sign, verify
from train import rejection


def training():
    sources()
    table = live(SPLIT["train"])
    counts = Counter()
    stream, seen = fresh(), previous()
    for r in split("train"):
        bad, kind = rejection(r)
        check(CHOICES[bad] != r["target"], "No preference")
        if r["task"] == "synthetic":
            check(next(stream) == r and circuit_id(r) not in seen, "Changed or repeated native result")
            seen.add(circuit_id(r))
        else:
            claim = verify(table, r, r["target"])
            check(bool(claim) == (r["task"] not in MISSING), "Chosen result")
            check(not verify(table, r, CHOICES[bad]), "Rejected claim passed")
        counts[kind] += 1
    print("Checked preferences", dict(counts))


def archive(report):
    check(not report["release_approved"] and not report["active"], "Unapproved activation")
    check(report["ledger"] == ["opened", report["gate"]["action"]], "Unexpected decisions")
    check(report["replay_counts"] == [8, 8] and report["verification"]["rolled_back_to_base"], "Replay")
    check(report["gate_plan"]["candidate"] ==
          report["frozen"]["winners"][1]["adapter"]["adapters.safetensors"], "Candidate")
    for metrics in report["training"].values():
        check(metrics["base"] == metrics["base_after"] == report["bases"][metrics["model"]]["sha256"],
              "Wrong parent")
        for stage in ("sft", "dpo"):
            steps = [s for s in metrics["steps"] if s["stage"] == stage]
            check([s["step"] for s in steps] == list(range(1, 129)), "Missing update")
            check(all(math.isfinite(s["loss"]) and math.isfinite(s["norm"]) for s in steps), "Diverged")
            if stage == "dpo":
                check(abs(steps[0]["loss"]-math.log(2)) < 1e-5, "Reference mismatch")
    for part in ("validation", "sealed"):
        for arm in ARMS:
            section = report["scores"][arm][part]
            t = section["total"]
            check(t["questions"] == report["dataset"]["splits"][part]["count"], "Row count")
            for group in ("families", "tasks"):
                check(all(sum(row[k] for row in section[group].values()) == v for k, v in t.items()),
                      "Wrong subtotal")
            check(t["missing"] == t["final_unknown_ok"] and t["unsupported"] == 0 and
                  t["correct"] == t["citation_ok"] and t["guarded_exact"] == t["correct"]+t["missing"]
                  and t["raw_exact"] == t["correct"]+t["raw_unknown_ok"], "Unsupported output")
            for label, comparison in section.items():
                if not label.startswith("vs_"):
                    continue
                base = report["scores"][label[3:]][part]["families"]
                for prefix, metric in (("", "correct"), ("raw_", "raw_exact")):
                    pairs = comparison[prefix+"paired"]
                    check(sign(pairs) == comparison[prefix+"sign"], "Wrong sign test")
                    for k, row in section["families"].items():
                        wlt = pairs[k]
                        check(sum(wlt.values()) == row["questions"] and
                              wlt["wins"]-wlt["losses"] == row[metric]-base[k][metric], "Wrong pairs")
    print("Checked study report")


if __name__ == "__main__":
    import sys
    if sys.argv[1:] == ["training"]:
        training()
    else:
        archive(read(Path(__file__).with_name("results.json")))
