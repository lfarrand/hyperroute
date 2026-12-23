#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build the rule-fidelity corpus: copies of KiCad boards with net classes and custom rules
that the DSN alone can't carry, so a round trip shows whether every rule survives.

Usage:
  python3 tools/rule_corpus.py OUTDIR BOARD.kicad_pcb...     # prints the variant boards' paths
  python3 tools/rule_corpus.py OUTDIR --demos
  python3 tools/rule_corpus.py OUTDIR --sealed BOARD.kicad_pcb...   # the old, hard HV placement
  python3 tools/rule_corpus.py OUTDIR --stand-in [--power-widths MM,MM] [--hv-clearances MM,MM]
                                       [--unpinned]          # the synthetic high-voltage stand-in

Each variant BOARD-rules.kicad_pcb gets, in its project and custom rules:
  * a POWER class (kept if the board has one, else added for its busiest non-ground net) with
    a wide track, and a custom track_width minimum at that width: KiCad's DRC then flags any
    POWER track narrower than its class (neck-down included);
  * an HV class for two two-pad nets, with a custom clearance of HV_CLEARANCE_MM to every other
    class: KiCad's DRC flags any copper that comes closer. The DSN export carries neither
    custom rule; tools/kicad_roundtrip.py has to pass them to the router.
The originals are never modified. Net choice is deterministic. OUTDIR gets a corpus manifest
(corpus.json) marked synthetic, so `tools/bench.py --boards OUTDIR` labels the boards so.

Where the HV class lands (plan item 25). Two measures, and they are not the same thing:
  * a two-pad net's *room* is a pitch: the smallest centre-to-centre distance from one of its
    pads to a pad of any other net. It says whether the pad sits in a fine-pitch row. It is not
    a clearance check: a large pad close to a small one has less copper room than its pitch.
  * its *copper gap* is the smallest distance between the copper of one of its pads and the
    copper of a pad of any other net on a layer they share, measured on KiCad's own pad shapes
    (to GAP_STEP_NM). This is what a clearance is held against. Tracks, vias and pours are
    not measured: the boards are routed stripped of them.
The ordinary variants choose by room: the HV nets are the first two by name with at least
FINE_PITCH_MM of it, so the rule no longer lands on the pins of a fine-pitch part, where a
clearance in millimetres seals the pin in. A board with one such net gets one HV net; a board
with none gets its single roomiest net, so the rule is still exercised. Each variant's note
gives both figures. `--sealed` keeps the old choice (the first two by name, whatever their
room) as BOARD-rules-sealed: a deliberately hard case, not a layout anyone would draw.

`--stand-in` writes the SYNTHETIC high-voltage stand-in (docs/PLAN.md, decision 15) and its
corpus manifest: for each board of STAND_IN_BOARDS, a wide POWER class at each of
STAND_IN_WIDTHS_MM and an HV class at each of STAND_IN_CLEARANCES_MM, one factor per board, named
synthetic-BOARD-pwNN and synthetic-BOARD-hvNN, beside a control, synthetic-BOARD-base, which is
the demo unchanged. A board routed with its pours kept has -pours- in its name. The stand-in
chooses by copper gap: an HV step is made on a board only if a two-pad net there has at least
that much copper gap, and every HV step of a board uses the same nets (those with the gap of the
largest step the board has room for). A step no net has room for is not made, and the control's
note says so with the largest gap found: a high-voltage net would not be drawn closer to its
neighbours than its own clearance. `--power-widths` and `--hv-clearances` replace the working
figures of decision 15 (STAND_IN_WIDTHS_MM, STAND_IN_CLEARANCES_MM) without a code change; the
manifest's source line always names the figures used.

