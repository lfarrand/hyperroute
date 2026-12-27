// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/swap_contract.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#include "name_hint.hpp"
#include "strict_json.hpp"

namespace kr {

namespace {

using Json = detail::JsonValue;

[[noreturn]] void bad_field(std::string_view path, const std::string& message) {
    throw std::invalid_argument(std::string(path) + ": " + message);
}

const Json& object_with_keys(const Json& value, std::string_view path,
                             std::initializer_list<std::string_view> names) {
    if (value.kind != Json::Kind::Object) bad_field(path, "expected an object");
    for (const auto& [key, unused] : value.obj_val) {
        (void)unused;
        if (std::find(names.begin(), names.end(), key) == names.end())
            bad_field(path, "unknown key '" + key + "'" + detail::key_hint(key, names));
    }
    return value;
}

const Json& field(const Json& object, std::string_view path, const char* key) {
    const auto it = object.obj_val.find(key);
    if (it == object.obj_val.end()) bad_field(path, "missing key '" + std::string(key) + "'");
    return it->second;
}

// Names, roles, references and pad numbers have no blanks at their ends and no
// control characters. A blank there is a typing error that the messages cannot show.
void check_name(const std::string& s, std::string_view path) {
    if (s.empty() || s.front() == ' ' || s.back() == ' ' ||
        std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; }))
        bad_field(path, "expected a name with no blanks at its ends");
}

std::string text(const Json& value, std::string_view path) {
    if (value.kind != Json::Kind::String) bad_field(path, "expected a string");
    check_name(value.str_val, path);
    return value.str_val;
}

const std::vector<Json>& array(const Json& value, std::string_view path) {
    if (value.kind != Json::Kind::Array) bad_field(path, "expected an array");
    return value.arr_val;
}

std::string at(const std::string& path, std::size_t index) {
    return path + "[" + std::to_string(index) + "]";
}

Json parse_document(std::string_view input, const char* what,
                    std::initializer_list<std::string_view> names) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(input).parse(root, error)) bad_field(what, error);
    object_with_keys(root, what, names);
    const auto& version = field(root, what, "schema_version");
    if (version.kind != Json::Kind::Number || version.num_val != 1.0)
        bad_field(std::string(what) + ".schema_version", "expected 1");
    return root;
}

std::vector<SwapUnit> parse_units(const Json& group, const std::string& path, SwapUnitType type) {
    std::vector<SwapUnit> units;
    const char* key = type == SwapUnitType::Pins ? "pins" : type == SwapUnitType::Channels ? "channels" : "pairs";
    const std::string list_path = path + "." + key;
    const auto& list = array(field(group, path, key), list_path);
    for (std::size_t i = 0; i < list.size(); ++i) {
        const std::string unit_path = at(list_path, i);
        const auto& value = list[i];
        SwapUnit unit;
        if (type == SwapUnitType::Pins) {
            unit.name = text(value, unit_path);
            unit.terminals["pin"] = unit.name;
        } else if (type == SwapUnitType::Pairs) {
            object_with_keys(value, unit_path, {"name", "p", "n"});
            unit.name = text(field(value, unit_path, "name"), unit_path + ".name");
            for (const char* role : {"p", "n"})
                unit.terminals[role] = text(field(value, unit_path, role), unit_path + "." + role);
        } else {
            object_with_keys(value, unit_path, {"name", "terminals", "equal", "class"});
            unit.name = text(field(value, unit_path, "name"), unit_path + ".name");
            if (const auto it = value.obj_val.find("equal"); it != value.obj_val.end()) {
                if (it->second.kind != Json::Kind::Bool)
                    bad_field(unit_path + ".equal", "expected true or false");
                unit.equal = it->second.bool_val;
            }
            if (const auto it = value.obj_val.find("class"); it != value.obj_val.end())
                unit.channel_class = text(it->second, unit_path + ".class");
            const std::string terminal_path = unit_path + ".terminals";
            const auto& terminals = field(value, unit_path, "terminals");
            if (terminals.kind != Json::Kind::Object || terminals.obj_val.empty())
                bad_field(terminal_path, "expected an object with a pad for each role");
            for (const auto& [role, pad] : terminals.obj_val) {
                check_name(role, terminal_path);
                unit.terminals[role] = text(pad, terminal_path + "." + role);
            }
            const auto same_role = [](const auto& a, const auto& b) { return a.first == b.first; };
            if (!units.empty() && !std::equal(unit.terminals.begin(), unit.terminals.end(),
                                              units.front().terminals.begin(), units.front().terminals.end(),
                                              same_role))
                bad_field(terminal_path, "expected the same roles as channel '" + units.front().name + "'");
        }
        units.push_back(std::move(unit));
    }
    return units;
}

