// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pick_and_place_audit.hpp"

#include "assembly_csv.hpp"
#include "position_samples.hpp"
#include "strict_json.hpp"
#include "kr/board_input.hpp"
#include "kr/finding_witness.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>

namespace kr {

const char* position_issue_code_name(PositionIssue issue) {
    switch (issue) {
        case PositionIssue::Unassessed: return "position.unassessed";
        case PositionIssue::Missing: return "position.missing";
        case PositionIssue::Extra: return "position.extra";
        case PositionIssue::Duplicate: return "position.duplicate";
        case PositionIssue::Excluded: return "position.excluded";
        case PositionIssue::Package: return "position.package";
        case PositionIssue::Side: return "position.side";
        case PositionIssue::X: return "position.x";
        case PositionIssue::Y: return "position.y";
        case PositionIssue::Rotation: return "position.rotation";
    }
    throw std::logic_error("Unknown position issue");
}

namespace {

using Issue = PositionIssue;

struct Orientation {
    std::int64_t zero, offset;
    std::string pin;
};
using OrientationTable = std::map<std::pair<std::string, std::string>, Orientation>;

bool parse_orientations(const std::string& text, bool negate, OrientationTable& table, std::string& assembler) {
    using Json = detail::JsonValue;
    using Kind = Json::Kind;
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error) || root.obj_val.size() != 4) return false;
    const auto label = [](const Json& field) {
        return field.kind == Kind::String && field.str_val.find_first_not_of(" \t\r\n") != std::string::npos;
    };
    const auto angle = [](const Json& field) {
        return field.is_int && field.int_val >= 0 && field.int_val < 360 && field.int_val % 90 == 0;
    };
    const auto& version = root.obj_val["schema_version"];
    const auto& rows = root.obj_val["entries"];
    if (!version.is_int || version.int_val != 1 || rows.kind != Kind::Array ||
        !label(root.obj_val["assembler"]) || root.obj_val["bottom"].str_val != (negate ? "negate" : "normal"))
        return false;
    for (auto& row : root.obj_val["entries"].arr_val) {
        auto& fields = row.obj_val;
        if (fields.size() != 5 || !label(fields["family"]) || !label(fields["mpn"]) || !label(fields["pin"]) ||
            !angle(fields["ipc_zero_deg"]) || !angle(fields["offset_deg"])) return false;
        const Orientation entry{fields["ipc_zero_deg"].int_val, fields["offset_deg"].int_val, fields["pin"].str_val};
        if (!table.emplace(std::pair{fields["family"].str_val, fields["mpn"].str_val}, entry).second) return false;
    }
    assembler = root.obj_val.at("assembler").str_val;
    return true;
}

struct Profile {
    bool inches, drill, negate, smd_only, exclude_th, exclude_dnp;
    std::string_view side;
};

std::optional<Profile> parse_profile(std::string_view text) {
    std::array<std::string_view, 7> fields;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto comma = text.find(',');
        if ((comma == text.npos) != (i + 1 == fields.size())) return {};
        fields[i] = text.substr(0, comma);
        if (comma != text.npos) text.remove_prefix(comma + 1);
    }
    const auto& [units, side, origin, bottom, smd, th, dnp] = fields;
    if ((units != "mm" && units != "in") ||
        (side != "all" && side != "front" && side != "back") ||
        (origin != "board" && origin != "drill") ||
        (bottom != "normal" && bottom != "negate") ||
        (smd != "all" && smd != "smd") ||
        (th != "include" && th != "exclude") ||
        (dnp != "include" && dnp != "exclude")) return {};
    return Profile{units == "in", origin == "drill", bottom == "negate", smd == "smd",
                   th == "exclude", dnp == "exclude", side};
}

// Keep nine decimal places in the source unit. The comparison uses 10^-10
// mm or degrees so both half a last digit and the factor 25.4 are exact.
// Bound each magnitude below 10^7 before scaling so sums fit in int64_t.
struct Decimal {
    std::int64_t value, step;
};

std::optional<Decimal> decimal(std::string_view s) {
    const bool negative = s.starts_with('-');
    if (negative || s.starts_with('+')) s.remove_prefix(1);
    if (s.empty() || s.front() == '.' || s.back() == '.') return {};
    std::int64_t value = 0, step = 1'000'000'000;
    bool fraction = false;
    for (char c : s) {
        if (c == '.' && !fraction) {
            fraction = true;
            continue;
        }
        if (c < '0' || c > '9') return {};
        if (fraction) step /= 10;
        if (!step || (!fraction && value >= 1'000'000)) return {};
        value = value * 10 + (c - '0');
    }
    return Decimal{(negative ? -value : value) * step, step};
}

