# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the consecutive-pop measurements against real modes, counts and saved masks."""
from collections import Counter
import json
from pathlib import Path
import sys
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows
from placement_cost import entry_choices
from window_budget import oracle

MASKS = (1|2|4|16, 1|2|8|16, 1|2|8, 1|2)
RULES = ("all marked calls", "via cache hits resident", "hits and parent walks resident", "default edge misses and direct exact checks")


def spans(events, mask):
    """Compute uninterrupted runs independently of the C++ counter."""
    lengths = Counter()
    start = None
    for i, bits in enumerate(events):
        if bits & ~63 or (bits & 8 and not bits & 4):
            raise ValueError("invalid callback record")
        if bits & (32|mask) and start is not None:
            lengths[i-start] += 1
            start = None
        if not (bits & mask) and start is None:
            start = i
    if start is not None:
        lengths[len(events)-start] += 1
    def covered(minimum):
        return sum(n*c for n,c in lengths.items() if n >= minimum)
    return [covered(1), sum(lengths.values()), covered(32), covered(256), max(lengths, default=0)]


def collect(folder):
    lines = (folder/"audit/checks/video-0-metal.log").read_text().splitlines()
    windows = list(checked_windows(lines, source_windows()[0]))
    if windows != window_modes():
        raise ValueError("original per-window mode changed")
    choices = list(entry_choices(oracle()))
    sampled = {w["ordinal"] for w in selected_windows()+selected_windows(holdout=True)}
    if {f.name for f in folder.glob("callbacks-*.bin")} != {f"callbacks-{i}.bin" for i in sampled}:
        raise ValueError("unexpected sampled callback streams")
    records = {}
    ordinal = 0
    for line in lines:
        if line.startswith("hr_live_indexed "):
            ordinal += 1
        elif line.startswith("hr_callbacks "):
            data = list(map(int, line.split()[1:]))
            if len(data) != 48 or data[0] in records or data[0] != ordinal or min(data) < 0:
                raise ValueError("wrong record length, order or count")
            records[ordinal] = data
    phase_sums = {}
    for w in windows:
        i, n = w["ordinal"], w["count"]
        phase, rules = choices[i]
        if phase not in ("negotiation", "second chance"):
            continue
        r = records.pop(i)
        if r[1] != n or max(r[2:8]) > n or r[5] > r[4]:
            raise ValueError("callback counts differ from accepted pops")
        stats = phase_sums.setdefault(phase,dict(windows=0, pops=0, callback_pops=[0]*6, scopes={}))
        stats["windows"] += 1
        stats["pops"] += n
        stats["callback_pops"] = [a+b for a,b in zip(stats["callback_pops"],r[2:8],strict=True)]
        if i in sampled:
            raw = (folder/f"callbacks-{i}.bin").read_bytes()
            if len(raw) != n or [sum(1 for x in raw if x & (1<<k)) for k in range(6)] != r[2:8]:
                raise ValueError("sample size or callback tally differs")
        for start, offset in ((0,8),(8192,28)):
            part = max(0,n-start)
            last_free = 0
            for j, rule in enumerate(RULES):
                row = r[offset+5*j:offset+5*j+5]
                free, runs, at32, at256, longest = row
                if (not last_free <= free <= part or not 0 <= at256 <= at32 <= free
                        or not 0 <= runs <= free or (free > 0) != (runs > 0)
                        or longest > free or runs*longest < free
                        or (at32 > 0) != (longest >= 32) or (at256 > 0) != (longest >= 256)):
                    raise ValueError("impossible uninterrupted-pop summary")
                last_free = free
                if i in sampled and spans(raw[start:], MASKS[j]) != row:
                    raise ValueError(f"sampled spans differ at window {i}")
                scopes = []
                if start == 0:
                    scopes.append("full phase")
                if start == (0 if rules["net fallback"] else 8192):
                    scopes.append("net fallback placement")
                for scope in scopes:
                    s = stats["scopes"].setdefault(scope,{}).setdefault(rule,Counter())
                    s.update(pops=part, free=free, spans=runs, in_32=at32, in_256=at256)
                    s["longest"] = max(s["longest"],longest)
    if records or ordinal != len(windows):
        raise ValueError("extra or missing windows")
    # Give the hypothetical implementation credit for speeding up all eligible
    # forward work, including marked pops. This is an optimistic overhead ceiling.
    budgets = json.loads(Path(__file__).with_name("studypc-placement-cost.json").read_bytes())
    trials = []
    for t in budgets:
        trial = {k:t[k] for k in ("round","engine","whole_s","negotiation_s","second_chance_s","combined_s")}
        trial["allowance_us_per_span"] = {}
        for phase, data in phase_sums.items():
            p = t["policies"][phase]["net fallback"]["all"]
            runs = data["scopes"]["net fallback placement"]
            trial["allowance_us_per_span"][phase] = {
                rule: p["headroom_with_2x_block_s"]*1e6 / value["spans"]
                for rule,value in runs.items()
            }
        trials.append(trial)
    samples = []
    for w in selected_windows()+selected_windows(holdout=True):
        seq = w["ordinal"]
        raw = (folder/f"callbacks-{seq}.bin").read_bytes()
        samples.append(dict(ordinal=seq, phase=w["phase"], net=w["net"], pops=len(raw),
                            cohort="weighted" if len(samples)<6 else "chronological",
                            full_spans={rule:spans(raw,mask) for rule,mask in zip(RULES,MASKS,strict=True)}))
    return dict(phases=phase_sums, samples=samples, trials=trials)


if __name__ == "__main__":
    print(json.dumps(collect(Path(sys.argv[1])),indent=2))