SwapContractGroup parse_group(const Json& value, const std::string& path) {
    if (value.kind != Json::Kind::Object) bad_field(path, "expected an object");
    SwapContractGroup group;
    const std::string type = text(field(value, path, "type"), path + ".type");
    if (type == "pins") {
        group.type = SwapUnitType::Pins;
        object_with_keys(value, path, {"name", "type", "ref", "pins"});
    } else if (type == "channels") {
        group.type = SwapUnitType::Channels;
        object_with_keys(value, path, {"name", "type", "ref", "channels", "shared_pins"});
        if (const auto it = value.obj_val.find("shared_pins"); it != value.obj_val.end()) {
            const std::string sp_path = path + ".shared_pins";
            const auto& list = array(it->second, sp_path);
            for (std::size_t i = 0; i < list.size(); ++i)
                group.shared_pins.push_back(text(list[i], at(sp_path, i)));
        }
    } else if (type == "pairs") {
        group.type = SwapUnitType::Pairs;
        object_with_keys(value, path, {"name", "type", "ref", "pairs", "allow_polarity_reversal"});
        if (const auto it = value.obj_val.find("allow_polarity_reversal"); it != value.obj_val.end()) {
            if (it->second.kind != Json::Kind::Bool)
                bad_field(path + ".allow_polarity_reversal", "expected true or false");
            group.allow_polarity_reversal = it->second.bool_val;
        }
    } else {
        bad_field(path + ".type", "expected 'pins', 'channels' or 'pairs'");
    }
    group.name = text(field(value, path, "name"), path + ".name");
    group.ref = text(field(value, path, "ref"), path + ".ref");
    if (group.ref.find(':') != std::string::npos)
        bad_field(path + ".ref", "a reference with ':' cannot be written in a permutation file");
    group.units = parse_units(value, path, group.type);
    // One pair is useful if its polarity can change. Other groups need two units.
    const std::size_t minimum = group.allow_polarity_reversal ? 1 : 2;
    if (group.units.size() < minimum)
        bad_field(path + "." + type, "expected at least " + std::to_string(minimum) + " entries");
    return group;
}

SwapPad parse_pad(const Json& value, const std::string& path) {
    const std::string spec = text(value, path);
    const auto colon = spec.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == spec.size())
        bad_field(path, "expected REF:PAD, for example U1:2");
    return {spec.substr(0, colon), spec.substr(colon + 1)};
}

std::string pad_text(const SwapPad& pad) { return pad.first + ":" + pad.second; }

// Where the contract lists a pad.
struct Slot {
    std::size_t group = 0;
    std::size_t unit = 0;
    std::string role;
    bool is_shared = false;
};

std::map<SwapPad, Slot> contract_slots(const SwapContract& contract) {
    std::map<SwapPad, Slot> slots;
    for (std::size_t g = 0; g < contract.groups.size(); ++g) {
        const auto& group = contract.groups[g];
        for (std::size_t u = 0; u < group.units.size(); ++u)
            for (const auto& [role, pad] : group.units[u].terminals)
                if (!slots.emplace(SwapPad{group.ref, pad}, Slot{g, u, role, false}).second)
                    throw std::invalid_argument("swap contract: pad " + group.ref + ":" + pad +
                                                " occurs more than once");
        for (const auto& pad : group.shared_pins)
            if (!slots.emplace(SwapPad{group.ref, pad}, Slot{g, 0, "", true}).second)
                throw std::invalid_argument("swap contract: pad " + group.ref + ":" + pad +
                                            " occurs more than once");
    }
    return slots;
}

const char* unit_word(SwapUnitType type) { return type == SwapUnitType::Pairs ? "Pair" : "Channel"; }

