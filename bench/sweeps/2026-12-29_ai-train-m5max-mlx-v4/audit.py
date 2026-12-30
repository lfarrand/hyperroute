# SPDX-License-Identifier: AGPL-3.0-or-later
"""Account for both manifests, check the original owner split and verify training logs."""
from collections import Counter
import json
import math

from stage import AUDITS, CANDIDATES, M, PRIOR, R, ROOT, check, manifest, pin, read, sha
from screen import exclusions
from evidence import SPLIT, consent, digest, encode
from data import circuit_id, previous, split
from train import rejection


def repo(url):
    return "/".join(url.casefold().split("/")[3:5])


def owner(url):
    return repo(url).split("/")[0]


def sources():
    inventory = consent()
    prior = read(PRIOR/"owner.json")["split"]
    old_inventory = read(PRIOR/"inventory.json")
    old = read(R/"v2/inventory.json")
    retired = {owner(old_inventory[k]["url"]) for k in prior["sealed"]}
    retired.update(owner(old[k]["url"]) for k in ("motor", "feather", "olimex", "tinytapeout", "hackrf"))
    training = {owner(old_inventory[k]["url"]) for k in prior["train"]}
    prior_owners = {owner(v["url"]) for v in old_inventory.values()}
    used = {owner(v["url"]): k for k, v in inventory.items()}
    check(len(used) == len(inventory) == len(set(sum(SPLIT.values(), []))) == 40, "Owner collision")
    check(retired.isdisjoint(used) and set(used[o] for o in training) <= set(SPLIT["train"]), "Retired owner")
    check(prior_owners.isdisjoint(owner(inventory[k]["url"]) for k in SPLIT["sealed"]), "Old seal")
    blocked = exclusions()
    for field in ("pcb", "geometry"):
        values = [read(M/"facts"/(k+".json"))[field] for k in inventory]
        check(len(set(values)) == len(values) and blocked.isdisjoint(values), "Duplicate or reserved "+field)
    shortlist = manifest()
    selected = {repo(v["url"]) for v in shortlist.values()}
    check(len(selected) == len(CANDIDATES), "Duplicate repository")
    reasons, pins, candidates = {}, {}, set()
    for group, rev in AUDITS.items():
        path = "docs/research/ai-training-sources-round2-"+group+"-2026-12-29/new_sources_manifest.json"
        raw = pin(path, rev)
        check(raw == (ROOT/path).read_bytes(), "Manifest drift")
        pins[group] = sha(raw)
        for item in json.loads(raw):
            key, url = item["id"], item["url"]
            reason = None
            if item["tier"] != "A" or item["redistributable_weights"] is not True:
                reason = "held or not Tier A"
            elif not any(t in item["format"].lower() for t in ("pcb", "kicad")):
                reason = "outside KiCad PCB scope"
            else:
                candidates.add(owner(url))
                if key in inventory:
                    reason = next(k for k, ids in SPLIT.items() if key in ids)
                elif owner(url) in retired:
                    reason = "retired owner"
                elif key in ("ten-gbe", "polarfire", "sdi-csi", "lpddr4", "r2-moteus", "r2-haasoscope-pro",
                             "r2-antmicro-rdimm-ddr4", "r2-antmicro-polarfire-som", "r2-antmicro-sdi-mipi",
                             "r2-antmicro-lpddr4"):
                    reason = "reserved board family"
                elif key in ("r2-linear-psu", "r2-antmicro-osm-l-som"):
                    reason = "conflicting scope reviews"
                elif key == "r2-quad-power-profiler":
                    reason = "unsupported KiCad version"
                elif key == "r2-kicad-tools":
                    reason = "grant limited to code and authored tests"
                elif repo(url) in selected:
                    reason = "same repository"
                elif owner(url) in used:
                    reason = "same owner"
            check(reason and key not in reasons, "Unhandled row "+key)
            reasons[key] = reason
    check(len(reasons) == 190 and len(candidates) == 51, "Unexpected audits")
    synthetic = [r for r in split("train") if r["task"] == "synthetic"]
    ids = {circuit_id(r) for r in synthetic}
    prior_ids = previous()
    check(len(ids) == len(synthetic) == len({r["source"] for r in synthetic}) == 127 and
          ids.isdisjoint(prior_ids), "Synthetic overlap")
    return dict(manifests=pins, rows=len(reasons), pcb_or_kicad_owners=len(candidates),
                synthetic_unique=len(ids), prior_synthetic_unique=len(prior_ids),
                prior_synthetic_sha256=sha(encode(sorted(prior_ids))), synthetic_overlap=0,
                counts=dict(Counter(reasons.values())), disposition=reasons,
                reserved_set_sha256=sha(encode(sorted(blocked))),
                heldout_manifests={k: digest(ROOT/"bench/corpus"/k/"manifest.json")
                                   for k in ("heldout", "heldout2")})


def logs(metrics):
    rows = split("train")
    refs = read(M/"runs"/metrics["tag"]/"references.json")
    check(sha(encode(refs)) == metrics["reference_sha256"], "Changed reference")
    check(len(refs) == (len(rows)+6)//7, "Reference count")
    for i, (good, bad, a, b) in enumerate(refs):
        group = rows[i*7:(i+1)*7]
        check(len(good) == len(bad) == len(a) == len(b) == len(group), "Pair sizes")
        for row, chosen, rejected in zip(group, good, bad, strict=True):
            check(chosen != rejected and rejected == rejection(row)[0], "Rejected choice")
            check(["A", "B", "C", "D", "UNKNOWN"][chosen] == row["target"], "Chosen choice")
        check(all(math.isfinite(x) and x <= 0 for x in a+b), "Log probability")
    for stage in ("sft", "dpo"):
        steps = [s for s in metrics["steps"] if s["stage"] == stage]
        check([s["step"] for s in steps] == list(range(1, len(refs)+1)), "Step gap")
        check(all(math.isfinite(s["loss"]) and math.isfinite(s["norm"]) and s["peak_bytes"] > 0
                  for s in steps), "Invalid training log")
        if stage == "dpo":
            check(abs(steps[0]["loss"]-math.log(2)) < 1e-5, "Initial DPO loss")


if __name__ == "__main__":
    print(sources()["counts"])
    for p in (M/"runs").glob("*/metrics.json"):
        logs(read(p))
        print("Checked", p.parent.name)
