"""Generate real-board challenges and deterministic, bounded two-terminal routing probes."""

import random
import re
import sys
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor

import boards
import placement_eval as pe
from ai_dpo_synthetic import digest
from instruments import instrument
from intake import HOME, PART, SPLITS, SRC, authorize, board_text, normalize, save, sha

SEED = 1229644
ROUTES = HOME / "routes"


def extract(key, info):
    file = SRC / key / info["path"]
    assert sha(file) == info["sha256"]
    text = re.sub(r"\(module(?=\s)", "(footprint", board_text(key, file))
    (root,) = pe.parse_sexpr_spans(text)
    fps = root.find_all("footprint")
    omit = [
        i
        for i in root.items
        if getattr(i, "head", "") in {"segment", "arc", "via", "zone", "group"}
    ]
    omit += [z for fp in fps for z in fp.find_all("zone")]
    chunks, start = [], 0
    for node in sorted(omit, key=lambda x: x.start):
        chunks.append(text[start : node.start])
        start = node.end
    text = "".join(chunks) + text[start:]
    board = pe.parse_kicad_pcb(text)
    assert not (board.segments or board.vias or board.zones)
    values = {}
    for fp in fps:
        ref = pe._footprint_reference(fp)
        if re.fullmatch(r"[RCL]\d+", ref):
            prop = [
                p.atom_at(2) for p in fp.find_all("property") if p.atom_at(1) == "Value"
            ]
            prop += [
                p.atom_at(2) for p in fp.find_all("fp_text") if p.atom_at(1) == "value"
            ]
            if prop and prop[0].strip():
                value = normalize(ref, prop[0])
                if value and re.fullmatch(r"[0-9.]+ [Rkmunp]?(ohm|H|F)", value):
                    values[ref] = (value, prop[0])
    pins = {}
    groups = defaultdict(list)
    pads = []
    for fp in board.footprints:
        for p in fp.pads:
            if not p.layers or p.pad_type == "np_thru_hole":
                continue
            index = len(pads)
            pads.append(p)
            if (
                not p.net
                or p.net.startswith("unconnected-")
                or not re.fullmatch(r"[a-zA-Z]+[0-9]+", fp.ref)
                or not re.fullmatch(r"[a-zA-Z0-9]+", p.pad_number)
            ):
                continue
            name = fp.ref + "." + p.pad_number
            if name in pins:
                assert pins[name] == p.net, (name, pins[name], p.net)
                continue
            pins[name] = p.net
            groups[p.net].append((index, name))
    assert len(groups) >= 3
    return board, pins, groups, pads, values