// Check one unit. Its terminals must all go to one equal unit and keep their roles.
// The caller has refused each move that leaves the group or moves a shared pin.
std::optional<SwapRefusal> check_unit(const SwapContractGroup& group, std::size_t group_index, std::size_t unit_index,
                                      const std::map<SwapPad, Slot>& slots,
                                      const std::map<SwapPad, SwapPad>& destinations) {
    const auto& unit = group.units[unit_index];
    std::set<std::size_t> targets;
    std::string changed;
    for (const auto& [role, pad] : unit.terminals) {
        const SwapPad from{group.ref, pad};
        const auto move = destinations.find(from);
        const auto slot = slots.find(move == destinations.end() ? from : move->second);
        if (slot == slots.end() || slot->second.is_shared || slot->second.group != group_index) return std::nullopt;
        targets.insert(slot->second.unit);
        if (slot->second.role != role) changed += (changed.empty() ? "" : ", ") + role + " to " + slot->second.role;
    }
    const bool pair = group.type == SwapUnitType::Pairs;
    const std::string object = group.ref + " " + unit.name;
    if (targets.size() > 1) {
        std::string names;
        for (const auto target : targets) names += (names.empty() ? "" : ", ") + group.units[target].name;
        return SwapRefusal{pair ? SwapRefusalCode::PairSplit : SwapRefusalCode::ChannelSplit, group.name, object,
                           std::string(unit_word(group.type)) + " '" + unit.name +
                               "' does not move as one unit. Its terminals go to: " + names + "."};
    }
    const std::size_t target = *targets.begin();
    if (group.type == SwapUnitType::Channels && target != unit_index &&
        !channels_are_equal(unit, group.units[target])) {
        return SwapRefusal{SwapRefusalCode::ChannelUnequal, group.name, object,
                           "Channel '" + unit.name + "' is not equal to channel '" + group.units[target].name + "'."};
    }
    if (changed.empty() || (pair && group.allow_polarity_reversal)) return std::nullopt;
    return SwapRefusal{pair ? SwapRefusalCode::PolarityReversed : SwapRefusalCode::RoleChanged, group.name, object,
                       std::string(unit_word(group.type)) + " '" + unit.name + "' changes a role: " + changed + "."};
}

bool pad_has_routed_copper(const KiCadPcb& pcb, const std::string& ref, const std::string& pad_num) {
    constexpr double kTouchEpsUm = 1e-3;
    const auto* fp = pcb.find_footprint(ref);
    if (!fp) return false;
    for (const auto& pad : fp->pads) {
        if (pad.pad_number != pad_num) continue;
        const Shape pad_shape = pad.copper_shape_world();
        for (const auto& seg : pcb.segments) {
            if (!pad.on_layer(seg.layer)) continue;
            const Shape s = Shape::capsule(seg.start_um, seg.end_um, std::max(0.0, seg.width_um * 0.5));
            if (dist_shape_shape(pad_shape, s) <= kTouchEpsUm) return true;
        }
        for (const auto& arc : pcb.arcs) {
            if (!pad.on_layer(arc.layer)) continue;
            for (const auto& ch : arc.chords(false)) {
                const Shape s = Shape::capsule(ch.start_um, ch.end_um, std::max(0.0, ch.width_um * 0.5));
                if (dist_shape_shape(pad_shape, s) <= kTouchEpsUm) return true;
            }
        }
        for (const auto& via : pcb.vias) {
            bool overlap = false;
            for (const auto& cl : pad.copper_layers) {
                if (via.spans_layer(cl)) {
                    overlap = true;
                    break;
                }
            }
            if (!overlap) continue;
            const Shape v = Shape::circle(via.position_um, std::max(0.0, via.size_um * 0.5));
            if (dist_shape_shape(pad_shape, v) <= kTouchEpsUm) return true;
        }
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            for (const auto& poly : zone.filled_polygons) {
                if (poly.pts_um.size() < 3 || !pad.on_layer(poly.layer)) continue;
                if (point_in_polygon(pad.position_um, poly.pts_um) ||
                    dist_shape_shape(pad_shape, Shape::polygon(poly.pts_um)) <= kTouchEpsUm)
                    return true;
            }
        }
    }
    return false;
}

const SwapContractGroup& find_channel_group(const SwapContract& contract, std::string_view group_name) {
    for (const auto& group : contract.groups) {
        if (group.name == group_name) {
            if (group.type != SwapUnitType::Channels)
                throw std::invalid_argument("swap contract: group '" + std::string(group_name) +
                                            "' is not a channel group");
            return group;
        }
    }
    throw std::invalid_argument("swap contract: channel group '" + std::string(group_name) + "' not found");
}

const SwapUnit& find_channel_unit(const SwapContractGroup& group, std::string_view channel_name) {
    for (const auto& unit : group.units)
        if (unit.name == channel_name) return unit;
    throw std::invalid_argument("swap contract: channel '" + std::string(channel_name) + "' not found in group '" +
                                group.name + "'");
}

std::vector<SwapMove> exchange_two_pairs(const SwapContractGroup& group) {
    if (group.units.size() != 2)
        throw std::invalid_argument("Specify a permutation for a group that does not have exactly two pairs.");
    std::vector<SwapMove> moves;
    for (const auto& [role, number] : group.units[0].terminals) {
        const SwapPad a{group.ref, number};
        const SwapPad b{group.ref, group.units[1].terminals.at(role)};
        moves.push_back({a, b});
        moves.push_back({b, a});
    }
    return moves;
}

