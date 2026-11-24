"""Validate the repair ledger and highlight transactions that changed the six nets."""
import csv
import json
from pathlib import Path
import sys

root = Path(sys.argv[1])
old = json.loads((root / "summary.json").read_text(encoding="utf-8"))
targets = set(old["phase_history"])
ledger = {}
for arm in ("main", "candidate"):
    transactions, details, cleanup = [], [], []
    with (root / arm / "trace.tsv").open(encoding="utf-8") as trace:
        for kind, *v in csv.reader(trace, delimiter="\t", quoting=csv.QUOTE_NONE):
            if kind == "transaction":
                round_no, net, kept, before, proposed, after, spent, limit = v
                transactions.append(dict(round=int(round_no), net=net, kept=bool(int(kept)),
                    before=int(before), proposed=int(proposed), after=int(after),
                    work=int(spent), limit=int(limit), touched={}, details=details))
                details = []
            elif kind == "touched":
                transactions[-1]["touched"][v[0]] = list(map(int, v[1:]))
            elif kind == "detail":
                step, net, mode, target, routed, reason, spent = v
                entry = dict(step=step, net=net, mode=int(mode), target=int(target),
                             routed=int(routed), reason=reason, work=int(spent))
                (cleanup if step == "cleanup-pass" else details).append(entry)
    if not transactions or details:
        raise RuntimeError(f"{arm}: missing or unassigned repair entries")
    for i, t in enumerate(transactions):
        if i and t["before"] != transactions[i - 1]["after"]:
            raise RuntimeError(f"{arm}: board total discontinuity at transaction {i}")
        for col, count in ((1, t["proposed"]), (2, t["after"])):
            if t["before"] + sum(row[col] - row[0] for row in t["touched"].values()) != count:
                raise RuntimeError(f"{arm}: incomplete touched-net accounting at transaction {i}")
        if (t["kept"] and (t["after"] <= t["before"] or t["after"] != t["proposed"])
                or not t["kept"] and t["after"] != t["before"]):
            raise RuntimeError(f"{arm}: invalid commit or rollback at transaction {i}")
    ledger[arm] = dict(transactions=transactions, cleanup=cleanup)

(root / "transactions.json").write_text(json.dumps(ledger, indent=2) + "\n", encoding="utf-8")
lines = ["", "### Repair transactions affecting the six tracked nets", "",
         "| Arm | Transaction | Target | Board before → after | All changed nets |",
         "| --- | ---: | --- | ---: | --- |"]
for arm, data in ledger.items():
    for i, t in enumerate(data["transactions"], 1):
        changes = {net: (row[0], row[2]) for net, row in t["touched"].items() if row[0] != row[2]}
        if targets.intersection(changes):
            rendered = ", ".join(f"{net} {a} → {b}" for net, (a, b) in changes.items())
            lines.append(f"| {arm} | {i} | {t['net']} | {t['before']} → {t['after']} | {rendered} |")
def signature(t):
    return (t["net"], t["round"], t["kept"],
            {n: c[2] - c[0] for n, c in t["touched"].items() if c[0] != c[2]})


arms = [ledger[arm]["transactions"] for arm in ("main", "candidate")]
first = next((i for i, (a, b) in enumerate(zip(*arms)) if signature(a) != signature(b)),
             min(map(len, arms)))
if first < max(map(len, arms)):
    lines.extend(["", f"First differing repair outcome is transaction {first + 1}.", ""])
    for arm, data in ledger.items():
        tx = data["transactions"]
        if first < len(tx):
            lines.append(f"- {arm}: {signature(tx[first])}")

with (root / "summary.md").open("a", encoding="utf-8") as out:
    out.write("\n".join(lines) + "\n")