The stand-in boards are not committed: they are made from the demos KiCad installs. So that
the set can't change unnoticed when the demos do, STAND_IN_PINS holds the sha256 of each source
file as it was when the records were made, and `--stand-in` refuses to run on sources that
differ. `--unpinned` runs anyway and says so in the manifest's source line, which every record
of the run carries. These boards are not evidence about any real board, and every file, table
and record that shows them says synthetic.
"""
import hashlib
import json
import math
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

HV_CLEARANCE_MM = 1.5
POWER_WIDTH_MM = 0.8
# An HV net keeps at least this much room (see the module text): under it, the pad sits in a
# fine-pitch row and a clearance in millimetres leaves no way out of it.
FINE_PITCH_MM = 1.0
# The synthetic stand-in (decision 15): the corpus's own figures, then one wider and one higher.
STAND_IN_WIDTHS_MM = (POWER_WIDTH_MM, 1.6)
STAND_IN_CLEARANCES_MM = (HV_CLEARANCE_MM, 3.0)
# (demo board, keep its pours). StickHub is there twice: stripped of its pours like the others,
# and with its GND, +5V and +1V8 pours kept (synthetic-StickHub-pours-...).
STAND_IN_BOARDS = [("pic_programmer/pic_programmer", False), ("complex_hierarchy/complex_hierarchy", False),
                   ("interf_u/interf_u", False), ("stickhub/StickHub", False), ("stickhub/StickHub", True)]
RULES_SOURCE = ("SYNTHETIC: generated by tools/rule_corpus.py from KiCad boards, with POWER and HV custom "
                "rules added; not evidence about any real board")
STAND_IN_SOURCE = ("SYNTHETIC: generated by tools/rule_corpus.py --stand-in from KiCad's demo boards; "
                   "not evidence about any real board")
# The stand-in's sources as they were when its records were made: sha256 of each file under
# KiCad's demos folder (the kicad-demos package named). A board has no .kicad_dru unless listed.
STAND_IN_PINS = {
    "package": "kicad-demos 10.0.8",
    "files": {
        "pic_programmer/pic_programmer.kicad_pcb": "1ca70b620506818eb0227e2863bbd573d1fec1672072dc43d0dbe8475e69c8fb",
        "pic_programmer/pic_programmer.kicad_pro": "6030132b7fdb0cf9c00967e173359fb2aeb735b9b6e6ea392fcea84e14c787a3",
        "complex_hierarchy/complex_hierarchy.kicad_pcb": "49e8e21ede3c360a85b789d99adb78000042649c1113118ce3b24c05148c635c",
        "complex_hierarchy/complex_hierarchy.kicad_pro": "ea3ff5029aacd7a97536a96341fee71903f4ea2d369031508d5af2b49fec94e3",
        "interf_u/interf_u.kicad_pcb": "a740ce7fde77ab6af191e23ece21e57d36bb3c29325879248520dcd9ab47b57e",
        "interf_u/interf_u.kicad_pro": "b9908a96e6113e6e51f488482108dc87aa5d9bcd838f9e3345c85e0db09bffa9",
        "stickhub/StickHub.kicad_pcb": "cee5a90f8803791cc55498d2576ed1f3416060d37701a02d4ec2937073c76051",
        "stickhub/StickHub.kicad_pro": "6aab11fbfb87800e24865f043716eb881e06b7ba6f20aac97192098e6afbd1b7",
    },
}
# Copper gaps are measured exactly up to this far and to this step; beyond it a gap is given
# as a lower bound (the pads' bounding boxes), which is all a choice by clearance needs.
GAP_LIMIT_MM = 10.0
GAP_STEP_NM = 1000
DEMO_BOARDS = ["pic_programmer/pic_programmer", "interf_u/interf_u", "stickhub/StickHub",
               "complex_hierarchy/complex_hierarchy"]
GROUND = ("GND", "GNDA", "GNDD", "VSS", "AGND", "DGND", "/GND", "EARTH")


def is_ground(name):
    return name.upper().lstrip("/").split("/")[-1] in {g.lstrip("/") for g in GROUND}


def net_rooms(pads, nets):
    """{net: its room in mm} for the nets named: the smallest centre-to-centre distance from one
    of the net's pads to a pad of any other net (a pad with no net counts as another net).
    `pads` is [(net name, x mm, y mm)]. A net with no other pad on the board has infinite room."""
    out = {}
    for net in nets:
        own = [(x, y) for n, x, y in pads if n == net]
        room = float("inf")
        for n, x, y in pads:
            if n == net:
                continue
            for ox, oy in own:
                d = math.hypot(x - ox, y - oy)
                if d < room:
                    room = d
        out[net] = room
    return out


def box_gap_mm(a, b):
    """The distance between two boxes (x0, y0, x1, y1) in mm; 0 if they touch or overlap."""
    dx = max(a[0] - b[2], b[0] - a[2], 0.0)
    dy = max(a[1] - b[3], b[1] - a[3], 0.0)
    return math.hypot(dx, dy)


def pad_copper(pad):
    """{"net", "box" (mm), "layers" (its copper layers), "pad"} for a pcbnew pad."""
    box = pad.GetBoundingBox()
    return {"net": pad.GetNetname(), "pad": pad, "layers": frozenset(int(i) for i in pad.GetLayerSet().CuStack()),
            "box": (box.GetLeft() / 1e6, box.GetTop() / 1e6, box.GetRight() / 1e6, box.GetBottom() / 1e6)}


def board_copper(board):
    """pad_copper() for every pad of a loaded board that has copper."""
    out = [pad_copper(pad) for fp in board.GetFootprints() for pad in fp.Pads()]
    return [c for c in out if c["layers"]]


def copper_gap_mm(a, b, limit_mm=GAP_LIMIT_MM):
    """The smallest distance between the copper of two pads (pad_copper()) on a layer both have:
    infinite if they share none; exact to GAP_STEP_NM when under limit_mm (KiCad's own pad
    shapes, asked whether they come within a clearance of each other); otherwise a lower
    bound of at least limit_mm."""
    shared = sorted(a["layers"] & b["layers"])
    if not shared:
        return float("inf")
    low = box_gap_mm(a["box"], b["box"])  # never more than the real gap: the copper is inside its box
    if low >= limit_mm:
        return low
    limit = int(round(limit_mm * 1e6))
    best = limit
    for layer in shared:
        sa, sb = a["pad"].GetEffectiveShape(layer), b["pad"].GetEffectiveShape(layer)
        if not sa.Collide(sb, best):
            continue  # on this layer they are at least `best` apart
        lo, hi = int(low * 1e6), best  # not within lo (or lo is 0); within hi
        if lo == 0 and sa.Collide(sb, 0):
            return 0.0
        while hi - lo > GAP_STEP_NM:
            mid = (lo + hi) // 2
            if sa.Collide(sb, mid):
                hi = mid
            else:
                lo = mid
        best = lo
    return best / 1e6


def net_gaps(copper, nets, limit_mm=GAP_LIMIT_MM, gap=copper_gap_mm):
    """{net: its copper gap in mm} for the nets named: the smallest copper_gap_mm from one of
    the net's pads to a pad of any other net (a pad with no net counts as another net). A net
    with no other pad's copper on its layers has an infinite gap."""
    out = {}
    for net in nets:
        own = [c for c in copper if c["net"] == net]
        best = float("inf")
        for other in copper:
            if other["net"] == net:
                continue
            for mine in own:
                if box_gap_mm(mine["box"], other["box"]) >= best:
                    continue  # can't be closer than the closest found
                best = min(best, gap(mine, other, limit_mm))
        out[net] = best
    return out