// Read logical P and N nets once, before any pin moves. In each trial the
// router resolves their actual endpoints on that trial's board.
std::vector<DiffPairIntent> pair_swap_intents(const KiCadPcb& pcb, const SwapContractGroup& group) {
    std::vector<DiffPairIntent> intents;
    std::set<std::string> nets;
    for (const auto& unit : group.units) {
        DiffPairIntent intent;
        intent.name = unit.name;
        intent.net_p = pcb.find_pad(group.ref, unit.terminals.at("p"))->net_name;
        intent.net_n = pcb.find_pad(group.ref, unit.terminals.at("n"))->net_name;
        for (const auto& net : {intent.net_p, intent.net_n}) {
            const auto pads = pcb.pads_on_net(net);
            if (net.empty() || !nets.insert(net).second || pads.size() != 2 ||
                pads[0]->footprint_ref == pads[1]->footprint_ref)
                throw std::invalid_argument("Pair '" + unit.name + "' needs two distinct point-to-point nets.");
            if (!pcb.segments_on_net(net).empty() || !pcb.arcs_on_net(net).empty() ||
                !pcb.vias_on_net(net).empty() || std::any_of(pcb.zones.begin(), pcb.zones.end(),
                    [&](const KiCadZone& zone) { return zone.net_name == net; }))
                throw std::invalid_argument("Pair net '" + net + "' already has copper.");
        }
        intents.push_back(std::move(intent));
    }

    // A pad-only ECO cannot rewrite explicit endpoint properties. Keep all
    // other pair rules, and refuse a board declaration that conflicts with the contract.
    std::set<std::string> declared;
    for (const auto& property : pcb.properties) {
        if (!property.key.starts_with("hyperroute.diff_pair.")) continue;
        std::string error;
        auto pair = decode_pair_intent_property(property, &error);
        if (!pair) throw std::invalid_argument(property.key + ": " + error);
        if (!nets.contains(pair->net_p) && !nets.contains(pair->net_n)) continue;
        const auto match = std::find_if(intents.begin(), intents.end(), [&](const DiffPairIntent& intent) {
            return intent.net_p == pair->net_p && intent.net_n == pair->net_n;
        });
        if (match == intents.end() || !declared.insert(pair->net_p).second)
            throw std::invalid_argument("The board pair '" + pair->name + "' conflicts with the swap group.");
        *match = std::move(*pair);
    }
    return intents;
}

// The resolver checks individual endpoints. A source and a load can both
// resolve to the same pad. Require a bijection with the two physical pads.
bool pair_endpoints_cover_nets(const KiCadPcb& pcb, DiffPairIntent intent) {
    if (!resolve_pair_endpoints(pcb, intent)) return false;
    const auto covers = [&](const std::string& net, const std::optional<DiffPairEndpoint>& source,
                            const std::optional<DiffPairEndpoint>& load) {
        const auto pads = pcb.pads_on_net(net);
        if (!source || !load || pads.size() != 2 || pads[0]->footprint_ref == pads[1]->footprint_ref ||
            (!pads[0]->uuid.empty() && pads[0]->uuid == pads[1]->uuid)) return false;
        const auto matches = [](const DiffPairEndpoint& endpoint, const KiCadPad& pad) {
            return endpoint.footprint_ref == pad.footprint_ref && endpoint.pad_number == pad.pad_number &&
                   endpoint.pad_uuid == pad.uuid;
        };
        return (matches(*source, *pads[0]) && matches(*load, *pads[1])) ||
               (matches(*source, *pads[1]) && matches(*load, *pads[0]));
    };
    return covers(intent.net_p, intent.source_p, intent.load_p) && covers(intent.net_n, intent.source_n, intent.load_n);
}

PairSwapScore pair_swap_score(const DiffPairBoardRouteResult& trial) {
    PairSwapScore score;
    for (const auto& pair : trial.pairs) {
        if (!pair.routed) {
            score.opens += 2;  // The pair router commits both legs or neither.
            continue;
        }
        score.total_abs_skew_nm += std::llround(pair.metrics.abs_skew_um * 1000.0);
    }
    return score;
}

std::string json_text(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            out += "\\u00";
            out += kHex[u >> 4];
            out += kHex[u & 15];
        } else {
            out += c;
        }
    }
    return out + "\"";
}

// Write `rows` as a JSON array with one row on each line.
template <typename Rows, typename Write>
void write_rows(std::ostream& os, const Rows& rows, const char* indent, Write write) {
    os << "[";
    const char* separator = "\n";
    for (const auto& row : rows) {
        os << separator << indent << "  ";
        write(row);
        separator = ",\n";
    }
    if (!rows.empty()) os << "\n" << indent;
    os << "]";
}

