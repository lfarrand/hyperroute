"""Replay the three-engine quality comparison with KiCad's Python interpreter."""
import argparse
import hashlib
import json
import re
import sys
from collections import Counter
from pathlib import Path

import pcbnew

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
sys.path.insert(0, str(REPO / "tools"))
import bench
import kicad_roundtrip as hr


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def waffle_settings(board_file, dsn):
    board = pcbnew.LoadBoard(str(board_file))
    native = dsn.read_text(encoding="utf-8")
    # KiCad exports the structure's dimensions in micrometres. Footprint rules
    # in the same DSN can have different values, e.g. esp_prog pad clearance.
    if "(unit um)" not in native:
        raise ValueError("Expected KiCad DSN dimensions in micrometres")
    width = re.search(r"^      \(width ([\d.]+)\)", native, re.M)
    clearance = re.search(r"^      \(clearance ([\d.]+)\)", native, re.M)
    via = re.search(r'Via\[\d+-\d+\]_([\d.]+):([\d.]+)_um', native)
    if not (width and clearance and via):
        raise ValueError("Missing KiCad DSN track, clearance or via dimensions")
    inner = [f"Inner {i}" for i in range(1, board.GetCopperLayerCount() - 1)]
    return {
        "width": float(width[1]) / 1000, "clearance": float(clearance[1]) / 1000,
        "viaDiameter": float(via[1]) / 1000, "viaDrill": float(via[2]) / 1000,
        "edgeClearance": pcbnew.ToMM(board.GetDesignSettings().m_CopperEdgeClearance),
        "layers": ["Top", *inner, "Bottom"],
        "multipleClasses": len(re.findall(r"^    \(class ", native, re.M)) > 1,
    }


def point(xy):
    return pcbnew.VECTOR2I(*(round(v * 1e6) for v in xy))


def apply_proposal(base, dest, proposal):
    board = pcbnew.LoadBoard(str(base))
    nets = {hr.plain_net_name(n.GetNetname()): n.GetNetCode()
            for n in board.GetNetInfo().NetsByName().values()}
    for item in proposal["add"]:
        code = nets[item["net"]]
        if item["kind"] == "track":
            key = item["layer"]
            if key in ("Top", "Bottom"):
                layer = pcbnew.F_Cu if key == "Top" else pcbnew.B_Cu
            else:
                match = re.fullmatch(r"Inner (\d+)", key)
                if not match:
                    raise ValueError(f"Unmapped signal layer {key}")
                layer = board.GetLayerID(f"In{match[1]}.Cu")
                if layer == pcbnew.UNDEFINED_LAYER:
                    raise ValueError(f"Signal layer absent on board: {key}")
            for start, end in zip(item["points"], item["points"][1:]):
                track = pcbnew.PCB_TRACK(board)
                track.SetLayer(layer)
                track.SetStart(point(start))
                track.SetEnd(point(end))
                track.SetWidth(round(item["width"] * 1e6))
                track.SetNetCode(code)
                board.Add(track)
        elif item["kind"] == "via":
            if (item.get("fromLayer", "Top"), item.get("toLayer", "Bottom")) != ("Top", "Bottom"):
                raise ValueError("The proposal contains a non-through via")
            via = pcbnew.PCB_VIA(board)
            via.SetPosition(point((item["x"], item["y"])))
            via.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
            via.SetWidth(round(item["diameter"] * 1e6))
            via.SetDrill(round(item["drill"] * 1e6))
            via.SetNetCode(code)
            board.Add(via)
        else:
            raise ValueError(f"Unmapped copper object {item['kind']}")
    for zone in list(board.Zones()):
        if hr._temporary_graphic_zone(zone):
            board.Delete(zone)
    if not pcbnew.SaveBoard(str(dest), board):
        raise RuntimeError(f"Could not save {dest}")
    hr.copy_project_rules(str(base), str(dest))


