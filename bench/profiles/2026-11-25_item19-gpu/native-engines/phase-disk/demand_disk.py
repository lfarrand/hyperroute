# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use demand from the preceding matching window to forecast exact via disk maxima on Metal."""
import argparse
import json
from pathlib import Path
import shutil
from zipfile import ZipFile

from handoff_budget import source_windows
from mode_coverage import checked_windows
from window_modes import prepare as record_modes
from instrument import change


def pairs(rows, reference):
    prior = {}
    samples = {}
    for row, (_, trace) in zip(rows, reference, strict=True):
        family = row["family"]
        if family not in ("negotiation", "second chance"):
            continue
        key = (family, *trace.split()[1:6])
        group = (family == "second chance") * 2 + row["net"] % 2
        previous = prior.get(key)
        eligible = row["phase"] != "negotiate 1" and not row["hard"] and row["cells"] > 524288
        if eligible and group not in samples and previous and previous[0] and previous[1]["count"] > 8192:
            samples[group] = dict(group=group, family=family, net=row["net"], previous=previous[1]["ordinal"],
                                  current=row["ordinal"], bounds=list(map(int,key[2:])))
        prior[key] = (eligible, row)
    if set(samples) != {0,1,2,3}:
        raise ValueError("four predecessor pairs required")
    return [samples[g] for g in sorted(samples)]


def prepare(tree):
    here = Path(__file__).resolve().parent
    ref = source_windows()[0]
    with ZipFile(here/"m4-window-modes.zip") as z:
        selected = pairs(checked_windows(z.read("checks/video-0-metal.log").decode().splitlines(),ref),ref)
    (tree/"forecast-pairs.json").write_text(json.dumps(selected, indent=2)+"\n")
    record_modes(tree)
    src = tree/"src"
    for n in ("demand_disk.mm","demand_disk.hpp"):
        shutil.copyfile(here/n,src/n)
    h = src/"router_internal.hpp"
    change(h, '#include "astar_heap.hpp"', '#include "astar_heap.hpp"\n#include "demand_disk.hpp"')
    change(h, "    PhaseProfile phase_open_;", """    demand_disk::Study disk_forecast_;
    unsigned forecast_ordinal_ = 0;
    PhaseProfile phase_open_;""")
    with (tree/"CMakeLists.txt").open("a") as f:
        f.write("""
target_sources(kr_core PRIVATE src/demand_disk.mm)
set_property(TARGET kr_core PROPERTY OBJCXX_STANDARD 20)
set_source_files_properties(src/demand_disk.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-ffp-contract=off")
""")
    search = src/"router_search.cpp"
    cases = []
    for case in selected:
        g = case["group"]
        x0,y0,x1,y1 = case["bounds"]
        guard = f"net != {case['net']} || rx0 != {x0} || ry0 != {y0} || rx1 != {x1} || ry1 != {y1}"
        for which in ("previous","current"):
            cases.extend([f"    case {case[which]}:", f'        if ({guard} || hard_ || soft_margin_on_ || p.via_class < 0) throw std::logic_error("forecast window identity differs");'])
            if which == "previous":
                cases.append(f"        disk_forecast_.train = {g};")
            else:
                cases.append(f"        disk_forecast_.start_test({g}, nx_, ny_, via_classes_[p.via_class].r, via_classes_[p.via_class].disk, site_occ_.data());")
            cases.append("        break;")
    change(search, "    ++cx.searches;", """    ++cx.searches;
    disk_forecast_.ordinal = forecast_ordinal_++;
    disk_forecast_.epoch = map_epoch_;
    disk_forecast_.net = net;
    struct EndForecast { demand_disk::Study& study; ~EndForecast() noexcept(false) { study.finish(); } } end_forecast{disk_forecast_};
    switch (disk_forecast_.ordinal) {
"""+"\n".join(cases)+"\n    }")
    change(search, "                occ = m;", """                occ = interior && (disk_forecast_.train >= 0 || disk_forecast_.test >= 0)
                    ? disk_forecast_.apply(net, map_epoch_, static_cast<uint32_t>(c), m) : m;""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source",type=Path)
    prepare(parser.parse_args().source)