void write_permutation(std::ostream& os, const std::vector<SwapMove>& moves) {
    os << "{\n    \"schema_version\": 1,\n    \"moves\": ";
    write_rows(os, moves, "    ", [&](const SwapMove& move) {
        os << "{\"from\": " << json_text(pad_text(move.from)) << ", \"to\": " << json_text(pad_text(move.to)) << "}";
    });
    os << "\n  }";
}

}  // namespace

const char* swap_refusal_code_name(SwapRefusalCode code) {
    switch (code) {
        case SwapRefusalCode::PadMissing: return "swap.pad_missing";
        case SwapRefusalCode::PadAmbiguous: return "swap.pad_ambiguous";
        case SwapRefusalCode::NotPermutation: return "swap.not_permutation";
        case SwapRefusalCode::OutsideContract: return "swap.outside_contract";
        case SwapRefusalCode::CrossesGroups: return "swap.crosses_groups";
        case SwapRefusalCode::ChannelSplit: return "swap.channel_split";
        case SwapRefusalCode::PairSplit: return "swap.pair_split";
        case SwapRefusalCode::RoleChanged: return "swap.role_changed";
        case SwapRefusalCode::PolarityReversed: return "swap.polarity_reversed";
        case SwapRefusalCode::InverseFailed: return "swap.inverse_failed";
        case SwapRefusalCode::SharedPinMoved: return "swap.shared_pin_moved";
        case SwapRefusalCode::ChannelUnequal: return "swap.channel_unequal";
    }
    return "swap.inverse_failed";
}

bool channels_are_equal(const SwapUnit& a, const SwapUnit& b) {
    return a.equal && b.equal && a.channel_class == b.channel_class;
}

SwapContract parse_swap_contract_json(std::string_view input) {
    const Json root = parse_document(input, "swap contract", {"schema_version", "groups"});
    const char* path = "groups";
    const auto& list = array(field(root, "swap contract", path), path);
    if (list.empty()) bad_field(path, "expected at least one group");
    SwapContract contract;
    std::set<std::string> group_names;
    for (std::size_t i = 0; i < list.size(); ++i) {
        auto group = parse_group(list[i], at(path, i));
        if (!group_names.insert(group.name).second)
            bad_field(at(path, i) + ".name", "group '" + group.name + "' occurs more than once");
        std::set<std::string> unit_names;
        for (const auto& unit : group.units)
            if (!unit_names.insert(unit.name).second)
                bad_field(at(path, i), "'" + unit.name + "' occurs more than once");
        contract.groups.push_back(std::move(group));
    }
    contract_slots(contract);  // Refuses a pad in two places.
    return contract;
}

std::vector<SwapMove> parse_swap_permutation_json(std::string_view input) {
    const Json root = parse_document(input, "swap permutation", {"schema_version", "moves"});
    const char* path = "moves";
    const auto& list = array(field(root, "swap permutation", path), path);
    std::vector<SwapMove> moves;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& move = object_with_keys(list[i], at(path, i), {"from", "to"});
        moves.push_back({parse_pad(field(move, at(path, i), "from"), at(path, i) + ".from"),
                         parse_pad(field(move, at(path, i), "to"), at(path, i) + ".to")});
    }
    return moves;
}

PadNetlist apply_swap_moves(const PadNetlist& netlist, const std::vector<SwapMove>& moves) {
    PadNetlist after = netlist;
    for (const auto& move : moves) after.at(move.to) = netlist.at(move.from);
    return after;
}