std::string exclusion(const AssemblyPart& p, const KiCadSExpr& node, const Profile& profile) {
    // The BOM can have a different DNP policy from the position export.
    if (p.exclude_from_pos_files) return p.position_source;
    if (profile.exclude_dnp && p.dnp) return "DNP";
    if ((profile.side == "front" && p.layer == "B.Cu") ||
        (profile.side == "back" && p.layer == "F.Cu")) return "Side filter";
    if (profile.smd_only) {
        const auto* attr = node.find("attr");
        if (!attr || std::none_of(attr->items.begin(), attr->items.end(),
                                  [](const auto& a) { return a.atom == "smd"; })) return "SMD only";
    }
    if (profile.exclude_th) {
        for (const auto* pad : node.find_all("pad")) {
            const auto& type = pad->atom_at(2);
            if (type == "thru_hole" || type == "np_thru_hole") return "Through-hole pad";
        }
    }
    return {};
}

}  // namespace

PickAndPlaceReport audit_pick_and_place(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                        const PickAndPlaceOptions& options) {
    return detail::check_positions(pcb, assembly, options, nullptr);
}

PickAndPlaceReport detail::check_positions(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                            const PickAndPlaceOptions& options, PositionSamples* samples) {
    PickAndPlaceReport result;
    result.profile = options.profile;
    result.csv_sha256 = input_sha256(options.csv);
    auto add = [&](Issue issue, const AssemblyPart* part, const std::string& ref, std::size_t row,
                   std::string message, std::optional<double> error = {}, std::optional<double> limit = {},
                   std::string units = "") {
        if (issue != Issue::Unassessed) result.status = "violated";
        else if (result.status == "verified") result.status = "unassessed";
        result.findings.push_back({issue, part ? part->object_id : make_board_scope_object_id("position|" + ref),
                                   ref, std::move(message), row, error, limit, std::move(units)});
    };
    const auto profile = parse_profile(options.profile);
    if (!profile || assembly.board_sha256 != input_sha256(pcb.raw_text)) {
        add(Issue::Unassessed, nullptr, "", 0, !profile ? "Incomplete or unknown position export profile"
                                                        : "Assembly list belongs to another board");
        return result;
    }
    OrientationTable table;
    if (options.orientations_json) {
        result.orientations_sha256 = input_sha256(*options.orientations_json);
        if (!parse_orientations(*options.orientations_json, profile->negate, table, result.assembler)) {
            add(Issue::Unassessed, nullptr, "", 0, "orientation_unverified: invalid table or bottom convention");
            return result;
        }
    }
    std::int64_t ox = 0, oy = 0;
    if (const auto* setup = pcb.root.find("setup"); profile->drill && setup) {
        if (const auto* aux = setup->find("aux_axis_origin")) {
            const auto x = decimal(aux->atom_at(1)), y = decimal(aux->atom_at(2));
            if (!x || !y) {
                add(Issue::Unassessed, nullptr, "", 0, "Invalid drill origin");
                return result;
            }
            ox = x->value;
            oy = y->value;
        }
    }
    std::vector<detail::Row> rows;
    try {
        rows = detail::read_csv(options.csv, "position CSV", true);
    } catch (const std::invalid_argument& e) {
        add(Issue::Unassessed, nullptr, "", 0, e.what());
        return result;
    }
    if (rows.empty() || rows.front() != detail::Row{"Ref", "Val", "Package", "PosX", "PosY", "Rot", "Side"}) {
        add(Issue::Unassessed, nullptr, "", 1, "Expected the KiCad position CSV header");
        return result;
    }

    struct Entry {
        const AssemblyPart* part;
        const KiCadSExpr* node;
        std::string excluded;
    };
    std::map<std::string, Entry> parts;
    for (const auto& part : assembly.parts) {
        const auto index = part.top_level_index;
        const auto* node = pcb.root.is_list && index > 0 && index < pcb.root.size()
                               ? &pcb.root.items[index] : nullptr;
        if (!node || (node->head() != "footprint" && node->head() != "module")) {
            add(Issue::Unassessed, &part, part.reference, 0, "Missing footprint source node");
            parts[part.reference] = {};
            continue;
        }

        // Excluded graphics can share a reference with each other or a fitted part.
        // Keep a reason for unexpected rows, but never select an arbitrary object.
        const auto reason = exclusion(part, *node, *profile);
        auto [it, inserted] = parts.emplace(part.reference, Entry{&part, node, reason});
        if (inserted) continue;
        auto& entry = it->second;
        if (!reason.empty()) {
            if (!entry.excluded.empty()) entry = {nullptr, nullptr, "Multiple excluded footprints"};
        } else if (!entry.excluded.empty()) {
            entry = {&part, node, {}};
        } else {
            add(Issue::Unassessed, &part, part.reference, 0, "Ambiguous board reference");
            entry = {};
        }
    }
    for (auto& [ref, entry] : parts) {
        if (!entry.part || !entry.excluded.empty()) continue;
        if (ref.empty() || (entry.part->layer != "F.Cu" && entry.part->layer != "B.Cu")) {
            add(Issue::Unassessed, entry.part, ref, 0, "Missing board reference or side");
            entry = {};
        } else {
            ++result.expected;
            if (samples && !entry.part->dnp) (*samples)[ref].part = entry.part;
        }
    }
    std::set<std::string> seen;
    bool complete = true;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.size() == 1 && row.front().empty()) continue;
        const auto& ref = row.front();
        const auto it = parts.find(ref);
        const auto* part = it == parts.end() ? nullptr : it->second.part;
        auto fault = [&](Issue issue, const std::string& message) { add(issue, part, ref, i + 1, message); };
        const bool duplicate = !ref.empty() && !seen.insert(ref).second;
        if (duplicate) fault(Issue::Duplicate, "Repeated position reference");
        if (ref.empty() || row.size() != 7) {
            complete = false;
            fault(Issue::Unassessed, "Invalid position reference or row width");
            continue;
        }
        if (duplicate) continue;
        if (it == parts.end()) {
            fault(Issue::Extra, "No such board reference");
            continue;
        }
        if (!it->second.excluded.empty()) {
            fault(Issue::Excluded, it->second.excluded);
            continue;
        }
        if (!part) continue;
        ++result.matched;
        const auto package = part->package.substr(part->package.rfind(':') + 1);
        if (package.empty()) fault(Issue::Unassessed, "Missing board package");
        else if (row[2] != package) fault(Issue::Package, "Expected " + package + ", got " + row[2]);
        const bool back = part->layer == "B.Cu";
        auto* sample = samples && !part->dnp ? &samples->at(ref) : nullptr;
        if (sample) {
            sample->row = i + 1;
            sample->negate_x = back && profile->negate;
        }
        const std::string side = back ? "bottom" : "top";
        if (row[6] != side) fault(Issue::Side, "Expected " + side + ", got " + row[6]);

        // Use the board anchor tokens, never the centroid of the pads. Transform
        // the position into the board's Y-down frame before taking CSV minus board.
        const auto* at = it->second.node->find("at");
        if (!at || at->size() < 3) {
            fault(Issue::Unassessed, "Missing footprint anchor");
            continue;
        }
        auto check = [&](Issue issue, std::size_t column, std::string_view board_value, std::int64_t origin,
                         bool reflect) {
            const auto printed = decimal(row[column]), board = decimal(board_value);
            if (!printed || !board) {
                fault(Issue::Unassessed, "Invalid decimal for " + rows.front()[column]);
                return;
            }
            const bool rotation = issue == Issue::Rotation;
            const int scale = !rotation && profile->inches ? 254 : 10;
            auto delta = (reflect ? -scale : scale) * printed->value + 10 * (origin - board->value);
            if (rotation) {
                constexpr std::int64_t turn = 360 * 10'000'000'000LL;
                delta %= turn;
                if (delta > turn / 2) delta -= turn;
                if (delta < -turn / 2) delta += turn;
            }
            if (sample && !rotation) {
                auto& axis = issue == Issue::X ? sample->displacement_um.x : sample->displacement_um.y;
                axis = static_cast<double>(delta) / 1e7;
            }
            // The panel file uses exact mm and degree tokens, even for whole numbers.
            const auto limit = options.orientations_json && (rotation || !profile->inches)
                                   ? 0 : scale * printed->step / 2;
            if (delta < -limit || delta > limit)
                add(issue, part, ref, i + 1, rows.front()[column] + " outside rounding limit",
                    static_cast<double>(delta) / 1e10, static_cast<double>(limit) / 1e10, rotation ? "deg" : "mm");
        };
        check(Issue::X, 3, at->atom_at(1), ox, back && profile->negate);
        check(Issue::Y, 4, at->atom_at(2), oy, true);
        const auto angle = at->size() > 3 ? at->atom_at(3) : "0";
        std::int64_t correction = 0;
        const bool mirror = options.orientations_json && back && profile->negate;
        if (options.orientations_json) {
            const auto match = table.find({part->package, part->mpn});
            const auto pads = it->second.node->find_all("pad");
            if (match == table.end() || std::count_if(pads.begin(), pads.end(), [&](const auto* pad) {
                    return pad->atom_at(1) == match->second.pin && pad->find("at");
                }) != 1) {
                fault(Issue::Unassessed, "orientation_unverified: missing mapping or unique polarity pad");
                continue;
            }
            // Undo the assembler offset, the bottom X reflection and the IPC zero.
            const auto& entry = match->second;
            correction = (entry.zero + (mirror ? 180 + entry.offset : -entry.offset)) * 1'000'000'000LL;
        }
        check(Issue::Rotation, 5, angle == "unlocked" ? "0" : angle, correction, mirror);
    }
    for (const auto& [ref, entry] : parts)
        if (entry.part && entry.excluded.empty() && !seen.contains(ref))
            add(complete ? Issue::Missing : Issue::Unassessed, entry.part, ref, 0,
                complete ? "Missing position reference" : "Incomplete position data");
    return result;
}

}  // namespace kr
