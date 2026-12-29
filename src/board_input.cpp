// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_input.hpp"
#include "kr/hr_format.hpp"
#include "kr/easyeda_pro_reader.hpp"
#include "kr/allegro_reader.hpp"
#include "kr/eagle_reader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {

const char* board_format_name(BoardFormatKind kind) {
    switch (kind) {
        case BoardFormatKind::SpecctraDsn: return "dsn";
        case BoardFormatKind::HyperRouteHr: return "hr";
        case BoardFormatKind::KiCadPcb: return "kicad";
        case BoardFormatKind::AltiumPcbDoc: return "altium";
        case BoardFormatKind::AltiumProject: return "altium_project";
        case BoardFormatKind::AllegroBrd: return "allegro";
        case BoardFormatKind::EagleXml: return "eagle";
        case BoardFormatKind::GerberJob: return "gerber";
        case BoardFormatKind::EasyEdaStandard: return "easyeda_std";
        case BoardFormatKind::EasyEdaPro: return "easyeda_pro";
        case BoardFormatKind::Unknown: return "unknown";
    }
    return "unknown";
}

BoardFormatKind detect_board_format(const std::filesystem::path& path, std::string_view prefix) {
    if (prefix.starts_with(hr_magic)) return BoardFormatKind::HyperRouteHr;
    // XML comments can put arbitrary text at the Allegro magic offset.
    if (is_eagle_xml(prefix)) return BoardFormatKind::EagleXml;
    if (!prefix.empty() && prefix.front() == '\x10' && detect_brd_dialect(prefix) == BrdDialect::EagleBinary)
        return BoardFormatKind::Unknown;
    prefix = prefix.substr(0, 512);
    // Check binary magic bytes before falling back to file extension.
    if (prefix.size() >= 8) {
        static constexpr unsigned char kCfbMagic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        bool is_cfb = true;
        for (std::size_t i = 0; i < 8; ++i) {
            if (static_cast<unsigned char>(prefix[i]) != kCfbMagic[i]) {
                is_cfb = false;
                break;
            }
        }
        if (is_cfb) return BoardFormatKind::AltiumPcbDoc;
        const auto u32_le = [&](std::size_t off) -> std::uint32_t {
            return static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off])) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 1])) << 8u) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 2])) << 16u) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 3])) << 24u);
        };
        const auto u32_be = [&](std::size_t off) -> std::uint32_t {
            return (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off])) << 24u) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 1])) << 16u) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 2])) << 8u) |
                   static_cast<std::uint32_t>(static_cast<unsigned char>(prefix[off + 3]));
        };
        if (u32_le(4) == 0x414C4752u || u32_be(4) == 0x414C4752u) return BoardFormatKind::AllegroBrd;
    }

    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (is_easyeda_pro_log(prefix) || ext == ".epro" || ext == ".epro2" ||
        ext == ".eprj2" || ext == ".eprj3") return BoardFormatKind::EasyEdaPro;
    if (prefix.starts_with("PK\003\004") && prefix.size() >= 30) {
        const auto size = static_cast<unsigned char>(prefix[26]) + 256u * static_cast<unsigned char>(prefix[27]);
        const auto name = prefix.substr(30, size);
        if (name == "project.json" || name.ends_with(".eprj3") || name.ends_with(".eprj2") ||
            name.starts_with("PCB/") || name.starts_with("FOOTPRINT/"))
            return BoardFormatKind::EasyEdaPro;
    }
    if (ext == ".hr") return BoardFormatKind::HyperRouteHr;
    if (ext == ".dsn") return BoardFormatKind::SpecctraDsn;
    if (ext == ".kicad_pcb") return BoardFormatKind::KiCadPcb;
    if (ext == ".pcbdoc") return BoardFormatKind::AltiumPcbDoc;
    if (ext == ".prjpcb") return BoardFormatKind::AltiumProject;
    if (ext == ".brd" && (prefix.empty() || detect_brd_dialect(prefix) == BrdDialect::AllegroBinary))
        return BoardFormatKind::AllegroBrd;
    if (ext == ".gbrjob") return BoardFormatKind::GerberJob;
    if (ext == ".epcb") return BoardFormatKind::EasyEdaStandard;
    if (ext == ".json") {
        std::string_view trimmed = prefix;
        while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.remove_prefix(1);
        if (trimmed.find("manifest_version") != std::string_view::npos ||
            trimmed.find("FilesAttributes") != std::string_view::npos ||
            trimmed.find("copper_layers") != std::string_view::npos) {
            return BoardFormatKind::GerberJob;
        }
        if (trimmed.find("\"docType\"") != std::string_view::npos ||
            trimmed.find("\"CA~") != std::string_view::npos ||
            trimmed.find("\"editorVersion\"") != std::string_view::npos ||
            trimmed.find("\"epro\"") != std::string_view::npos ||
            trimmed.find("\"proVersion\"") != std::string_view::npos) {
            return BoardFormatKind::EasyEdaStandard;
        }
    }
    return BoardFormatKind::Unknown;
}

