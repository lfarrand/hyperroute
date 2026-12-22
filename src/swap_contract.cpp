// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/swap_contract.hpp"

#include <algorithm>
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
            object_with_keys(value, unit_path, {"name", "terminals"});
            unit.name = text(field(value, unit_path, "name"), unit_path + ".name");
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
        object_with_keys(value, path, {"name", "type", "ref", "channels"});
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
};

std::map<SwapPad, Slot> contract_slots(const SwapContract& contract) {
    std::map<SwapPad, Slot> slots;
    for (std::size_t g = 0; g < contract.groups.size(); ++g) {
        const auto& group = contract.groups[g];
        for (std::size_t u = 0; u < group.units.size(); ++u)
            for (const auto& [role, pad] : group.units[u].terminals)
                if (!slots.emplace(SwapPad{group.ref, pad}, Slot{g, u, role}).second)
                    throw std::invalid_argument("swap contract: pad " + group.ref + ":" + pad +
                                                " occurs more than once");
    }
    return slots;
}

const char* unit_word(SwapUnitType type) { return type == SwapUnitType::Pairs ? "Pair" : "Channel"; }

// Check one unit. Its terminals must all go to one unit and keep their roles.
// The caller has refused each move that leaves the group.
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
        if (slot == slots.end() || slot->second.group != group_index) return std::nullopt;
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
    if (changed.empty() || (pair && group.allow_polarity_reversal)) return std::nullopt;
    return SwapRefusal{pair ? SwapRefusalCode::PolarityReversed : SwapRefusalCode::RoleChanged, group.name, object,
                       std::string(unit_word(group.type)) + " '" + unit.name + "' changes a role: " + changed + "."};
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
    }
    return "swap.inverse_failed";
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

    // 3. Each move stays in one group. The moves are a permutation, so a check of
    // `from` finds each pad.
    for (const auto& [from, to] : destinations) {
        const auto a = slots.find(from);
        const auto b = slots.find(to);
        if (a == slots.end())
            refuse(SwapRefusalCode::OutsideContract, "", pad_text(from), "The contract does not list this pad.");
        else if (b != slots.end() && a->second.group != b->second.group)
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