def stand_in_hv_nets(pad_counts, power_patterns, gaps, clearances, exclude=()):
    """(hv nets, the clearance steps to make) for a stand-in board: the nets choose_nets gives
    by copper gap for the largest step some two-pad net has the gap for, and the steps up to
    it. ([], []) when no net has the gap of even the smallest step."""
    for step in sorted(clearances, reverse=True):
        _, nets = choose_nets(pad_counts, power_patterns, gaps, step, exclude)
        if nets and all(gaps.get(n, 0.0) >= step for n in nets):
            return nets, [c for c in clearances if c <= step]
    return [], []


def choose_nets(pad_counts, power_patterns, rooms=None, min_room_mm=FINE_PITCH_MM, exclude=()):
    """(power_net or None, [hv nets]) from {net: pad count}. A board with POWER patterns keeps
    them; otherwise the busiest non-ground net becomes POWER. HV gets two two-pad nets that
    aren't power: with `rooms` ({net: mm}, from net_rooms), the first two by name with at least
    min_room_mm of room (one, if only one has it; the single roomiest, if none has); without, the
    first two by name (the old placement, kept as the sealed case). Nets in `exclude` (the nets
    of kept pours, which the router leaves alone) take neither class."""
    names = sorted(n for n in pad_counts if n and n not in exclude)
    power = None
    if not power_patterns:
        candidates = [n for n in names if not is_ground(n) and pad_counts[n] >= 3]
        if candidates:
            power = max(candidates, key=lambda n: (pad_counts[n], n))
    taken = set(power_patterns) | ({power} if power else set())
    two = [n for n in names if pad_counts[n] == 2 and n not in taken and not is_ground(n)]
    if rooms is None:
        return power, two[:2]
    roomy = [n for n in two if rooms.get(n, 0.0) >= min_room_mm]
    if not roomy:  # keep the rule exercised: the one net with the most room
        roomy = sorted(two, key=lambda n: (-rooms.get(n, 0.0), n))[:1]
    return power, roomy[:2]