void InputBudget::member(std::size_t declared, std::size_t available) {
    if (declared != available) throw std::invalid_argument("input.size: incorrect member length");
    if (!members || declared > bytes) throw std::length_error("input.limit: member budget exceeded");
    --members;
    bytes -= declared;
}

void InputBudget::expand(std::size_t count, std::size_t per_object) {
    if (count && per_object > primitives / count)
        throw std::length_error("input.limit: too many primitives");
    primitives -= count * per_object;
}

void check_input_references(const std::vector<std::vector<std::size_t>>& refs, InputBudget budget) {
    budget.expand(refs.size(), 1);
    std::vector<std::size_t> incoming(refs.size());
    for (const auto& links : refs) {
        budget.expand(links.size(), 1);
        for (auto id : links) {
            if (id >= refs.size()) throw std::invalid_argument("input.reference: missing object");
            ++incoming[id];
        }
    }
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < refs.size(); ++i)
        if (!incoming[i]) order.push_back(i);
    for (std::size_t i = 0; i < order.size(); ++i)
        for (auto id : refs[order[i]])
            if (!--incoming[id]) order.push_back(id);
    if (order.size() != refs.size()) throw std::invalid_argument("input.cycle: cyclic reference");
    // A small acyclic graph can still expand exponentially.
    std::vector<std::size_t> copies(refs.size(), 1);
    for (auto i : order) {
        budget.expand(copies[i], refs[i].size());
        for (auto id : refs[i]) copies[id] += copies[i];
    }
}

const char* refusal_code(InputFact fact) {
    switch (fact) {
        case InputFact::Units: return "input.units";
        case InputFact::Layers: return "preflight.stack";
        case InputFact::Geometry: return "input.geometry";
        case InputFact::Outline: return "preflight.outline";
        case InputFact::Nets: return "input.nets";
        case InputFact::Spans: return "input.spans";
        case InputFact::Locks: return "input.locks";
        case InputFact::Rules: return "preflight.rules";
        case InputFact::Fills: return "input.fills";
        case InputFact::Materials: return "input.materials";
    }
    return "input.invalid";
}

InputEligibility eligibility(const InputFacts& input, InputOperation operation) {
    using F = InputFact;
    InputEligibility result;
    auto& reasons = result.reasons;
    if (input.version != 1) {
        reasons.push_back({F::Geometry, InputState::Unsupported, input.source.name, "Unsupported input version"});
        return result;
    }
    if (operation == InputOperation::Inspect) return result;
    auto needs = [operation](F fact) {
        switch (fact) {
            case F::Materials: return operation == InputOperation::Thermal;
            case F::Fills: return operation != InputOperation::Route;
            case F::Locks:
            case F::Rules: return operation == InputOperation::Route;
            case F::Outline: return operation != InputOperation::Connectivity;
            default: return true;
        }
    };
    for (auto fact : {F::Units, F::Layers, F::Geometry, F::Outline, F::Nets, F::Spans,
                      F::Locks, F::Rules, F::Fills, F::Materials}) {
        if (!needs(fact)) continue;
        auto it = input.states.find(fact);
        auto state = it == input.states.end() ? InputState::Absent : it->second;
        const bool has_default = state == InputState::Defaulted && (fact == F::Units || fact == F::Rules);
        if (state != InputState::Supplied && !has_default)
            reasons.push_back({fact, state, input.source.name, "The reader did not establish this fact"});
    }
    for (const auto& issue : input.issues)
        if (needs(issue.fact)) reasons.push_back(issue);
    std::sort(reasons.begin(), reasons.end(), [](const InputIssue& a, const InputIssue& b) {
        return std::tie(a.fact, a.object, a.state, a.message) < std::tie(b.fact, b.object, b.state, b.message);
    });
    return result;
}

void require_routing_input(const Board& board) {
    if (!board.input) return;
    auto check = eligibility(*board.input, InputOperation::Route);
    if (!check.allowed()) {
        const auto& reason = check.reasons.front();
        throw std::invalid_argument(std::string(refusal_code(reason.fact)) + ": " + reason.object +
                                    ": " + reason.message);
    }
}

