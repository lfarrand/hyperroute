# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join causal video search placement, measured time and exact checkpoint bytes."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

from handoff_budget import reconcile as read_checkpoints, source_windows
from window_budget import oracle, reconcile


def entry_choices(windows):
    """A missing exact history can fall back to the latest window of the same net."""
    exact, last_net = {}, {}
    for phase, identity in windows:
        family = "negotiation" if phase.startswith("negotiate ") else phase
        key = (family, *identity[:-1])
        net = (family, identity[0])
        previous = exact.get(key)
        fallback = last_net.get(net, 0) if previous is None else previous
        yield family, {"checkpoint": False, "prior bounds": (previous or 0) > 8192,
                       "net fallback": fallback > 8192, "every entry": True}
        exact[key] = last_net[net] = identity[-1]


def aggregate(windows, clocks, payloads):
    sums = defaultdict(lambda: defaultdict(lambda: defaultdict(Counter)))
    for ordinal, ((_, identity), (phase, choices), clock) in enumerate(
            zip(windows, entry_choices(windows), clocks, strict=True)):
        if phase not in ("negotiation", "second chance"):
            continue
        full, coarse, suffix, nested = map(int, clock.split()[-4:])
        crossed = identity[-1] > 8192
        if crossed != (ordinal in payloads):
            raise ValueError("checkpoint and clock coverage differ")
        for rule, entry in choices.items():
            late = crossed and not entry
            elapsed = full - coarse if entry else suffix - nested
            for group in ("all", "odd nets" if identity[0] % 2 else "even nets"):
                sums[phase][rule][group].update(
                    entry=int(entry), short_entries=int(entry and not crossed), late=int(late),
                    checkpoint_bytes=payloads[ordinal] if late else 0, eligible_ns=elapsed)
    return sums


def study():
    root = Path(__file__).resolve().parent
    identities = oracle()
    reference, width, height = source_windows()
    with ZipFile(root / "m4-frontier-handoff.zip") as z:
        checkpoints = read_checkpoints(z.read("checks/video-0-metal.log").decode().splitlines(),
                                       reference, width, height, 4)
        if checkpoints != json.loads(z.read("results.json"))["windows"]:
            raise ValueError("original checkpoint records differ")
    payloads = {r["ordinal"]: r["sparse_bytes"] for r in checkpoints}
    trials = []
    with ZipFile(root / "studypc-window-clocks.zip") as z:
        saved = {(r["round"], r["mode"]): r for r in json.loads(z.read("budgets.json"))}
        for row in map(json.loads, z.read("timings/runs.jsonl").splitlines()):
            key = (row["round"], row["mode"])
            stem = f"timings/video-{key[0]}-{key[1]}"
            stderr = z.read(stem + ".stderr")
            if hashlib.sha256(stderr).hexdigest() != row["stderr_sha256"]:
                raise ValueError("diagnostic clock hash differs")
            report = json.loads(z.read(stem + ".json"))
            clocks = [s for s in stderr.decode().splitlines() if s.startswith("hr_window_clock\t")]
            phases = reconcile(clocks, identities, report["phases"])
            source = saved.pop(key)
            if report["workers"] != 1 or source["wall_s"] != row["wall_s"]:
                raise ValueError("diagnostic settings or whole time differs")
            sums = aggregate(identities, clocks, payloads)
            for phase, rules in sums.items():
                baseline = phases[phase]
                prior = rules["prior bounds"]["all"]
                if (prior["entry"] != baseline["entry_starts"] or prior["late"] != baseline["suffix_starts"]
                        or abs(prior["eligible_ns"] / 1e9 - baseline["entry_or_suffix_s"]) > 1e-7):
                    raise ValueError("prior policy differs from measured reference")
                for groups in rules.values():
                    a = groups["all"]
                    if groups["odd nets"] + groups["even nets"] != a:
                        raise ValueError("held-apart net groups do not reconstruct the phase")
                    spare = (2/3) * a["eligible_ns"] / 1e9 - baseline["phase_s"] / 2
                    a["headroom_3x_forward_s"] = spare
                    spare += source["activation_ns"][phase]["block_only"] / 2e9
                    a["headroom_with_2x_block_s"] = spare
                    a["mean_integration_us"] = spare * 1e6 / (a["entry"] + a["late"])
            trials.append(dict(round=key[0], engine=key[1], whole_s=row["wall_s"],
                               negotiation_s=phases["negotiation"]["phase_s"],
                               second_chance_s=phases["second chance"]["phase_s"],
                               combined_s=phases["combined"]["phase_s"], policies=sums))
    if saved or len(trials) != 6:
        raise ValueError("missing diagnostic trial")
    return trials


if __name__ == "__main__":
    print(json.dumps(study(), indent=2))