def make_project(pro, power_net, hv_nets, power_width_mm=POWER_WIDTH_MM, hv=True):
    """Return the project dict with POWER and HV classes and their patterns. power_width_mm
    None leaves the board's classes as they are (no POWER class); hv False adds no HV class."""
    ns = pro.setdefault("net_settings", {})
    classes = ns.setdefault("classes", [])
    default = next((c for c in classes if c.get("name") == "Default"), None) or {
        "name": "Default", "clearance": 0.2, "track_width": 0.25, "via_diameter": 0.8, "via_drill": 0.4}
    patterns = ns.setdefault("netclass_patterns", [])
    by_name = {c.get("name"): c for c in classes}
    if power_width_mm is not None:
        if "POWER" not in by_name:
            classes.append(dict(default, name="POWER", track_width=power_width_mm, priority=0))
        else:
            by_name["POWER"]["track_width"] = max(by_name["POWER"].get("track_width", 0), power_width_mm)
        if power_net:
            patterns.append({"netclass": "POWER", "pattern": power_net})
    if hv:
        classes.append(dict(default, name="HV", priority=0))
        for n in hv_nets:
            patterns.append({"netclass": "HV", "pattern": n})
    return pro


def dru_text(hv_clearance_mm=HV_CLEARANCE_MM, power_width_mm=POWER_WIDTH_MM):
    """The custom rules; a value of None leaves that rule out."""
    text = "(version 1)\n"
    if hv_clearance_mm is not None:
        text += ("(rule \"HV clearance\"\n"
                 "  (condition \"A.NetClass == 'HV' && B.NetClass != 'HV'\")\n"
                 "  (constraint clearance (min %gmm)))\n") % hv_clearance_mm
    if power_width_mm is not None:
        text += ("(rule \"POWER width\"\n"
                 "  (condition \"A.NetClass == 'POWER'\")\n"
                 "  (constraint track_width (min %gmm)))\n") % power_width_mm
    return text


def board_pads(board):
    """[(net name, x mm, y mm)] for every pad of a loaded board."""
    out = []
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            pos = pad.GetPosition()
            out.append((pad.GetNetname(), pos.x / 1e6, pos.y / 1e6))
    return out


def pad_counts(pads):
    counts = {}
    for name, _, _ in pads:
        if name:
            counts[name] = counts.get(name, 0) + 1
    return counts


def pour_nets(board):
    """The nets of the board's copper pours (zones that aren't rule areas), sorted."""
    return sorted({z.GetNetname() for z in board.Zones() if not z.GetIsRuleArea() and z.GetNetname()})


