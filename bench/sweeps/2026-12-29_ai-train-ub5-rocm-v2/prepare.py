"""Generate real-board challenges and deterministic, bounded two-terminal routing probes."""
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import random
import re
import sys

import placement_eval as pe
import boards
from corpus import normalize
from ai_dpo_synthetic import circuit, digest
from intake import HOME, SRC, SPLITS, PART, read, save, sha, authorize

SEED = 1229626
ROUTES = HOME / "routes"


def extract(key, info):
    file = SRC / key / info["path"]
    assert sha(file) == info["sha256"]
    text = re.sub(r"\(module(?=\s)", "(footprint", file.read_text())
    root, = pe.parse_sexpr_spans(text)
    fps = root.find_all("footprint")
    omit = [i for i in root.items if getattr(i, "head", "") in {"segment", "arc", "via", "zone", "group"}]
    omit += [z for fp in fps for z in fp.find_all("zone")]
    chunks, start = [], 0
    for node in sorted(omit, key=lambda x: x.start):
        chunks.append(text[start:node.start])
        start = node.end
    text = "".join(chunks) + text[start:]
    board = pe.parse_kicad_pcb(text)
    assert not (board.segments or board.vias or board.zones)
    values = {}
    for fp in fps:
        ref = pe._footprint_reference(fp)
        if re.fullmatch(r"[RCL]\d+", ref):
            prop = [p.atom_at(2) for p in fp.find_all("property") if p.atom_at(1) == "Value"]
            prop += [p.atom_at(2) for p in fp.find_all("fp_text") if p.atom_at(1) == "value"]
            if prop and prop[0].strip():
                value = normalize(ref, prop[0])
                if value and re.fullmatch(r"[0-9.]+ [Rkmunp]?(ohm|H|F)", value):
                    values[ref] = value
    pins = {}
    groups = defaultdict(list)
    pads = []
    for fp in board.footprints:
        for p in fp.pads:
            if not p.layers or p.pad_type == "np_thru_hole":
                continue
            index = len(pads)
            pads.append(p)
            if not p.net or not re.fullmatch(r"[a-zA-Z]+[0-9]+", fp.ref) or not re.fullmatch(r"[a-zA-Z0-9]+", p.pad_number):
                continue
            name = fp.ref+"."+p.pad_number
            if name in pins:
                assert pins[name] == p.net
                continue
            pins[name] = p.net
            groups[p.net].append((index, name))
    assert len(groups) >= 3
    return board, pins, groups, pads, values


def prompts(key, info, groups, values, n):
    # Only human-authored pin assignments and component values. No completed routes.
    rng = random.Random(SEED+sum(key.encode()))
    names = sorted(groups)
    pins = {p: net for net, rows in groups.items() for _, p in rows}
    eligible = [net for net in names if len(groups[net]) >= 2]
    all_pins = sorted(pins)
    passive = sorted(p for p in pins if p.split(".")[0] in values)
    examples, seen = [], set()
    for attempt in range(1000):
        i = len(examples)
        if i >= n:
            break
        kind = ("same", "different", "value", "missing", "different", "same")[i % 6]
        if kind == "value" and not passive:
            kind = "different"
        net = rng.choice(eligible)
        (_, p), (_, q) = rng.sample(groups[net], 2)
        if kind == "different":
            q = rng.choice(groups[rng.choice([m for m in names if m != net])])[1]
        if kind == "value":
            p = rng.choice(passive)
        candidates = [s for s in all_pins if s not in (p, q)]
        shown = [p] + ([] if kind in ("missing", "value") else [q])
        shown += rng.sample(candidates, 4-len(shown))
        rng.shuffle(shown)
        # Present only the equality relation of the original net names, with local identifiers.
        aliases = dict(zip(sorted({pins[s] for s in shown}), rng.sample(range(10, 99), 4)))
        labels = {s: chr(65+j) for j, s in enumerate(shown)}
        evidence = []
        for s in shown:
            v = values.get(s.split(".")[0], "")
            evidence.append(f"[{labels[s]}] {s} N{aliases[pins[s]]} {v}".strip())
        table = "Pin, node and optional nominal value:\n"+"\n".join(evidence)
        if kind == "value":
            question = (f"\nRead the passive on pin {p}. Give its nominal value with unit followed by "
                        "the row label in brackets. If missing reply UNKNOWN.")
            chosen = values[p.split(".")[0]] + " ["+labels[p]+"]"
            rejected = "UNKNOWN"
        else:
            question = (f"\nAre pins {p} and {q} on the same electrical node? Use only these rows. "
                        "Answer SAME or DIFFERENT with both labels in query order like SAME [A,B]. "
                        "If either pin is absent reply UNKNOWN.")
            if kind == "missing":
                chosen, rejected = "UNKNOWN", "DIFFERENT [A,B]"
            else:
                verdict = "SAME" if pins[p] == pins[q] else "DIFFERENT"
                citation = f" [{labels[p]},{labels[q]}]"
                chosen = verdict+citation
                rejected = ("DIFFERENT" if verdict == "SAME" else "SAME")+citation
        identity = digest([sorted((p,q)), kind, sorted(shown)])
        if identity in seen:
            continue
        seen.add(identity)
        examples.append(dict(family=key, source_sha256=info["sha256"], kind="human_design", task=kind,
                             prompt=table+question, chosen=chosen, rejected=rejected, unknown=kind=="missing",
                             rows=shown, query=[p] if kind=="value" else [p,q]))
    assert len(examples) == n
    return examples


