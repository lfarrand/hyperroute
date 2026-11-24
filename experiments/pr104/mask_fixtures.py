#!/usr/bin/env python3
"""PR #104 evidence: KiCad 10's own solder-mask-bridge verdicts for a footprint mask graphic
that exposes no net before routing (StickHub's LOGO1-4 under U1), with copper placed by hand.

Each case is a small synthetic board. Nothing is routed: KiCad's DRC alone judges the copper.
  mask_fixtures.py OUTDIR  -> prints one JSON line per case and writes OUTDIR/fixtures.json"""
import json
import os
import subprocess
import sys

NETS = ["", "A", "B", "C"]
SQ1 = (98.0, 96.0, 102.0, 100.0)   # LOGO1 aperture, B.Mask, no net
SQ2 = (102.0, 96.0, 106.0, 100.0)  # LOGO2 aperture, abutting LOGO1 on x = 102


def board(body, tent=True, min_w=0.1, mask_to_cu=0.0):
    """(board text, mask-to-copper clearance in mm). That clearance lives in the project file."""
    nets = "\n".join('\t(net %d "%s")' % (i, n) for i, n in enumerate(NETS))
    t = "yes" if tent else "no"
    return f"""(kicad_pcb
\t(version 20260206)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6) (legacy_teardrops no))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(1 "F.Mask" user)
\t\t(3 "B.Mask" user)
\t\t(13 "F.Paste" user)
\t\t(15 "B.Paste" user)
\t\t(5 "F.SilkS" user "F.Silkscreen")
\t\t(7 "B.SilkS" user "B.Silkscreen")
\t\t(25 "Edge.Cuts" user)
\t)
\t(setup
\t\t(pad_to_mask_clearance 0)
\t\t(solder_mask_min_width {min_w})
\t\t(allow_soldermask_bridges_in_footprints no)
\t\t(tenting (front {t}) (back {t}))
\t)
{nets}
\t(gr_rect (start 90 90) (end 114 106)
\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")
\t\t(uuid "e0000000-0000-4000-8000-000000000001"))
{body}
)
""", mask_to_cu


_uid = [100]


def uid():
    _uid[0] += 1
    return "e0000000-0000-4000-8000-%012d" % _uid[0]


def logo(ref, sq=None, layer="B.Mask", ring=None):
    """A footprint with no pads and one mask graphic: a filled square, or an unfilled ring."""
    side = "B.Cu" if layer.startswith("B") else "F.Cu"
    if ring:
        cx, cy, r = ring
        g = (f'\t\t(fp_circle (center 0 0) (end {r} 0) (stroke (width 0.15) (type solid)) (fill no) '
             f'(layer "{layer}") (uuid "{uid()}"))')
        x, y = cx, cy
    else:
        x0, y0, x1, y1 = sq
        x, y = (x0 + x1) / 2, (y0 + y1) / 2
        hw, hh = (x1 - x0) / 2, (y1 - y0) / 2
        g = (f'\t\t(fp_poly (pts (xy {-hw} {-hh}) (xy {hw} {-hh}) (xy {hw} {hh}) (xy {-hw} {hh})) '
             f'(stroke (width 0) (type solid)) (fill yes) (layer "{layer}") (uuid "{uid()}"))')
    return f"""\t(footprint "Synthetic:Logo" (layer "{side}") (at {x} {y})
\t\t(uuid "{uid()}")
\t\t(property "Reference" "{ref}" (at 0 0 0) (layer "{side[0]}.Fab") (hide yes) (uuid "{uid()}")
\t\t\t(effects (font (size 1 1) (thickness 0.15))))
\t\t(attr board_only exclude_from_pos_files exclude_from_bom)
{g}
\t)"""


def track(x0, y0, x1, y1, net, layer="B.Cu", w=0.2):
    return (f'\t(segment (start {x0} {y0}) (end {x1} {y1}) (width {w}) (layer "{layer}") (net {net}) '
            f'(uuid "{uid()}"))')


def via(x, y, net, size=0.6, drill=0.3):
    return f'\t(via (at {x} {y}) (size {size}) (drill {drill}) (layers "F.Cu" "B.Cu") (net {net}) (uuid "{uid()}"))'


def pad_fp(ref, x, y, net, side="B"):
    return f"""\t(footprint "Synthetic:Pad" (layer "{side}.Cu") (at {x} {y})
\t\t(uuid "{uid()}")
\t\t(property "Reference" "{ref}" (at 0 -1 0) (layer "{side}.Fab") (hide yes) (uuid "{uid()}")
\t\t\t(effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "{side}.Cu" "{side}.Mask") (net {net} "{NETS[net]}")
\t\t\t(uuid "{uid()}"))
\t)"""


