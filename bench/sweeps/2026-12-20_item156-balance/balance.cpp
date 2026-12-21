// Offline check for item 156. Use the two revisions in README.md.
#include "kr/current_infer.hpp"
#include "kr/operating_power.hpp"
#include "kr/placement_io.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace kr;
using Loads = std::map<std::string, double>;

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

ThermalDcBoard model(const KiCadPcb& pcb) {
    const auto placement = extract_placement_board(pcb);
    const auto c = classify_placement_parts(placement, PlacementMode::Missing);
    check(c.ok && !c.movable_count && !c.locked_off_board_count, "check missing placement");
    auto b = ThermalDcBoard::from_kicad_pcb(pcb);
    check(b.heat_sources.empty() && b.pad_currents.empty(), "unexpected loads");
    b.domain_um = placement.outline_bbox();
    return b;
}

void add_sources(ThermalDcBoard& b, const KiCadPcb& pcb, const Loads& loads) {
    for (const auto& [ref, watts] : loads) {
        Box bounds;
        for (const auto& pad : b.pads)
            if (pad.ref == ref) bounds.add(pad.shape_um.bbox());
        check(!bounds.empty(), "no pads for " + ref);
        const auto it = std::find_if(pcb.footprints.begin(), pcb.footprints.end(),
                                     [&](const auto& fp) { return fp.reference == ref; });
        check(it != pcb.footprints.end(), "unknown source " + ref);
        const int side = it->layer == "B.Cu" ? b.stackup.num_layers() - 1 : 0;
        b.heat_sources.push_back({ref, side, bounds, watts});
    }
}

void check_balance(const ThermalDcBoard& b, const ThermalDcReport& r) {
    check(r.ok && r.converged, "base solve: " + r.error);
    double total = 0;
    for (const auto& h : b.heat_sources) total += h.power_w;
    check(r.q_joule_w == 0 && std::abs(r.q_in_w - total) <= 1e-12 &&
          std::abs(r.q_out_w - total) <= 1e-12 + 1e-6 * total, "board balance");
}

ThermalAnalysis analysis(const ThermalDcBoard& b, const ThermalDcOptions& opt,
                         const ThermalDcReport& base, bool reject = false) {
    auto r = solve_coupled_thermal_dc(b, opt);
    check(r.analysis.has_value(), "missing analysis");
    const auto table = *r.analysis;
    r.analysis.reset();
    check(r.to_json() == base.to_json() &&
          r.thermal_result.cell_temp_c == base.thermal_result.cell_temp_c, "changed baseline");
    if (reject) {
        check(table.error == "excluded: unknown part reference" && table.paths.empty() &&
              table.scenarios.empty(), "excluded part accepted or partial table");
    } else {
        check(table.error.empty(), table.error);
        check(table.paths.size() == b.heat_sources.size() &&
              table.scenarios.size() == opt.thermal_edits.size(), "table size");
    }
    return table;
}

