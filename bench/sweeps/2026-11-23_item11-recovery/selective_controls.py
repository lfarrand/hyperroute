"""Check the preregistered selective-release intervention on the five hosted arms."""
import json
import sys
from pathlib import Path

from compare import BOARDS, load
from first_pass_controls import check
from tabulate import negotiate


def records(router, prefix):
    return [dict((k, int(v)) for k, v in (field.split("=") for field in note[len(prefix):].split()))
            for note in router["notes"] if note.startswith(prefix)]


def verify_grants(router):
    grants = records(router, "selective release ")
    seen = set()
    last_pass = 2
    phases = {p["phase"]: p for p in router["phases"]}
    if sum(p.get("expansions", 0) for p in phases.values()) != router["expansions"]:
        raise ValueError("reported total does not include every phase")
    for i, g in enumerate(grants, 1):
        step = g["pass"]
        work = g["fine"] + g["coarse"]
        if (step <= last_pass or g["net"] in seen or i > 16 or g["reserved"] != i * 65536
                or min(g["fine"], g["coarse"]) < 0 or work > 65536 or work != g["board_charge"]
                or g["corridors"] or g["guided_prev"] != step - 1 or g["guided_last"] != step
                or min(g["previous"], g["current"]) <= 0):
            raise ValueError(f"invalid grant {g}")
        phase = phases[f"negotiate {step}"]
        if work > phase["expansions"] or g["coarse"] > phase["coarse_expansions"]:
            raise ValueError(f"grant exceeds phase work: {g}")
        expected = (work < 65536 and not g["cancelled"] and not g["new_conflict"]
                    and g["routed_after"] >= g["routed_before"] and g["after"] < g["current"]
                    and g["total_after"] < g["total_before"])
        if g["kept"] != int(expected):
            raise ValueError(f"wrong commit or rollback: {g}")
        seen.add(g["net"])
        last_pass = step
    return grants


def rows(folder):
    return {r["board"]: r for r in json.loads((folder / "rows.json").read_text())}


def main(root, archive):
    check(root, archive, "selective")
    incumbent = root / "item11-reference-guided"
    candidate = root / "item11-candidate-guided"
    single = root / "item11-candidate-guided-1t"
    if load(candidate) != load(single) or (candidate / "inputs.sha256").read_bytes() != (single / "inputs.sha256").read_bytes():
        raise ValueError("thread sweep changed session, inputs, connectivity or expansions")
    ref, multi, one = rows(incumbent), rows(candidate), rows(single)
    for arm in ("reference-default", "reference-guided", "candidate-default"):
        if any(verify_grants(r["router"]) for r in rows(root / ("item11-" + arm)).values()):
            raise ValueError(f"unexpected release in {arm}")
    for board in sorted(BOARDS):
        old, new, serial = (a[board]["router"] for a in (ref, multi, one))
        if (new["workers"], serial["workers"]) != (2, 1) or new["searches"] != serial["searches"]:
            raise ValueError(f"{board}: thread count or search mismatch")
        a, b = negotiate(old)[:2], negotiate(new)[:2]
        if len(a) != len(b) or any(x.get(k) != y.get(k) for x, y in zip(a, b)
                                  for k in ("phase", "expansions", "searches", "coarse_expansions", "conflict_nets",
                                            "batches", "batched_nets", "solo_reroutes")):
            raise ValueError(f"{board}: early guided passes changed")
        grants = verify_grants(new)
        if grants != verify_grants(serial):
            raise ValueError(f"{board}: retry decisions or charges changed across threads")
        print(f"{board}: {len(grants)} grants, {sum(g['kept'] for g in grants)} kept, "
              f"{sum(g['board_charge'] for g in grants)} expansions charged")
    def profile(folder):
        return json.loads((folder / "interf-profile.json").read_text())[0]["router"]
    traced = profile(candidate)
    for a, b in zip(negotiate(profile(incumbent))[:2], negotiate(traced)[:2]):
        for field in ("net_columns", "nets", "conflict_columns", "conflicts"):
            if a[field] != b[field]:
                raise ValueError(f"interf_u: early {field} changed")
    grants = verify_grants(traced)
    if not grants or grants != verify_grants(multi["interf_u"]["router"]):
        raise ValueError("interf_u: release inactive or profile changed the retries")
    contenders = records(traced, "selective contender ")
    for g in grants:
        step = g["pass"]
        eligible = [c for c in contenders if c["pass"] == step]
        best = min(eligible, key=lambda c: (-c["rank"], c["net"]))
        if best["net"] != g["net"] or best["rank"] != min(g["previous"], g["current"]):
            raise ValueError(f"interf_u: incorrect deterministic selection in pass {step}")
    for step, p in enumerate(negotiate(traced), 1):
        guided_work = sum(row[p["net_columns"].index("expansions")] + row[p["net_columns"].index("solo_expansions")]
                          for row in p["nets"])
        released = sum(g["board_charge"] for g in grants if g["pass"] == step)
        if guided_work + released != p["expansions"]:
            raise ValueError(f"interf_u: guided and retry work do not reconcile in pass {step}")


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