def make_variant(board_path, outdir, pcbnew=None, suffix="-rules", sealed=False, min_room_mm=FINE_PITCH_MM,
                 power_width_mm=POWER_WIDTH_MM, hv_clearance_mm=HV_CLEARANCE_MM, keep_pours=False, name=None,
                 hv_nets=None, gap_limit_mm=GAP_LIMIT_MM, reader=None):
    """Write the variant; return (path, {"power": net, "hv": [nets], "hv_room_mm": [mm],
    "hv_gap_mm": [mm]}): each HV net's room (a pitch) and copper gap (see the module text).
    sealed: the old HV placement (first two by name). power_width_mm or hv_clearance_mm None
    leaves that class and its rule out. keep_pours: the board will be routed with its pours
    kept, so their nets take neither class. name: the variant's file stem (default: the
    board's, plus suffix). hv_nets: the HV nets, chosen by the caller (the stand-in).
    gap_limit_mm: how far copper gaps are measured exactly (see copper_gap_mm)."""
    use_noswig = False
    if pcbnew is None:
        import kicad_roundtrip as kr
        if kr.use_no_swig(reader):
            use_noswig = True
        else:
            pcbnew = kr._pcbnew()
    stem = name or os.path.splitext(os.path.basename(board_path))[0] + suffix
    os.makedirs(outdir, exist_ok=True)
    dst = os.path.join(outdir, stem + ".kicad_pcb")
    shutil.copyfile(board_path, dst)
    src_pro = os.path.splitext(board_path)[0] + ".kicad_pro"
    pro = {}
    if os.path.exists(src_pro):
        with open(src_pro, encoding="utf-8") as f:
            pro = json.load(f)
    ns = pro.get("net_settings", {})
    power_patterns = [p["pattern"] for p in ns.get("netclass_patterns", []) if p.get("netclass") == "POWER"]
    if use_noswig:
        noswig = kr._noswig()
        pads, board_pours, copper = noswig.rule_corpus_info(board_path)
        exclude = board_pours if keep_pours else []
    else:
        board = pcbnew.LoadBoard(board_path)
        pads = board_pads(board)
        exclude = pour_nets(board) if keep_pours else []
    counts = pad_counts(pads)
    two = [n for n in counts if counts[n] == 2]
    rooms = net_rooms(pads, two)
    power, hv = choose_nets(counts, power_patterns, None if sealed else rooms, min_room_mm, exclude)
    if hv_nets is not None:
        hv = list(hv_nets)
    if power_width_mm is None:
        power = None
    if hv_clearance_mm is None:
        hv = []
    with open(os.path.splitext(dst)[0] + ".kicad_pro", "w", encoding="utf-8") as f:
        json.dump(make_project(pro, power, hv, power_width_mm, hv_clearance_mm is not None), f, indent=2)
    with open(os.path.splitext(dst)[0] + ".kicad_dru", "w", encoding="utf-8") as f:
        f.write(dru_text(hv_clearance_mm, power_width_mm))
    chosen = {"power": power or (power_patterns if power_width_mm is not None else []), "hv": hv}
    if hv:
        if use_noswig:
            gaps = net_gaps(copper, hv, gap_limit_mm, gap=noswig.pad_copper_gap_mm)
        else:
            gaps = net_gaps(board_copper(board), hv, gap_limit_mm)
        chosen["hv_room_mm"] = [round(rooms[n], 3) for n in hv]
        chosen["hv_gap_mm"] = [round(gaps[n], 3) for n in hv]
    return dst, chosen


def demo_root():
    import bench
    roots = [os.path.dirname(os.path.dirname(p)) for p in bench.demo_boards()[:1]]
    return roots[0] if roots else None


def demo_paths(names=None):
    root = demo_root()
    if not root:
        return []
    return [os.path.join(root, d + ".kicad_pcb") for d in (names or DEMO_BOARDS)
            if os.path.exists(os.path.join(root, d + ".kicad_pcb"))]


def stand_in_name(stem, kind, value_mm=None, keep_pours=False):
    """synthetic-StickHub-hv30 for (StickHub, hv, 3.0): the value in tenths of a millimetre.
    A board routed with its pours kept says so (synthetic-StickHub-pours-hv30); kind "base" is
    the control and takes no value."""
    return "synthetic-%s%s-%s%s" % (stem, "-pours" if keep_pours else "", kind,
                                    "" if value_mm is None else "%02d" % round(value_mm * 10))