SwapRecord verify_swap_permutation(const KiCadPcb& pcb, const SwapContract& contract,
                                   const std::vector<SwapMove>& permutation) {
    SwapRecord record;
    const auto refuse = [&](SwapRefusalCode code, std::string group, std::string object, std::string message) {
        record.refusals.push_back({code, std::move(group), std::move(object), std::move(message)});
    };
    const auto slots = contract_slots(contract);

    // 1. Each contract pad is on the board and has one net.
    PadNetlist before;
    std::set<SwapPad> ambiguous;
    std::map<std::string, int> footprints;
    for (const auto& fp : pcb.footprints) {
        ++footprints[fp.reference];
        for (const auto& pad : fp.pads) {
            const SwapPad key{fp.reference, pad.pad_number};
            const auto [it, inserted] = before.emplace(key, pad.net_name);
            if (!inserted && it->second != pad.net_name) ambiguous.insert(key);
        }
    }
    for (const auto& [pad, slot] : slots) {
        const auto& group = contract.groups[slot.group].name;
        if (!before.contains(pad))
            refuse(SwapRefusalCode::PadMissing, group, pad_text(pad), "The board does not have this contract pad.");
        else if (footprints[pad.first] > 1 || ambiguous.contains(pad))
            refuse(SwapRefusalCode::PadAmbiguous, group, pad_text(pad),
                   "Two footprints have this reference, or two pads with this number have different nets.");
    }

    // 2. The moves are a permutation: each pad gives one net and receives one net.
    std::map<SwapPad, SwapPad> destinations;
    std::map<SwapPad, SwapPad> sources;
    for (const auto& move : permutation) {
        if (!destinations.emplace(move.from, move.to).second)
            refuse(SwapRefusalCode::NotPermutation, "", pad_text(move.from), "More than one move starts at this pad.");
        if (!sources.emplace(move.to, move.from).second)
            refuse(SwapRefusalCode::NotPermutation, "", pad_text(move.to), "More than one move ends at this pad.");
    }
    for (const auto& [from, to] : destinations)
        if (!sources.contains(from))
            refuse(SwapRefusalCode::NotPermutation, "", pad_text(from), "The net leaves this pad and no net replaces it.");
    for (const auto& [to, from] : sources)
        if (!destinations.contains(to))
            refuse(SwapRefusalCode::NotPermutation, "", pad_text(to), "A net arrives at this pad and its own net stays.");
    if (!record.refusals.empty()) return record;

    // 3. Each move stays in one group and does not touch a shared pin.
    // The moves are a permutation, so a check of `from` finds each pad.
    for (const auto& [from, to] : destinations) {
        const auto a = slots.find(from);
        const auto b = slots.find(to);
        if (a == slots.end())
            refuse(SwapRefusalCode::OutsideContract, "", pad_text(from), "The contract does not list this pad.");
        else if (a->second.is_shared)
            refuse(SwapRefusalCode::SharedPinMoved, contract.groups[a->second.group].name, pad_text(from),
                   "The contract marks this pad as a shared pin that stays fixed.");
        else if (b != slots.end() && !b->second.is_shared && a->second.group != b->second.group)
            refuse(SwapRefusalCode::CrossesGroups, contract.groups[a->second.group].name,
                   pad_text(from) + " to " + pad_text(to),
                   "The net goes to group '" + contract.groups[b->second.group].name + "'.");
    }

    // 4. Each unit moves as a whole and keeps its roles.
    for (std::size_t g = 0; g < contract.groups.size(); ++g)
        for (std::size_t u = 0; u < contract.groups[g].units.size(); ++u)
            if (auto refusal = check_unit(contract.groups[g], g, u, slots, destinations))
                record.refusals.push_back(std::move(*refusal));
    if (!record.refusals.empty()) return record;

    // 5. The inverse restores the netlist of the board.
    std::vector<SwapMove> moves, inverse;
    for (const auto& [from, to] : destinations)
        if (from != to) moves.push_back({from, to});
    for (const auto& [to, from] : sources)
        if (from != to) inverse.push_back({to, from});
    const auto after = apply_swap_moves(before, moves);
    if (apply_swap_moves(after, inverse) != before) {
        refuse(SwapRefusalCode::InverseFailed, "", "netlist", "The inverse does not restore the netlist.");
        return record;
    }
    for (const auto& move : moves) {
        const auto& [ref, pad] = move.from;
        if (before.at(move.from) != after.at(move.from))
            record.final_assignments.push_back({ref, pad, before.at(move.from), after.at(move.from)});
    }
    record.moves = std::move(moves);
    record.inverse = std::move(inverse);
    record.accepted = true;
    return record;
}

std::vector<SwapMove> make_channel_permutation_moves(
    const SwapContract& contract, std::string_view group_name,
    const std::vector<std::pair<std::string, std::string>>& channel_moves) {
    const auto& group = find_channel_group(contract, group_name);
    std::vector<SwapMove> moves;
    for (const auto& [from_name, to_name] : channel_moves) {
        const auto& from_unit = find_channel_unit(group, from_name);
        const auto& to_unit = find_channel_unit(group, to_name);
        for (const auto& [role, from_pad] : from_unit.terminals) {
            const auto it = to_unit.terminals.find(role);
            if (it == to_unit.terminals.end())
                throw std::invalid_argument("swap contract: channel '" + to_unit.name + "' lacks role '" + role + "'");
            moves.push_back({{group.ref, from_pad}, {group.ref, it->second}});
        }
    }
    return moves;
}

std::vector<SwapMove> make_channel_swap_moves(const SwapContract& contract, std::string_view group_name,
                                              std::string_view channel_a, std::string_view channel_b) {
    return make_channel_permutation_moves(
        contract, group_name, {{std::string(channel_a), std::string(channel_b)},
                               {std::string(channel_b), std::string(channel_a)}});
}