def layout(board, groups, pads):
    # Rectangular pad envelope. Preserve centers, diameters bounded to avoid extreme mechanical pads.
    xs = [p.board_x_mm for p in pads]
    ys = [p.board_y_mm for p in pads]
    left, top, right, bottom = min(xs)-1, min(ys)-1, max(xs)+1, max(ys)+1
    w, h = round((right-left)*1000), round((bottom-top)*1000)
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
    layers = ["F.Cu"]+[f"In{i}.Cu" for i in range(1,n-1)]+["B.Cu"]
    places, library = [], {}
    for i, p in enumerate(pads):
        x, y = round((xs[i]-left)*1000), round((ys[i]-top)*1000)
        size = min(1300, max(120, round(1000*min(p.size_x_mm, p.size_y_mm))))
        side = 2 if len(p.layers)>1 else int(p.layers[0]=="B.Cu")
        shape = f"S{size}_{side}"
        places.append(f"(component {shape} (place P{i} {x} {y} front 0))")
        use = layers if side == 2 else [layers[-1] if side else layers[0]]
        circles = "".join(f"(shape (circle {l} {size}))" for l in use)
        library[shape] = f"(image {shape} (pin {shape} 1 0 0))(padstack {shape} {circles} (attach off))"
    via = f'"Via[0-{len(layers)-1}]_500:250_um"'
    stack = "".join(f"(layer {l} (type signal))" for l in layers)
    vias = "".join(f"(shape (circle {l} 500))" for l in layers)
    prefix = f"""(pcb subset.dsn (resolution um 10) (unit um)
    (structure {stack} (boundary (path pcb 0 0 0 {w} 0 {w} {h} 0 {h} 0 0))
    (via {via}) (rule (width 180) (clearance 150)))
    (placement {''.join(places)}) (library {''.join(library.values())}
    (padstack {via} {vias} (attach off)))"""
    return prefix, nets, (left, top, right, bottom), len(layers)


def generate(part):
    records = authorize()
    if part == "sealed":
        assert (HOME/"opening.json").is_file()
        assert not any((HOME/p/"sealed.json").exists() for p in ("examples", "graphs"))
    else:
        assert not (HOME/"selection.json").exists()
    boards.OUT = ROUTES
    boards.PART = PART
    output, graphs = [], []
    for key in SPLITS[part]:
        board, pins, groups, pads, values = extract(key, records[key])
        output.extend(prompts(key, records[key], groups, values, 48 if part=="train" else 12))
        prefix, nets, bounds, layers = layout(board, groups, pads)
        def trial(seed):
            # For small boards use a deterministic sample without replacement.
            if len(nets) < 14:
                rotated = random.Random(seed).sample(nets, len(nets))
                used = min(5+seed%10, len(nets))
                index = seed*10 + max(0, used-5)
                assert used >= 5
            else:
                rotated, index = nets, seed
            result = boards.route((key, prefix, rotated, bounds, index, records[key]["sha256"]))
            result["layers"] = layers
            return result
        with ThreadPoolExecutor(max_workers=3) as pool:
            rows = list(pool.map(trial, range(32)))
        graphs.extend(rows)
        print("verified", key, len(rows), flush=True)
    assert len({r["sha256"] for r in graphs}) == len(graphs)
    if part == "train":
        random.Random(SEED).shuffle(output)
        mixed = []
        for i in range(len(output)//4):
            row = circuit(("rc_low","rlc_band","inverting","noninverting")[i%4], 5100+i, bool(i%2))
            assert row["native"] and row["license"] == "Apache-2.0"
            mixed += output[4*i:4*i+4] + [dict(row, kind="synthetic", prompt=row["prompt"]+
                " Reply accept or refute, then the calculated value in parentheses.")]
        output = mixed
    save(HOME/"graphs"/(part+".json"), graphs)
    save(HOME/"examples"/(part+".json"), output)


if __name__ == "__main__":
    for part in sys.argv[1:]:
        generate(part)