def hv_text(chosen):
    """"/A (pitch room 5 mm, copper gap 3.4 mm), /B (...)", or "no net"."""
    hv = chosen.get("hv") or []
    rooms, gaps = chosen.get("hv_room_mm") or [], chosen.get("hv_gap_mm") or []
    if len(rooms) != len(hv) or len(gaps) != len(hv):
        return ", ".join(hv) or "no net"
    return ", ".join("%s (pitch room %g mm, copper gap %g mm)" % t for t in zip(hv, rooms, gaps)) or "no net"


def variant_note(chosen):
    """A manifest note for a rule-corpus variant: which nets got the POWER and HV classes, and
    how much room each HV net has."""
    power = chosen.get("power") or []
    power = power if isinstance(power, list) else [power]
    return "POWER on %s; HV on %s" % (", ".join(power) or "no net", hv_text(chosen))


def file_sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def pin_differences(root, pins=None):
    """What differs between the demos under root and STAND_IN_PINS: [text], empty if nothing.
    A pinned file that is missing, one whose content changed, and a rule file a pinned board
    has gained all count: each changes what the stand-in is made from."""
    pins = STAND_IN_PINS["files"] if pins is None else pins
    out = []
    for rel in sorted(pins):
        path = os.path.join(root, rel)
        if not os.path.exists(path):
            out.append("%s is missing" % rel)
        elif file_sha256(path) != pins[rel]:
            out.append("%s has changed" % rel)
    for rel in sorted(r for r in pins if r.endswith(".kicad_pcb")):
        for ext in (".kicad_pro", ".kicad_dru"):
            extra = os.path.splitext(rel)[0] + ext
            if extra not in pins and os.path.exists(os.path.join(root, extra)):
                out.append("%s is new" % extra)
    return out


def stand_in_source(widths, clearances, differences=()):
    """The manifest's source line for a stand-in set: the figures used, and whether its sources
    are the pinned ones."""
    text = "%s; POWER %s mm, HV %s mm" % (STAND_IN_SOURCE, ", ".join("%g" % w for w in widths),
                                         ", ".join("%g" % c for c in clearances))
    if differences:
        text += "; UNPINNED: %d source file(s) differ from %s, which the records before it were made from (%s)" % (
            len(differences), STAND_IN_PINS["package"], "; ".join(differences))
    return text


def write_manifest(outdir, source, notes):
    """(Re)write OUTDIR's corpus manifest, marked synthetic, keeping what an earlier one set
    (kept pours, other boards' notes). Every board the generator writes is synthetic, so a run
    of `bench.py --boards OUTDIR` and its record say so (review of #30)."""
    import corpus
    corpus.write(outdir, corpus.build(outdir, synthetic=True, source=source, notes=notes, old=corpus.load(outdir)))


def copy_control(board_path, outdir, name):
    """The board and its project as they are, under the stand-in's name: the control the
    variants are read against. Returns the copy's path."""
    os.makedirs(outdir, exist_ok=True)
    dst = os.path.join(outdir, name + ".kicad_pcb")
    shutil.copyfile(board_path, dst)
    for ext in (".kicad_pro", ".kicad_dru"):
        src, out = os.path.splitext(board_path)[0] + ext, os.path.splitext(dst)[0] + ext
        if os.path.exists(src):
            shutil.copyfile(src, out)
        elif os.path.exists(out):  # left by an earlier run: the control must carry today's rules only
            os.remove(out)
    return dst


def _drop_stale_variants(outdir, stems, made):
    """Remove the stand-in variants of the boards `stems` that an earlier run left in outdir and
    this one did not make (other figures, or a step there is no longer room for): the manifest
    lists every board in the folder, so a leftover would be benchmarked as part of this set.
    Only files named as stand_in_name() names them are touched."""
    if not os.path.isdir(outdir):
        return
    names = "|".join(re.escape(s) for s in stems)
    ours = re.compile(r"^(synthetic-(?:%s)(?:-pours)?-(?:base|pw\d+|hv\d+))\.kicad_(?:pcb|pro|dru)$" % names)
    for f in sorted(os.listdir(outdir)):
        m = ours.match(f)
        if m and m.group(1) not in made:
            os.remove(os.path.join(outdir, f))


