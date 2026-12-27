// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "complete_route.hpp"

#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/routing_plan.hpp"

#include <algorithm>
#include <set>

namespace kr::detail {

CompleteRoute::CompleteRoute(const Board& board, const RouterOptions& opt, const KiCadPcb* pcb)
    : session(board) {
    using Pin = std::pair<std::string, std::string>;
    std::map<Pin, std::string> native_pins;
    if (pcb) {
        native = extract_connectivity_partition(*pcb, &unknown);
        if (unknown) notes.emplace_back("Unknown native pad shape.");
        for (const auto& fp : pcb->footprints) {
            // Both exporters number copies within one footprint, before net
            // selection. A literal '@' is part of the number. Never strip it.
            std::map<std::string, std::size_t> occurrences;
            for (const auto& p : fp.pads) {
                if (p.pad_number.empty() || p.pad_type == "np_thru_hole" ||
                    (p.pad_type != "thru_hole" && p.copper_layers.empty()) ||
                    (p.pad_shape == "circle" && p.drill_size_um.x >= p.size_um.x)) continue;
                const auto copy = occurrences[p.pad_number]++;
                const auto id = copy == 0 ? p.pad_number : p.pad_number + "@" + std::to_string(copy);
                if (!native_pins.emplace(Pin{fp.reference, id}, p.net_name).second) {
                    unknown = true;
                    notes.push_back("Ambiguous native pad " + fp.reference + "." + id + ".");
                }
            }
        }
    }
    if (!board.pins_not_found.empty()) {
        unknown = true;
        notes.emplace_back("The DSN has missing pins.");
    }
    // A generated plane can require vias even on a skipped net. Keep its
    // pads in scope if the job can generate planes.
    const auto skipped = skipped_nets_without_pours(board, opt);
    const bool planes = opt.auto_planes || opt.power_stage_pours || !opt.plane_specs.empty() ||
                        !opt.zone_families.empty();
    std::set<Pin> dsn_pins;
    for (const auto& p : board.pads) {
        if (!dsn_pins.emplace(p.ref, p.pin).second) {
            unknown = true;
            notes.push_back("Ambiguous DSN pad " + p.ref + "." + p.pin + ".");
        }
        if (p.net < 0) notes.push_back("Excluded " + p.ref + "." + p.pin + " (no net).");
    }
    for (std::size_t i = 0; i < session.nets.size(); ++i) {
        auto& net = session.nets[i];
        if (!planes && std::find(skipped.begin(), skipped.end(), static_cast<int>(i)) != skipped.end()) {
            notes.push_back("Excluded net " + net.name + " (--skip-net).");
            net.pads.clear();
            native.erase(net.name);
            continue;
        }
        std::string group = net.name;
        std::erase_if(net.pads, [&](int index) {
            const auto& pad = board.pads.at(index);
            const auto id = pad.ref + "." + pad.pin;
            if (pad.copper.empty() || pad.net != static_cast<int>(i)) {
                unknown = true;
                notes.push_back("Unknown pad " + id + " on " + net.name + ".");
            }
            const auto place = board.pad_place(pad);
            if (place != PadPlace::OnBoard) {
                notes.push_back("Excluded DSN pad " + id + " (" + pad_place_text(place) + ").");
                return true;
            }
            group += " " + id;
            return false;
        });
        if (net.pads.size() < 2) {
            notes.push_back("Excluded DSN net " + group + " (fewer than two pads).");
            continue;
        }
        notes.push_back("Required DSN group " + group);
        if (pcb) {
            for (const int index : net.pads) {
                const auto& pad = board.pads.at(index);
                const auto pin = native_pins.find({pad.ref, pad.pin});
                if (pin == native_pins.end() || pin->second != net.name) {
                    unknown = true;
                    notes.push_back("Missing native pad " + pad.ref + "." + pad.pin + " on " + net.name + ".");
                }
            }
        }
    }
    for (auto& [name, part] : native) {
        std::string group = name;
        for (const auto& id : part.pad_ids) group += " " + id;
        notes.push_back("Required native group " + group);
        // Each native net must form one component, even if it was open at input.
        std::fill(part.component_ids.begin(), part.component_ids.end(), 0);
    }
}

int CompleteRoute::check(const RouteResult& result, const RouterOptions& opt, const std::string& ses,
                         const KiCadPcb* input, const std::string& candidate) {
    if (result.stopped_early || (opt.cancel && opt.cancel())) {
        notes.emplace_back("The route stopped early.");
        return kExitPartial;
    }
    if (unknown) return kExitPartial;
    // Reload the serialized wires and vias without the original fixed copper.
    // A planned connection or an unfilled zone cannot prove a physical join.
    const auto reload = verify_ses_roundtrip(session, result, ses, opt, /*require_anchors=*/true);
    notes.insert(notes.end(), reload.mismatches.begin(), reload.mismatches.end());
    if (!verify_routes(session, result, opt).empty() || reload.verify_violations) {
        notes.emplace_back("The route failed the clearance check.");
        return kExitDrcFailed;
    }
    if (!reload.passed || reload.wires_reloaded != reload.wires_written || reload.vias_reloaded != reload.vias_written) {
        notes.emplace_back("Cannot verify the complete session.");
        return kExitPartial;
    }
    if (input) {
        const auto pcb = read_kicad_pcb(candidate);
        const auto before = grade_kicad_pcb(*input, &rules, audit);
        const auto after = grade_kicad_pcb(pcb, &rules, audit);
        if (!std::includes(before.violation_ids.begin(), before.violation_ids.end(),
                           after.violation_ids.begin(), after.violation_ids.end())) {
            notes.emplace_back("The native board has a new violation.");
            return kExitDrcFailed;
        }
        bool uncertain = false;
        const auto actual = extract_connectivity_partition(pcb, &uncertain);
        if (uncertain || !after.dru_reader_errors.empty() || !before.dru_reader_errors.empty()) {
            notes.emplace_back("Cannot verify all native pads and rules.");
            return kExitPartial;
        }
        if (const auto broken = find_broken_connectivity_pair(native, actual)) {
            notes.push_back("Open native group " + *broken);
            return kExitPartial;
        }
    }
    return kExitOk;
}

}  // namespace kr::detail