std::vector<InputPad> BoardInput::reference_pads() const {
    std::vector<InputPad> pads;
    InputBudget budget;
    if (const auto* pcb = std::get_if<KiCadPcb>(&records)) {
        for (const auto& fp : pcb->footprints) {
            for (const auto& pad : fp.pads) {
                budget.expand(1, 1 + pad.copper_layers.size());
                pads.push_back({fp.reference, pad.pad_number, pad.net_name, pad.uuid,
                                pad.position_um.x, pad.position_um.y, pad.copper_layers});
            }
        }
    } else if (const auto* altium = std::get_if<AltiumBoard>(&records)) {
        for (const auto& pad : altium->pads) {
            std::vector<std::string> layers;
            layers.reserve(pad.layer_shapes.size());
            for (const auto& ls : pad.layer_shapes) layers.push_back(ls.layer);
            budget.expand(1, 1 + layers.size());
            pads.push_back({pad.component, pad.designator, pad.net, pad.unique_id,
                            pad.pos_um.x, pad.pos_um.y, std::move(layers)});
        }
    } else {
        const auto* pro = std::get_if<EasyEdaProBoard>(&records);
        for (const auto& pad : board.pads) {
            budget.expand(1, 1 + board.layers.size());
            InputPad record{pad.ref, pad.pin, {}, {}, pad.pos.x, pad.pos.y, {}};
            if (pro) record.source_id = pro->pads.at(pads.size()).id;
            if (pad.net >= 0) record.net = board.nets.at(static_cast<std::size_t>(pad.net)).name;
            for (std::size_t layer = 0; layer < board.layers.size(); ++layer)
                if (pad.on_layer(static_cast<int>(layer))) record.layers.push_back(board.layers[layer].name);
            pads.push_back(std::move(record));
        }
    }
    std::sort(pads.begin(), pads.end());
    return pads;
}

BoardInput read_hr_input(std::string_view bytes, std::string source) {
    if (!bytes.starts_with(hr_magic)) throw HrError("hr.magic: expected HRPCB");
    return read_kicad_input(bytes, std::move(source));
}