void verify(const ThermalDcBoard& b, double step, bool controls) {
    ThermalDcOptions opt;
    opt.cell_size_um = step;
    const auto base = solve_coupled_thermal_dc(b, opt);
    check_balance(b, base);
    check(!base.analysis && base.parts.size() == b.heat_sources.size(), "base rows");
    check(b.heat_sources.size() >= 2, "missing source or probe");
    const auto& target = b.heat_sources.front();
    const auto box = target.footprint_um;
    const auto& probe = b.heat_sources.at(1);
    opt.thermal_edits = {
        {"via", ThermalViaArray{target.ref}},
        {"fill", ThermalCopperFill{"F.Cu", b.domain_um}},
        {"weight", ThermalCopperWeight{"F.Cu", 2}},
        {"off", ThermalPartLoad{target.ref, 0}},
        {"probe", ThermalPartLoad{probe.ref, 0.025}},
        {"identity", ThermalPartLoad{target.ref, target.power_w}},
    };
    auto table = analysis(b, opt, base);
    std::reverse(opt.thermal_edits.begin(), opt.thermal_edits.end());
    auto reversed = analysis(b, opt, base);
    std::reverse(reversed.scenarios.begin(), reversed.scenarios.end());
    check(table.to_json() == reversed.to_json(), "edit order changed results");

    double max_error = 0;
    for (std::size_t i = 0; i < table.paths.size(); ++i) {
        const auto& p = table.paths[i];
        const auto& h = b.heat_sources[i];
        check(p.ref == h.ref && p.power_w == h.power_w, "wrong path source");
        const double sum = p.lateral_w + p.laminate_w + p.barrel_w + p.face_w + p.fixed_w;
        const double error = std::abs(sum - h.power_w);
        check(error <= 1e-12 + opt.pcg_rtol * h.power_w, "part balance " + p.ref);
        max_error = std::max(max_error, error);
        if (!p.power_w)
            check(!p.lateral_w && !p.laminate_w && !p.barrel_w && !p.face_w && !p.fixed_w,
                  "zero source has heat flow");
    }

    std::cout << "{\"grid\":[" << base.assumptions.nx << ',' << base.assumptions.ny
              << "],\"input_w\":" << base.q_in_w << ",\"output_w\":" << base.q_out_w
              << ",\"max_path_error_w\":" << max_error << ",\"fresh_output_w\":[";
    opt.thermal_edits.clear();
    for (const auto& row : table.scenarios) {
        // Construct a new board directly. Do not use the edit API for the reference.
        auto fresh = b;
        if (row.name == "via") {
            Vec2 pos{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
            fresh.vias.push_back({"", pos, 300, 600, 0, b.stackup.num_layers() - 1, -1, "test"});
        } else if (row.name == "fill") {
            const auto& d = b.domain_um;
            fresh.pours.push_back({"", 0, {{d.x0,d.y0},{d.x1,d.y0},{d.x1,d.y1},{d.x0,d.y1}}, {}, "test"});
        } else if (row.name == "weight") {
            fresh.stackup.layer_thickness_um[0] = 70;
        } else if (row.name == "off") {
            fresh.heat_sources[0].power_w = 0;
        } else if (row.name == "probe") {
            fresh.heat_sources[1].power_w = 0.025;
        } else {
            check(row.name == "identity", "unknown edit");
        }
        const auto ref = solve_coupled_thermal_dc(fresh, opt);
        check_balance(fresh, ref);
        check(row.parts.size() == base.parts.size() && row.parts.size() == ref.parts.size(), "part count");
        bool changed = false;
        for (std::size_t i = 0; i < row.parts.size(); ++i) {
            const auto& part = row.parts[i];
            const auto& before = base.parts[i];
            const auto& after = ref.parts[i];
            check(part.ref == b.heat_sources[i].ref && before.ref == part.ref && after.ref == part.ref &&
                  part.avg_delta_c == after.avg_rise_c - before.avg_rise_c &&
                  part.max_delta_c == after.max_rise_c - before.max_rise_c, row.name + " " + part.ref);
            changed |= part.avg_delta_c != 0 || part.max_delta_c != 0;
        }
        check(changed == (row.name != "identity"), "unexpected zero or stale delta " + row.name);
        if (&row != &table.scenarios.front()) std::cout << ',';
        std::cout << ref.q_out_w;
    }
    if (controls) {
        for (const auto ref : {"R4", "R5"}) {
            opt.thermal_edits = {{"valid", ThermalPartLoad{"R1", 0}}, {"excluded", ThermalPartLoad{ref, 1}}};
            analysis(b, opt, base, true);
        }
    }
    opt.thermal_edits.clear();
    const auto again = solve_coupled_thermal_dc(b, opt);
    check(again.to_json() == base.to_json() && again.thermal_result.cell_temp_c == base.thermal_result.cell_temp_c,
          "baseline changed after edits");
    std::cout << "],\"thermal_analysis\":" << table.to_json() << '}';
}

int main(int argc, char** argv) try {
    check(argc == 3, "pass the mixer and the item 163 fixture");
    const auto mixer = read_kicad_pcb_file(argv[1]);
    auto b = model(mixer);
    check(mixer.footprints.size() == 114 && b.tracks.size() == 576 && b.vias.size() == 29, "wrong mixer");
    const auto inferred = infer_circuit_currents(build_infer_circuit_from_kicad_pcb(mixer));
    check(inferred.ok, "inference failed");
    for (const auto& p : inferred.part_powers)
        check(p.power_max_w.value_or(0) == 0, "review inferred power " + p.part_ref);
    for (const auto& fp : mixer.footprints)
        check(read_footprint_power(mixer, fp).fields.empty(), "declared mixer load");
    ThermalDcOptions opt;
    opt.cell_size_um = 2500;
    const auto empty = solve_coupled_thermal_dc(b, opt);
    check_balance(b, empty);
    opt.thermal_edits = {{"weight", ThermalCopperWeight{"F.Cu", 2}}};
    const auto unloaded = analysis(b, opt, empty);
    check(empty.parts.empty() && unloaded.scenarios.front().parts.empty(), "invented mixer load");
    std::cout << std::setprecision(17) << "{\"mixer_unloaded\":" << unloaded.to_json()
              << ",\"mixer_synthetic\":";
    add_sources(b, mixer, {{"IC1", 0.125}, {"IC5", 0}, {"R1", 0.0625}});
    verify(b, opt.cell_size_um, false);

    const auto fixture = read_kicad_pcb_file(argv[2]);
    auto control = model(fixture);
    Loads loads;
    for (const auto& fp : fixture.footprints) {
        PowerInputs in;
        in.footprint = read_footprint_power(fixture, fp);
        const auto power = resolve_operating_power(fp.reference, in);
        if (fp.reference == "R2") check(power.watts == 0 && power.source == "footprint", "zero");
        if (fp.reference == "R4") check(!power.watts && power.source == "missing", "absent");
        if (fp.reference == "R5") check(power.watts == 0 && power.source == "dnp" &&
                                      in.footprint.fields.at(0).watts == 2, "DNP");
        if (power.watts && !in.footprint.dnp)
            check(loads.emplace(fp.reference, *power.watts).second, "duplicate");
    }
    check(fixture.footprints.size() == 7 &&
          loads == Loads{{"R1",0.5},{"R2",0},{"R3",1.25},{"R6",0.375},{"R7",0.125}}, "load selection");
    add_sources(control, fixture, loads);
    std::cout << ",\"operating_power\":";
    verify(control, 500, true);
    std::cout << "}\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