def cases():
    L1, L2 = logo("LOGO1", SQ1), logo("LOGO2", SQ2)
    yield "one_net_track", board("\n".join([L1, track(96, 97, 108, 97, 1)]))
    yield "one_net_two_tracks", board("\n".join([L1, track(96, 97, 108, 97, 1), track(96, 99, 108, 99, 1)]))
    yield "two_nets_same_aperture", board("\n".join([L1, track(96, 97, 101, 97, 1), track(96, 99, 101, 99, 2)]))
    yield "three_nets_same_aperture", board("\n".join([L1, track(96, 97, 101, 97, 1), track(96, 98, 101, 98, 2),
                                                        track(96, 99, 101, 99, 3)]))
    yield "two_nets_abutting_apertures", board("\n".join([L1, L2, track(99, 94, 99, 102, 1),
                                                           track(105, 94, 105, 102, 2)]))
    yield "two_nets_one_crosses_both_apertures", board("\n".join([L1, L2, track(96, 97, 108, 97, 1),
                                                                   track(105, 94, 105, 102, 2)]))
    yield "tented_via_a_plus_track_b", board("\n".join([L1, via(99, 98, 1), track(96, 97, 101, 97, 2)]))
    yield "tented_via_a_only", board("\n".join([L1, via(99, 98, 1)]))
    # A via whose copper stops 0.05 mm short of the aperture (centre 0.35 mm out, radius 0.3).
    yield "tented_via_a_near_plus_track_b", board("\n".join([L1, via(97.65, 98, 1), track(99, 94, 99, 102, 2)]))
    yield "untented_via_a_near_plus_track_b", board("\n".join([L1, via(97.65, 98, 1), track(99, 94, 99, 102, 2)]),
                                                     tent=False)
    yield "untented_via_a_far_plus_track_b", board("\n".join([L1, via(97.5, 98, 1), track(99, 94, 99, 102, 2)]),
                                                    tent=False, min_w=0.1)
    yield "front_aperture_back_tracks_two_nets", board("\n".join([logo("LOGOF", SQ1, layer="F.Mask"),
                                                                   track(96, 97, 101, 97, 1),
                                                                   track(96, 99, 101, 99, 2)]))
    yield "back_aperture_front_tracks_two_nets", board("\n".join([L1, track(96, 97, 101, 97, 1, layer="F.Cu"),
                                                                   track(96, 99, 101, 99, 2, layer="F.Cu")]))
    # Pad edge 0.05 mm from the aperture (inside the 0.1 mm web), not touching it.
    yield "pad_a_within_web_plus_track_b", board("\n".join([L1, pad_fp("P1", 97.45, 98, 1),
                                                             track(99, 94, 99, 102, 2)]))
    yield "pad_a_beyond_web_plus_track_b", board("\n".join([L1, pad_fp("P1", 97.3, 98, 1),
                                                             track(99, 94, 99, 102, 2)]))
    yield "pad_a_within_web_plus_track_a", board("\n".join([L1, pad_fp("P1", 97.45, 98, 1),
                                                             track(99, 94, 99, 102, 1)]))
    # Track edge 0.005 mm from the aperture with zero mask-to-copper clearance; then 0.05 mm
    # clearance, which makes it touch.
    yield "track_b_5um_short_zero_clearance", board("\n".join([L1, track(96, 97, 101, 97, 1),
                                                               track(97.895, 94, 97.895, 102, 2)]))
    yield "track_b_5um_short_50um_clearance", board("\n".join([L1, track(96, 97, 101, 97, 1),
                                                               track(97.895, 94, 97.895, 102, 2)]), mask_to_cu=0.05)
    ring = logo("LOGOR", ring=(100, 98, 1.5))
    yield "ring_two_nets_inside_not_touching", board("\n".join([ring, track(99.5, 97.5, 100.5, 97.5, 1),
                                                                 track(99.5, 98.5, 100.5, 98.5, 2)]))
    yield "ring_two_nets_crossing_stroke", board("\n".join([ring, track(96, 97.5, 100, 97.5, 1),
                                                             track(96, 98.5, 100, 98.5, 2)]))


def main(outdir):
    os.makedirs(outdir, exist_ok=True)
    results = []
    for name, (text, mask_to_cu) in cases():
        path = os.path.join(outdir, name + ".kicad_pcb")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        if mask_to_cu:
            pro = {"board": {"design_settings": {"rules": {"solder_mask_to_copper_clearance": mask_to_cu}}},
                   "meta": {"filename": name + ".kicad_pro", "version": 3}}
            with open(os.path.join(outdir, name + ".kicad_pro"), "w", encoding="utf-8") as f:
                json.dump(pro, f)
        rep = os.path.join(outdir, name + ".drc.json")
        p = subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all", "--output", rep, path],
                           capture_output=True, text=True)
        if p.returncode != 0 or not os.path.exists(rep):
            results.append({"case": name, "error": p.stderr[-500:]})
            print(json.dumps(results[-1]))
            continue
        data = json.load(open(rep))
        bridges = [v for v in data.get("violations", []) if v["type"] == "solder_mask_bridge"]
        other = sorted({v["type"] for v in data.get("violations", [])} - {"solder_mask_bridge"})
        row = {"case": name, "solder_mask_bridge": len(bridges),
               "bridge_items": [[i.get("description", "") for i in v.get("items", [])] for v in bridges],
               "other_types": other}
        results.append(row)
        print(json.dumps({k: row[k] for k in ("case", "solder_mask_bridge", "other_types")}))
    json.dump(results, open(os.path.join(outdir, "fixtures.json"), "w"), indent=2)
    return 0 if all("error" not in r for r in results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