SwapRecord optimize_channel_swaps(const KiCadPcb& pcb, const SwapContract& contract, bool allow_routed_pads) {
    const auto precheck = verify_swap_permutation(pcb, contract, {});
    if (!precheck.accepted) return precheck;

    std::vector<SwapMove> moves;
    for (const auto& group : contract.groups) {
        if (group.type != SwapUnitType::Channels) continue;

        // Partition equal, unrouted channels by their declared class.
        std::map<std::string, std::vector<std::size_t>> classes;
        for (std::size_t u = 0; u < group.units.size(); ++u) {
            const auto& unit = group.units[u];
            if (!unit.equal) continue;
            bool blocked = false;
            if (!allow_routed_pads) {
                for (const auto& [role, pad_num] : unit.terminals) {
                    (void)role;
                    if (pad_has_routed_copper(pcb, group.ref, pad_num)) {
                        blocked = true;
                        break;
                    }
                }
            }
            if (!blocked) classes[unit.channel_class].push_back(u);
        }

        for (const auto& [cls, indices] : classes) {
            (void)cls;
            const std::size_t k = indices.size();
            if (k < 2) continue;

            std::set<SwapPad> movable_pads;
            for (const auto u : indices)
                for (const auto& [role, pad_num] : group.units[u].terminals) {
                    (void)role;
                    movable_pads.insert({group.ref, pad_num});
                }

            // Collect external pad positions for each net connected to the movable channels.
            std::map<std::string, std::vector<Vec2>> external_anchors;
            for (const auto& fp : pcb.footprints) {
                for (const auto& pad : fp.pads) {
                    if (pad.net_name.empty()) continue;
                    if (movable_pads.contains({fp.reference, pad.pad_number})) continue;
                    external_anchors[pad.net_name].push_back(pad.position_um);
                }
            }

            std::vector<std::vector<std::int64_t>> cost(k, std::vector<std::int64_t>(k, 0));
            std::int64_t identity_cost = 0;
            for (std::size_t i = 0; i < k; ++i) {
                const auto& src = group.units[indices[i]];
                for (std::size_t j = 0; j < k; ++j) {
                    const auto& dst = group.units[indices[j]];
                    double dist_um = 0.0;
                    for (const auto& [role, src_pad_num] : src.terminals) {
                        const auto* src_pad = pcb.find_pad(group.ref, src_pad_num);
                        const auto* dst_pad = pcb.find_pad(group.ref, dst.terminals.at(role));
                        if (!src_pad || !dst_pad || src_pad->net_name.empty()) continue;
                        const auto it = external_anchors.find(src_pad->net_name);
                        if (it == external_anchors.end()) continue;
                        for (const auto& anchor : it->second) dist_um += norm(dst_pad->position_um - anchor);
                    }
                    cost[i][j] = quantize_cost_um(dist_um);
                }
                identity_cost += cost[i][i];
            }

            const HungarianResult hung = solve_hungarian(cost);
            if (hung.total_cost >= identity_cost) continue;

            for (std::size_t i = 0; i < k; ++i) {
                const auto j = static_cast<std::size_t>(hung.assignment[i]);
                if (i == j) continue;
                const auto& from_unit = group.units[indices[i]];
                const auto& to_unit = group.units[indices[j]];
                for (const auto& [role, from_pad] : from_unit.terminals)
                    moves.push_back({{group.ref, from_pad}, {group.ref, to_unit.terminals.at(role)}});
            }
        }
    }

    return verify_swap_permutation(pcb, contract, moves);
}

AppliedSwapResult apply_verified_swap_to_pcb(const KiCadPcb& pcb, const SwapContract& contract,
                                             const std::vector<SwapMove>& permutation, bool allow_routed_pads) {
    if (pcb.raw_text.empty())
        throw std::invalid_argument("apply_verified_swap_to_pcb: board has no raw .kicad_pcb text");
    AppliedSwapResult out;
    out.record = verify_swap_permutation(pcb, contract, permutation);
    if (!out.record.accepted) return out;

    PinSwapPlan plan;
    plan.final_assignments = out.record.final_assignments;
    out.swapped_pcb_text = apply_pin_swaps_to_pcb_text(pcb.raw_text, plan, nullptr, allow_routed_pads);

    const KiCadPcb after_pcb = read_kicad_pcb(out.swapped_pcb_text);
    InputRefereeOptions ref_opt;
    ref_opt.eco = parse_eco_swap_json(format_swap_record_json(out.record));
    out.referee_report = verify_board_against_input(pcb, after_pcb, ref_opt);
    return out;
}