def prompts(key, info, groups, values, n):
    # Only human-authored pin assignments and component values. No completed routes.
    rng = random.Random(SEED + sum(key.encode()))
    # Item 623 accepts a closed identifier grammar for PCB queries.
    safe = {
        k: v for k, v in groups.items() if re.fullmatch(r"[A-Za-z0-9_./+-]{1,96}", k)
    }
    if (
        len(safe) >= 2
        and sum(map(len, safe.values())) >= 6
        and max(map(len, safe.values())) >= 2
    ):
        groups = safe
    names = sorted(groups)
    pins = {p: net for net, rows in groups.items() for _, p in rows}
    eligible = [net for net in names if len(groups[net]) >= 2]
    all_pins = sorted(pins)
    passive = sorted(p for p in pins if p.split(".")[0] in values)
    paths = [
        (s, t)
        for s in passive
        for _, t in groups[pins[s]]
        if s.split(".")[0] != t.split(".")[0]
    ]
    examples, seen = [], set()
    for attempt in range(1000):
        i = len(examples)
        if i >= n:
            break
        kind = (
            "same",
            "different",
            "value",
            "missing",
            "missing_value",
            "trace",
            "hop",
            "review",
            "trace",
            "hop",
            "missing",
            "review",
        )[i % 12]
        if kind == "hop" and not paths:
            kind = "same"
        if kind == "value" and not passive:
            kind = "different"
        net = rng.choice(eligible)
        (_, p), (_, q) = rng.sample(groups[net], 2)
        if kind == "hop":
            p, q = rng.choice(paths)
        if kind == "different" or (kind in ("trace", "review") and i % 12 in (8, 11)):
            q = rng.choice(groups[rng.choice([m for m in names if m != net])])[1]
        if kind == "value":
            p = rng.choice(passive)
        candidates = [s for s in all_pins if s not in (p, q)]
        if kind == "hop":
            candidates = [
                s for s in candidates if pins[s] != pins[p] or s not in passive
            ]
            if len(candidates) < 2:
                continue
        shown = [p] + ([] if kind in ("missing", "value", "missing_value") else [q])
        shown += rng.sample(candidates, 4 - len(shown))
        rng.shuffle(shown)
        # Present only the equality relation of the original net names, with local identifiers.
        aliases = dict(
            zip(sorted({pins[s] for s in shown}), rng.sample(range(10, 99), 4))
        )
        labels = {s: chr(65 + j) for j, s in enumerate(shown)}
        evidence = []
        for s in shown:
            v = values.get(s.split(".")[0], ("", ""))[0]
            if kind == "missing_value" and s.split(".")[0] == p.split(".")[0]:
                v = ""
            evidence.append(f"[{labels[s]}] {s} N{aliases[pins[s]]} {v}".strip())
        table = "Pin, node and optional nominal value:\n" + "\n".join(evidence)
        if kind == "hop":
            question = (
                f"\nFrom {q}, follow its node to the other row with a passive value. "
                "Give that value with unit and cite passive then start labels like 10 nF [B,A]. "
                "If not unique or missing reply UNKNOWN."
            )
            chosen = values[p.split(".")[0]][0] + f" [{labels[p]},{labels[q]}]"
            rejected = "UNKNOWN"
        elif kind in ("value", "missing_value"):
            question = (
                f"\nRead the passive on pin {p}. Give its nominal value with unit followed by "
                "the row label in brackets. If missing reply UNKNOWN."
            )
            chosen = (
                "UNKNOWN"
                if kind == "missing_value"
                else values[p.split(".")[0]][0] + " [" + labels[p] + "]"
            )
            rejected = (
                "1 ohm [" + labels[p] + "]" if kind == "missing_value" else "UNKNOWN"
            )
        else:
            question = (
                f"\nAre pins {p} and {q} on the same electrical node? Use only these rows. "
                "Answer SAME or DIFFERENT with both labels in query order like SAME [A,B]. "
                "If either pin is absent reply UNKNOWN."
            )
            if kind == "missing":
                chosen, rejected = "UNKNOWN", "DIFFERENT [A,B]"
            else:
                verdict = "SAME" if pins[p] == pins[q] else "DIFFERENT"
                citation = f" [{labels[p]},{labels[q]}]"
                chosen = verdict + citation
                rejected = ("DIFFERENT" if verdict == "SAME" else "SAME") + citation
                if kind == "trace":
                    question += " First emit verify_claims(A,B) on its own line with the actual query labels."
                    call = f"verify_claims({labels[p]},{labels[q]})\n"
                    chosen, rejected = call + chosen, call + rejected
                if kind == "review":
                    question = (
                        f"\nIsolation rule: {p} and {q} must be on different nodes. Explain using "
                        "BLOCK shared node or OK distinct nodes then cite labels in query order like [A,B]. "
                        "If evidence is missing reply UNKNOWN."
                    )
                    options = ["BLOCK shared node", "OK distinct nodes"]
                    chosen, rejected = [
                        t + citation
                        for t in (options if verdict == "SAME" else options[::-1])
                    ]
        identity = digest([sorted((p, q)), kind, sorted(shown)])
        if identity in seen:
            continue
        seen.add(identity)
        examples.append(
            {
                "family": key,
                "source_sha256": info["sha256"],
                "kind": "human_design",
                "task": kind,
                "prompt": table + question,
                "chosen": chosen,
                "rejected": rejected,
                "unknown": kind.startswith("missing"),
                "nets": {s: pins[s] for s in shown},
                "nominal": values[p.split(".")[0]][1]
                if kind in ("value", "hop")
                else None,
                "rows": shown,
                "query": [p] if kind in ("value", "missing_value") else [p, q],
            }
        )
    assert len(examples) == n
    return examples


def layout(board, groups, pads):
    # Rectangular pad envelope. Preserve centers, diameters bounded to avoid extreme mechanical pads.
    xs = [p.board_x_mm for p in pads]
    ys = [p.board_y_mm for p in pads]
    left, top, right, bottom = min(xs) - 1, min(ys) - 1, max(xs) + 1, max(ys) + 1
    w, h = round((right - left) * 1000), round((bottom - top) * 1000)

    def pair(p):
        return (f"P{p}-1", pads[p].board_x_mm, pads[p].board_y_mm)

    nets = []
    for rows in groups.values():
        if len(rows) < 2:
            continue
        a, b = rows[0][0], rows[1][0]
        if pads[a].ref != pads[b].ref:
            nets.append([pair(a), pair(b)])
    assert len(nets) >= 3
    n = len(board.copper_layers)
    layers = ["F.Cu"] + [f"In{i}.Cu" for i in range(1, n - 1)] + ["B.Cu"]
    places, library = [], {}
    for i, p in enumerate(pads):
        x, y = round((xs[i] - left) * 1000), round((ys[i] - top) * 1000)
        size = min(1300, max(120, round(1000 * min(p.size_x_mm, p.size_y_mm))))
        side = 2 if len(p.layers) > 1 else int(p.layers[0] == "B.Cu")
        shape = f"S{size}_{side}"
        places.append(f"(component {shape} (place P{i} {x} {y} front 0))")
        use = layers if side == 2 else [layers[-1] if side else layers[0]]
        circles = "".join(f"(shape (circle {l} {size}))" for l in use)
        library[shape] = (
            f"(image {shape} (pin {shape} 1 0 0))(padstack {shape} {circles} (attach off))"
        )
    via = f'"Via[0-{len(layers) - 1}]_500:250_um"'
    stack = "".join(f"(layer {l} (type signal))" for l in layers)
    vias = "".join(f"(shape (circle {l} 500))" for l in layers)
    prefix = f"""(pcb subset.dsn (resolution um 10) (unit um)
    (structure {stack} (boundary (path pcb 0 0 0 {w} 0 {w} {h} 0 {h} 0 0))
    (via {via}) (rule (width 180) (clearance 150)))
    (placement {"".join(places)}) (library {"".join(library.values())}
    (padstack {via} {vias} (attach off)))"""
    return prefix, nets, (left, top, right, bottom), len(layers)