BoardInput read_kicad_input(std::string_view text, std::string source) {
    using F = InputFact;
    InputBudget{}.member(text.size(), text.size());
    auto pcb = read_kicad_pcb(text);
    Board board;
    auto& facts = board.input.emplace();
    facts.source = {std::move(source), input_sha256(text), text.starts_with(hr_magic) ? "hr" : "kicad_pcb"};
    facts.unit = "mm";
    facts.precision_um = 0.001;
    facts.y_down = true;
    for (auto fact : {F::Units, F::Geometry, F::Nets, F::Spans, F::Fills})
        facts.states[fact] = InputState::Supplied;
    // The PCB file alone does not establish a routing outline, project rules
    // or a mapping of native locks to removable tracks in the DSN frame.
    facts.states[F::Outline] = InputState::Unknown;
    facts.states[F::Locks] = InputState::Unsupported;
    facts.states[F::Rules] = InputState::Absent;
    // A stack material name alone does not establish thermal conductivity.
    facts.states[F::Materials] = pcb.stackup.has_stackup ? InputState::Unknown : InputState::Absent;
    const auto layers = pcb.copper_layer_names();
    if (!layers.empty()) facts.states[F::Layers] = InputState::Supplied;
    auto issue = [&](F fact, const std::string& id, const std::string& message) {
        facts.issues.push_back({fact, InputState::Unknown, id, message});
    };
    std::set<std::string> names;
    std::set<int> ids;
    for (const auto& n : pcb.nets)
        if (!names.insert(n.name).second || !ids.insert(n.id).second)
            issue(F::Nets, n.name, "Duplicate net identity");
    if (std::set<std::string>(layers.begin(), layers.end()).size() != layers.size())
        issue(F::Layers, facts.source.name, "Duplicate copper layer");
    auto layer = [&](const std::string& name, const std::string& id) {
        if (std::find(layers.begin(), layers.end(), name) == layers.end())
            issue(F::Layers, id, "Unknown copper layer");
    };
    auto point = [](Vec2 p) {
        if (!valid_length_um(std::abs(p.x)) || !valid_length_um(std::abs(p.y)))
            throw std::out_of_range("input.geometry: coordinate out of range");
    };
    auto net = [&](const auto& obj) {
        const auto* declared = pcb.find_net_by_id(obj.net_id);
        if ((obj.net_id > 0 && (!declared || declared->name != obj.net_name)) ||
            (!obj.net_name.empty() && !pcb.find_net(obj.net_name)))
            issue(F::Nets, obj.uuid, "Unknown net");
    };
    for (const auto& fp : pcb.footprints) {
        const auto& record = pcb.root.items.at(fp.top_level_index);
        const auto pads = record.find_all("pad");
        if (pads.size() != fp.pads.size() || !record.find("at"))
            issue(F::Geometry, fp.uuid, "Incomplete footprint");
        for (const auto* pad : pads) {
            if (!pad->find("at") || !pad->find("layers") || !pad->find("size"))
                issue(F::Geometry, fp.uuid, "Incomplete pad");
            if (const auto* names_node = pad->find("layers"); names_node && names_node->size() < 2)
                issue(F::Layers, fp.uuid, "Empty pad layer list");
        }
        point(fp.position_um);
        for (const auto& pad : fp.pads) {
            point(pad.position_um);
            net(pad);
            if (!valid_length_um(pad.drill_um) || !valid_length_um(pad.size_um.x) ||
                !valid_length_um(pad.size_um.y) || !pad.size_um.x || !pad.size_um.y)
                issue(F::Geometry, pad.uuid, "Invalid pad or drill size");
            // A mask or paste aperture can have a pad record without copper.
            if (pad.copper_layers.empty() && pad.pad_type != "np_thru_hole" &&
                (!pad.has_layer_list || !pad.net_name.empty() || pad.drill_um > 0))
                issue(F::Layers, pad.uuid, "Missing pad layers");
            if ((pad.pad_type == "thru_hole" || pad.pad_type == "np_thru_hole") && !pad.drill_um)
                issue(F::Spans, pad.uuid, "Missing drill");
            for (const auto& name : pad.copper_layers) layer(name, pad.uuid);
        }
    }
    auto segment = [&](const KiCadSegment& track) {
        const auto& record = pcb.root.items.at(track.top_level_index);
        if (track.net_name.empty()) issue(F::Nets, track.uuid, "Missing track net");
        if (!record.find("start") || !record.find("end"))
            issue(F::Geometry, track.uuid, "Incomplete track");
        point(track.start_um);
        point(track.end_um);
        net(track);
        layer(track.layer, track.uuid);
        if (!valid_length_um(track.width_um) || !track.width_um)
            issue(F::Geometry, track.uuid, "Invalid track width");
    };
    for (const auto& track : pcb.segments) segment(track);
    for (const auto& arc : pcb.arcs) {
        segment(arc);
        point(arc.mid_um);
    }
    for (const auto& via : pcb.vias) {
        if (!pcb.root.items.at(via.top_level_index).find("at"))
            issue(F::Geometry, via.uuid, "Missing via position");
        if (via.net_name.empty()) issue(F::Nets, via.uuid, "Missing via net");
        point(via.position_um);
        net(via);
        layer(via.start_layer, via.uuid);
        layer(via.end_layer, via.uuid);
        if (via.span_layers.size() < 2 || !valid_length_um(via.size_um) ||
            !(via.drill_um > 0 && via.drill_um <= via.size_um))
            issue(F::Spans, via.uuid, "Invalid via span or drill");
    }
    for (const auto& zone : pcb.zones) {
        for (auto p : zone.outline_um) point(p);
        for (const auto& ring : zone.cutouts_um)
            for (auto p : ring) point(p);
        if (zone.is_keepout) continue;
        // A zone with no net is an obstacle. A positive net ID must resolve.
        if (zone.net_name.empty() && zone.net_id > 0) issue(F::Nets, zone.uuid, "Missing zone net");
        net(zone);
        if (zone.filled_polygons.empty()) issue(F::Fills, zone.uuid, "No actual copper fill");
        for (const auto& name : zone.layers) {
            layer(name, zone.uuid);
            if (std::none_of(zone.filled_polygons.begin(), zone.filled_polygons.end(),
                             [&](const auto& fill) { return fill.layer == name; }))
                issue(F::Fills, zone.uuid, "Missing fill on " + name);
        }
        for (const auto& fill : zone.filled_polygons) {
            if (fill.pts_um.size() < 3) issue(F::Fills, zone.uuid, "Incomplete copper fill");
            layer(fill.layer, zone.uuid);
            for (auto p : fill.pts_um) point(p);
        }
    }
    for (const auto& warning : pcb.warnings) issue(F::Geometry, facts.source.name, warning);
    return {std::move(board), std::move(pcb)};
}

}  // namespace kr
