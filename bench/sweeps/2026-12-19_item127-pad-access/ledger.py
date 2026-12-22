"""Rebuild the open connections from the saved KiCad boards and reports."""
from collections import Counter
import sys

import pcbnew

from inputs import HERE, load

sys.path.insert(0, str(HERE.parents[2] / "tools"))
import gap_report as gap
import kicad_roundtrip as rt


def reasons(report):
    """Keep grid evidence separate from the later exact geometry test."""
    result = {}
    for detail in report["unrouted_details"]:
        for text in detail["reasons"]:
            why, pins = text.rsplit(": ", 1)
            if why.startswith("no legal grid terminal"):
                kind = "no terminal"
            elif why.startswith("boxed in:"):
                kind = "static"
            elif why == "no room left by other nets' routing":
                kind = "no room"
            else:
                raise ValueError(text)
            for pin in pins.split():
                key = (rt.plain_net_name(detail["net"]), pin)
                if key in result:
                    raise ValueError(f"Duplicate reason for {key}")
                result[key] = (kind, detail["net"])
    return result


def ledger(folder, result, bench, old):
    name = result["board"]
    dsn = (folder / f"{name}.dsn").read_text(encoding="utf-8")
    drc = load(folder / f"{name}.routed.drc.json")
    report = load(folder / f"{name}.route.json")
    if (drc["kicad_version"] != "10.0.9" or report["nets_skipped"] or report["used_fab_floor_escalation"]
            or Counter(map(rt.violation_signature, drc["violations"])) != Counter(bench["drc"]["signatures"])):
        raise ValueError(f"{name} unsupported run or DRC mismatch")
    why = reasons(report)
    if old is not None:
        report["unrouted_details"] = old["router"]["unrouted_details"]
    else:
        # The default report names each pad but has no conflict cell counts.
        for detail in report["unrouted_details"]:
            detail["explain"] = [dict(pad=pin, kind=kind) for (_, pin), (kind, net) in why.items()
                                 if net == detail["net"]]
    board = pcbnew.LoadBoard(str(folder / f"{name}.routed.kicad_pcb"))
    pads, tight, off = gap.pad_evidence(pcbnew, board, report, gap.track_space(dsn), dsn)
    attributes = {pcbnew.PAD_ATTRIB_SMD: "SMD", pcbnew.PAD_ATTRIB_PTH: "PTH",
                  pcbnew.PAD_ATTRIB_CONN: "connector", pcbnew.PAD_ATTRIB_NPTH: "NPTH"}
    kinds = {pads[p.m_Uuid.AsString()][0]: attributes[p.GetAttribute()]
             for fp in board.GetFootprints() for p in fp.Pads() if p.m_Uuid.AsString() in pads}
    counts = rt.count_without_off_board(board, off, per_net=True)
    data = gap.reconcile(report, drc["unconnected_items"], pads, tight, counts["unconnected_all"],
                         counts["unconnected"], excluded_by_net=counts["excluded_by_net"],
                         stripped_pour_nets=gap._bench_row_pour_nets(bench))
    rows = []
    for i, row in enumerate(data["connections"], 1):
        if row["cause"] == "off-board":
            continue
        indices = [row["explanation"]] if "explanation" in row else row.get("explanations", [])
        pins = [data["explanations"][j]["pad"] for j in indices]
        net = row["net"]
        cause, how = row["cause"], row["how"]
        if old is None and len(pins) == 1 and why[net, pins[0]][0] == "no room":
            # Pitch is a hypothesis. Do not manufacture forward or reverse blocker counts.
            pitch = tight.get((net, pins[0]))
            if pitch is not None:
                cause, how = ("fine-pitch" if pitch else "congestion"), "inferred"
        rows.append(dict(board=name, edge=i, net=net, cause=cause, how=how, match=row["match"],
                         stripped=row["stripped_pour_net"], pins=pins,
                         endpoints=" <-> ".join(x["description"] for x in row["endpoints"])))
    if (data["additional_on_board_connections"] or len(rows) != result["connections"] - result["routed"]
            or len(rows) != counts["unconnected"] or len(drc["unconnected_items"]) != counts["unconnected_all"]
            or Counter(x["net"] for x in data["connections"]) != Counter(result["open_by_net"])):
        raise ValueError(f"{name} KiCad count or net mismatch, {counts['unconnected']} vs {len(rows)}")
    if set(why) != {(x["net"], x["pad"]) for x in data["explanations"]} or why.keys() - kinds.keys():
        raise ValueError(f"{name} pad identity mismatch, {why.keys() - kinds.keys()}")
    return rows, why, kinds