def stand_in(outdir, boards, pcbnew=None, widths=STAND_IN_WIDTHS_MM, clearances=STAND_IN_CLEARANCES_MM,
             source=None, reader=None):
    """Write the synthetic stand-in set for `boards` ([(path, keep pours)]) and its manifest.
    Returns [(path, chosen nets)]. An HV step is made only where a two-pad net has that much
    copper gap, on the same nets for every step of a board (stand_in_hv_nets); a step that is
    not made is said so in the control's note. Variants of these boards that an earlier run
    left in outdir and this one does not make are removed. Gaps are measured exactly at least as
    far as the largest clearance asked for."""
    import corpus
    for kind, values in (("pw", widths), ("hv", clearances)):
        tags = [stand_in_name("", kind, v) for v in values]
        if len(set(tags)) != len(tags):  # the boards are named by the figure in tenths of a millimetre
            raise ValueError("two figures of %s give boards the same name (names carry tenths of a millimetre)"
                             % ", ".join("%g" % v for v in values))
    use_noswig = False
    if pcbnew is None:
        import kicad_roundtrip as kr
        if kr.use_no_swig(reader):
            use_noswig = True
        else:
            pcbnew = kr._pcbnew()
    gap_limit = max([GAP_LIMIT_MM] + list(clearances))  # a gap past the limit is only a lower bound
    made, keep, notes = [], [], {}
    for path, keep_pours in boards:
        stem = os.path.splitext(os.path.basename(path))[0]
        if use_noswig:
            noswig = kr._noswig()
            pads_list, board_pours, copper = noswig.rule_corpus_info(path)
            counts = pad_counts(pads_list)
            exclude = board_pours if keep_pours else []
        else:
            board = pcbnew.LoadBoard(path)
            counts = pad_counts(board_pads(board))
            exclude = pour_nets(board) if keep_pours else []
        pro_path, patterns = os.path.splitext(path)[0] + ".kicad_pro", []
        if os.path.exists(pro_path):
            with open(pro_path, encoding="utf-8") as f:
                patterns = [p["pattern"] for p in json.load(f).get("net_settings", {}).get("netclass_patterns", [])
                            if p.get("netclass") == "POWER"]
        two = sorted(n for n in counts if counts[n] == 2)
        if use_noswig:
            gaps = net_gaps(copper, two, gap_limit, gap=noswig.pad_copper_gap_mm)
        else:
            gaps = net_gaps(board_copper(board), two, gap_limit)
        hv_nets, hv_steps = stand_in_hv_nets(counts, patterns, gaps, clearances, exclude)
        base = stand_in_name(stem, "base", keep_pours=keep_pours)
        made.append((copy_control(path, outdir, base), {"power": [], "hv": []}))
        notes[base] = "control: the demo board and its rules unchanged (sha256 %s)" % file_sha256(path)
        left_out = [c for c in clearances if c not in hv_steps]
        if left_out:
            # the candidates are choose_nets': two pads, not ground, not POWER, not a kept pour's
            _, widest = choose_nets(counts, patterns, gaps, float("inf"), exclude)
            notes[base] += "; no HV variant at %s mm: %s" % (
                ", ".join("%g" % c for c in left_out),
                "the most copper gap a two-pad net has is %g mm" % round(gaps[widest[0]], 3) if widest
                else "the board has no two-pad net to give the class to")
        if keep_pours:
            keep.append(base)
        steps = [("pw", w, {"power_width_mm": w, "hv_clearance_mm": None}) for w in widths] + \
                [("hv", c, {"power_width_mm": None, "hv_clearance_mm": c, "hv_nets": hv_nets,
                            "gap_limit_mm": gap_limit}) for c in clearances]
        for kind, value, args in steps:
            name = stand_in_name(stem, kind, value, keep_pours)
            if kind == "hv" and value not in hv_steps:
                continue
            made.append(make_variant(path, outdir, pcbnew=pcbnew, name=name, keep_pours=keep_pours, reader=reader,
                                     **args))
            chosen = made[-1][1]
            if kind == "pw":
                power = chosen["power"] if isinstance(chosen["power"], list) else [chosen["power"]]
                notes[name] = "POWER (%g mm) on %s" % (value, ", ".join(power) or "no net")
            else:
                notes[name] = "HV (%g mm) on %s" % (value, hv_text(chosen))
            if keep_pours:
                keep.append(name)
    _drop_stale_variants(outdir, {os.path.splitext(os.path.basename(p))[0] for p, _ in boards},
                         {os.path.splitext(os.path.basename(p))[0] for p, _ in made})
    corpus.write(outdir, corpus.build(outdir, synthetic=True, source=source or stand_in_source(widths, clearances),
                                      keep_pours=keep, notes=notes))
    return made