void detail::validate_pair_swap_trial(const DiffPairBoardRouteResult& trial, const std::vector<DiffPairIntent>& intents) {
    if (intents.empty() || trial.pairs.size() != intents.size() ||
        trial.pairs_requested != static_cast<int>(intents.size()))
        throw std::runtime_error("The trial does not have one result for each pair.");
    for (std::size_t i = 0; i < intents.size(); ++i) {
        const auto& pair = trial.pairs[i];
        const auto& intent = intents[i];
        if (pair.pair_name != intent.name || pair.net_p != intent.net_p || pair.net_n != intent.net_n)
            throw std::runtime_error("The trial has no matching result for pair '" + intent.name + "'.");
        if (pair.refused_hard_limit) {
            const auto reason = pair.refusal_reasons.empty() ? "A hard limit prevents routing." : pair.refusal_reasons.front();
            throw std::invalid_argument("The router refused pair '" + intent.name + "'. " + reason);
        }
        if (pair.attempts == 0)
            throw std::runtime_error("The router did not try pair '" + intent.name + "'.");
        if (pair.routed && (!pair.metrics.endpoints_connected || !pair.metrics.polarity_preserved))
            throw std::runtime_error("The trial route failed the connection check for pair '" + pair.pair_name + "'.");
    }
}

PairSwapSelection select_pair_swap(const KiCadPcb& pcb, const SwapContract& contract,
                                   std::string_view group_name,
                                   const std::optional<std::vector<SwapMove>>& moves,
                                   const KiCadDesignRules& rules, const DiffPairRouteOptions& options) {
    const auto group = std::find_if(contract.groups.begin(), contract.groups.end(),
                                    [&](const SwapContractGroup& g) { return g.name == group_name; });
    if (group == contract.groups.end() || group->type != SwapUnitType::Pairs)
        throw std::invalid_argument("The contract has no pair group '" + std::string(group_name) + "'.");

    // Limit the verifier to this device and group. A legal move in a second
    // group must not enter the change record without a route trial.
    const SwapContract scope{{*group}};
    const auto proposal = moves ? *moves : exchange_two_pairs(*group);
    PairSwapSelection result;
    auto applied = apply_verified_swap_to_pcb(pcb, scope, proposal);
    if (!applied.record.accepted) {
        result.selected = std::move(applied.record);
        return result;
    }
    if (!applied.referee_report.passed)
        throw std::runtime_error("The pair swap failed the input integrity check.");
    const auto other = read_kicad_pcb(applied.swapped_pcb_text);
    const auto intents = pair_swap_intents(pcb, *group);
    for (const auto& intent : intents) {
        if (!pair_endpoints_cover_nets(pcb, intent) || !pair_endpoints_cover_nets(other, intent))
            throw std::invalid_argument("The swap conflicts with the endpoints of pair '" + intent.name + "'.");
    }
    auto original = route_diff_pairs(pcb, intents, rules, options);
    detail::validate_pair_swap_trial(original, intents);
    auto proposed = route_diff_pairs(other, intents, rules, options);
    detail::validate_pair_swap_trial(proposed, intents);
    result.original = pair_swap_score(original);
    result.proposed = pair_swap_score(proposed);
    if (result.proposed < result.original) {
        result.selected = std::move(applied.record);
        result.routed_pcb_text = std::move(proposed.routed_pcb_text);
    } else {
        result.selected = verify_swap_permutation(pcb, scope, {});
        result.routed_pcb_text = std::move(original.routed_pcb_text);
    }
    return result;
}

std::string format_swap_record_json(const SwapRecord& record) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n  \"schema_version\": 1,\n  \"accepted\": " << (record.accepted ? "true" : "false")
       << ",\n  \"permutation\": ";
    if (record.accepted) write_permutation(os, record.moves);
    else os << "null";
    os << ",\n  \"inverse\": ";
    if (record.accepted) write_permutation(os, record.inverse);
    else os << "null";
    os << ",\n  \"final_assignments\": ";
    write_rows(os, record.final_assignments, "  ", [&](const PinFinalAssignment& a) {
        os << "{\"ref\": " << json_text(a.ref) << ", \"pad\": " << json_text(a.pad)
           << ", \"old_net\": " << json_text(a.old_net) << ", \"new_net\": " << json_text(a.new_net) << "}";
    });
    os << ",\n  \"refusals\": ";
    write_rows(os, record.refusals, "  ", [&](const SwapRefusal& r) {
        os << "{\"code\": " << json_text(swap_refusal_code_name(r.code)) << ", \"group\": " << json_text(r.group)
           << ", \"object\": " << json_text(r.object) << ", \"message\": " << json_text(r.message) << "}";
    });
    os << "\n}\n";
    return os.str();
}

}  // namespace kr