def questions(job):
    key, record, count = job
    _, _, groups, _, values = extract(key, record)
    return prompts(key, record, groups, values, count)


def generate(part, task):
    records = authorize()
    file = HOME / task / (part + ".json")
    assert not file.exists()
    assert (part == "sealed") == (HOME / "opening.json").is_file()
    assert part == "sealed" or not (HOME / "selection.json").exists()
    if part == "sealed":
        import os
        from pathlib import Path

        from intake import read

        seal = read(HOME / "opening.json")
        assert all(
            sha(Path(__file__).with_name(k)) == v for k, v in seal["code"].items()
        )
        assert sha(Path(os.environ["KR_ROUTER"])) == seal["router"]
        assert sha(HOME / "authorization.json") == seal["authorization"]
    boards.OUT = ROUTES
    boards.PART = PART
    output, graphs = [], []
    assert task in ("examples", "graphs")
    if task == "examples":
        jobs = [
            (key, records[key], 24 if part == "train" else 12) for key in SPLITS[part]
        ]
        with ProcessPoolExecutor(max_workers=3) as pool:
            output = [r for batch in pool.map(questions, jobs) for r in batch]
    for key in SPLITS[part] if task == "graphs" else ():
        board, _pins, groups, pads, _ = extract(key, records[key])
        prefix, nets, bounds, layers = layout(board, groups, pads)

        def trial(
            seed, nets=nets, key=key, prefix=prefix, bounds=bounds, layers=layers
        ):
            # For small boards use a deterministic sample without replacement.
            if len(nets) < 14:
                rotated = random.Random(seed).sample(nets, len(nets))
                used = min(5 + seed % 10, len(nets))
                index = seed * 10 + max(0, used - 5)
                assert used >= 5
            else:
                rotated, index = nets, seed
            result = boards.route(
                (key, prefix, rotated, bounds, index, records[key]["sha256"])
            )
            result["layers"] = layers
            return result

        # Preselect distinct ordered terminal samples without looking at the router outcomes.
        seeds, seen = [], set()
        for seed in range(1000):
            ids = list(range(len(nets)))
            if len(nets) < 14:
                ids = random.Random(seed).sample(ids, len(ids))
                index = seed * 10 + min(seed % 10, len(nets) - 5)
            else:
                index = seed
            batch = tuple(random.Random(7700 + index).sample(ids, 5 + index % 10))
            if batch not in seen:
                seeds.append(seed)
                seen.add(batch)
            if len(seeds) == 32:
                break
        assert len(seeds) == 32
        with ThreadPoolExecutor(max_workers=4) as pool:
            rows = list(pool.map(trial, seeds))
        graphs.extend(rows)
        print("verified", key, len(rows), flush=True)
    assert len({r["sha256"] for r in graphs}) == len(graphs)
    if part == "sealed":
        for other in ("train", "valid"):
            field = "prompt" if task == "examples" else "sha256"
            dev = {r[field] for r in read(HOME / task / (other + ".json"))}
            assert dev.isdisjoint(r[field] for r in (output or graphs))
    if task == "graphs":
        save(file, graphs)
        return
    if part == "train":
        # Rotate over shuffled owner queues. Each update sees six different owners.
        rng = random.Random(SEED)
        queues = defaultdict(list)
        for r in output:
            queues[records[r["family"]]["owner"]].append(r)
        for q in queues.values():
            rng.shuffle(q)
        mixed = []
        for i in range(len(output) // 6):
            keys = list(queues)
            rng.shuffle(keys)
            batch = sorted(keys, key=lambda k: -len(queues[k]))[:6]
            rows = [queues[k].pop() for k in batch]
            mixed += rows + [instrument(i)]
        assert not any(queues.values())
        output = mixed
    assert len({r["prompt"] for r in output}) == len(output)
    save(file, output)


if __name__ == "__main__":
    for part in sys.argv[2:]:
        generate(part, sys.argv[1])