def parse_mm_list(text):
    """"0.8,1.6" -> (0.8, 1.6): positive, increasing figures in mm. Raises ValueError."""
    values = tuple(float(v) for v in text.split(","))
    if not values or any(not (v > 0 and math.isfinite(v)) for v in values) or list(values) != sorted(set(values)):
        raise ValueError("expected positive, increasing figures in mm, e.g. 0.8,1.6: %r" % text)
    return values


def stand_in_main(outdir, options, reader=None):
    """`OUTDIR --stand-in [options]`: 0 done, 1 sources not found or not the pinned ones, 64 usage."""
    widths, clearances, unpinned = STAND_IN_WIDTHS_MM, STAND_IN_CLEARANCES_MM, False
    options = list(options)
    try:
        while options:
            opt = options.pop(0)
            if opt == "--unpinned":
                unpinned = True
            elif opt == "--power-widths":
                widths = parse_mm_list(options.pop(0))
            elif opt == "--hv-clearances":
                clearances = parse_mm_list(options.pop(0))
            else:
                raise ValueError("unknown option %s" % opt)
    except (ValueError, IndexError) as e:
        print("--stand-in: %s" % (e if isinstance(e, ValueError) else "an option needs a value"), file=sys.stderr)
        return 64
    boards = [(p, keep) for (d, keep) in STAND_IN_BOARDS for p in demo_paths([d])]
    if len(boards) != len(STAND_IN_BOARDS):
        print("the KiCad demos the stand-in is made from were not found", file=sys.stderr)
        return 1
    differences = pin_differences(demo_root())
    if differences and not unpinned:
        print("the KiCad demos here are not the ones the stand-in's records were made from (%s):\n  %s\n"
              "A set made from them is a different set. Pass --unpinned to make it anyway (its manifest "
              "and records will say so), and record it as a new series or update STAND_IN_PINS."
              % (STAND_IN_PINS["package"], "\n  ".join(differences)), file=sys.stderr)
        return 1
    try:
        made = stand_in(outdir, boards, widths=widths, clearances=clearances,
                        source=stand_in_source(widths, clearances, differences), reader=reader)
    except ValueError as e:
        print("--stand-in: %s" % e, file=sys.stderr)
        return 64
    for path, chosen in made:
        print(path)
        print("  %s" % json.dumps(chosen), file=sys.stderr)
    return 0


def main(argv):
    args = [argv[0]]
    no_swig = False
    for tok in argv[1:]:
        if tok == "--no-swig":
            no_swig = True
        else:
            args.append(tok)
    reader = None
    if no_swig:
        import kicad_roundtrip as kr
        reader = kr.BoardReader(True)
    argv = args
    if len(argv) < 3 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0 if len(argv) > 1 and argv[1] in ("-h", "--help") else 64
    outdir = argv[1]
    rest = argv[2:]
    if rest[0] == "--stand-in":
        return stand_in_main(outdir, rest[1:], reader=reader)
    sealed = rest[:1] == ["--sealed"]
    if sealed:
        rest = rest[1:]
    boards = demo_paths() if rest == ["--demos"] else rest
    if not boards:
        print("no boards found", file=sys.stderr)
        return 1
    notes = {}
    for b in boards:
        path, chosen = make_variant(b, outdir, sealed=sealed, suffix="-rules-sealed" if sealed else "-rules",
                                    reader=reader)
        notes[os.path.splitext(os.path.basename(path))[0]] = variant_note(chosen)
        print(path)
        print("  %s" % json.dumps(chosen), file=sys.stderr)
    write_manifest(outdir, RULES_SOURCE, notes)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