def run_arm(args, engine, base, dsn, folder, counts, baseline):
    dest = folder / (engine + ".kicad_pcb")
    output = folder / (engine + ".json")
    session = folder / "hyperroute.ses"
    if engine == "hyperroute":
        _, command = hr.router_command(str(args.router), str(dsn), str(session), str(output),
                                       hr.project_rules(str(base)), [])
    else:
        command = [str(args.node), str(HERE / "waffle.cjs"), str(args.waffle),
                   str(base), str(base.parent / "rules.json"), engine, str(output)]
    code, stdout, stderr = hr.run_tree(command, 1200)
    (folder / (engine + ".log")).write_text(stdout + stderr, encoding="utf-8")
    if code is None and (engine != "hyperroute" or not hr.session_usable(str(session))):
        return {"status": "timeout", "cap_seconds": 1200}
    if code is not None and code not in ((0, 2) if engine == "hyperroute" else (0,)):
        return {"status": "route_error", "exit": code, "detail": stderr[-1800:]}
    extra = {}
    if engine == "hyperroute":
        hr.import_ses(str(base), str(session), str(dest))
    else:
        proposal = json.loads(output.read_text(encoding="utf-8"))
        apply_proposal(base, dest, proposal)
        report = proposal["report"]
        extra = {"waffle_requested": proposal["audit"]["connections"],
                 "waffle_reported_routed": report.get("routed"),
                 "declared_pairs": len(report.get("pairs", [])), "strategy": report.get("alternate")}
    drc = hr.drc(str(dest))
    new = hr.new_violations(drc, baseline)
    after = hr.connection_counts(str(dest))["unconnected"]
    score = hr.score(counts["unconnected"], after, counts["unconnected_all"] - counts["unconnected"])
    return dict(status="scored" if code is not None else "timeout_with_session", **score,
                **hr.copper_stats(str(dest)), new_drc=len(new), **extra,
                new_types=dict(Counter(v.split("|", 1)[0] for v in new)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("demos", "waffle", "node", "router", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--boards", nargs="+", help="Board stems; default: both complete suites")
    args = parser.parse_args()
    args.waffle = args.waffle.resolve()
    args.router = args.router.resolve()
    args.node = args.node.resolve()
    demos = {Path(s).name: args.demos / (s + ".kicad_pcb") for s in bench.DEMOS}
    corpus = REPO / "bench/corpus/krt"
    entries = json.loads((corpus / "corpus.json").read_text(encoding="utf-8"))["boards"]
    if any(e["keep_pours"] for e in entries):
        parser.error("The corpus now requests preserved pours; this study used stripped pours")
    sources = {**demos, **{e["board"]: corpus / e["file"] for e in entries}}
    names = args.boards or list(sources)
    for name in names:
        if name not in sources or not sources[name].is_file():
            parser.error(f"Missing board: {name}")
        if (args.out / name).exists():
            parser.error(f"Choose a fresh output directory for {name}")
    for name in names:
        folder = (args.out / name).resolve()
        folder.mkdir(parents=True)
        source = sources[name].resolve()
        base, dsn = map(Path, hr.prepare(str(source), str(folder / "base")))
        settings = waffle_settings(base, dsn)
        write_json(base.parent / "rules.json", settings)
        counts = hr.connection_counts(str(base))
        baseline = hr.drc(str(base))
        write_json(folder / "input.json", dict(board=name, suite="demo" if name in demos else "krt",
                   connections=counts["unconnected"], source_board_sha256=sha256(source),
                   stripped_board_sha256=sha256(base), waffle_inputs=settings))
        for engine in ("hyperroute", "v1", "v2"):
            try:
                result = run_arm(args, engine, base, dsn, folder, counts, baseline)
            except (Exception, SystemExit) as exc:
                result = {"status": "adapter_error", "detail": str(exc)}
            write_json(folder / (engine + "-score.json"), result)
            print(name, engine, result, flush=True)


if __name__ == "__main__":
    main()
