// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/swap_change_record.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/board_input.hpp"
#include "kr/sexpr.hpp"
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

std::string json_str(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (u < 0x20u) {
            out += "\\u00";
            out += kHex[u >> 4];
            out += kHex[u & 15u];
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

std::string pad_text(const SwapPad& pad) { return pad.first + ":" + pad.second; }

SwapPad parse_pad_spec(const std::string& spec, std::string_view path) {
    const auto colon = spec.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == spec.size())
        bad_field(path, "expected REF:PAD, for example U1:2");
    return {spec.substr(0, colon), spec.substr(colon + 1)};
}

std::string require_string(const Json& value, std::string_view path, bool allow_empty = true) {
    if (value.kind != Json::Kind::String) bad_field(path, "expected a string");
    if (!allow_empty && value.str_val.empty()) bad_field(path, "expected a non-empty string");
    return value.str_val;
}

bool require_bool(const Json& value, std::string_view path) {
    if (value.kind != Json::Kind::Bool) bad_field(path, "expected true or false");
    return value.bool_val;
}

const std::vector<Json>& require_array(const Json& value, std::string_view path) {
    if (value.kind != Json::Kind::Array) bad_field(path, "expected an array");
    return value.arr_val;
}

std::string quote_ses_pin_part(const std::string& part, const char* what) {
    if (part.empty()) throw std::invalid_argument(std::string("cannot format Specctra pin reference: empty ") + what);
    bool needs_quote = false;
    for (const char c : part) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || u < 0x20u || u == 0x7Fu)
            throw std::invalid_argument("cannot format Specctra pin reference '" + part +
                                        "': contains double quote or control character");
        if (c == '-' || c == ' ' || c == '\t' || c == '(' || c == ')') needs_quote = true;
    }
    if (!needs_quote) return part;
    return "\"" + part + "\"";
}

SwapPad parse_ses_pin_node(const SNode& node) {
    if (node.is_list)
        throw std::invalid_argument("was_is pin reference must be an atom (line " + std::to_string(node.line) + ")");
    const std::string& atom = node.atom;
    std::size_t dash = std::string::npos;
    if (node.pin_dash > 0 && static_cast<std::size_t>(node.pin_dash) + 1 < atom.size()) {
        dash = static_cast<std::size_t>(node.pin_dash);
    } else if (!node.quoted) {
        dash = atom.rfind('-');
    }
    if (dash == std::string::npos || dash == 0 || dash + 1 >= atom.size())
        throw std::invalid_argument("invalid was_is pin reference '" + atom + "' (line " + std::to_string(node.line) +
                                    ")");
    return {atom.substr(0, dash), atom.substr(dash + 1)};
}

std::vector<std::string> forward_procedure_steps() {
    return {
        "Open KiCad 10.0.9 Schematic Editor. Select Preferences > Preferences > Schematic Editor > Editing Options, "
        "and turn on 'Allow unconstrained pin swaps'.",
        "Apply this change record to the board file with --apply-swap-record (or use the board written by "
        "--swap-change-record with --output).",
        "In KiCad 10.0.9, select Tools > Update Schematic from PCB. Turn on net-label updates, and select 'Prefer "
        "symbol pin swaps over label swaps' (and 'Prefer symbol unit swaps over label swaps' for multi-unit parts).",
        "Select Update Schematic, inspect the change list, and save the schematic.",
        "Export the schematic netlist with: kicad-cli sch export netlist --format kicadsexpr --output <project>.net "
        "<project>.kicad_sch.",
        "Compare the schematic netlist with the board using --compare-schematic-netlist <project>.net, and run "
        "kicad-cli pcb drc --schematic-parity.",
    };
}

std::vector<std::string> inverse_procedure_steps() {
    return {
        "Apply the inverse record to the board file with --revert-swap-record to restore the initial pad nets.",
        "In KiCad 10.0.9, select Tools > Update Schematic from PCB with the same swap options, inspect the change "
        "list, and save the schematic.",
        "Export the schematic netlist with kicad-cli sch export netlist --format kicadsexpr, then run "
        "--compare-schematic-netlist and kicad-cli pcb drc --schematic-parity.",
    };
}

std::string footprint_reference_from_sexpr(const KiCadSExpr& fp) {
    for (const auto* prop : fp.find_all("property")) {
        if (prop->size() >= 3 && !prop->items[1].is_list && !prop->items[2].is_list &&
            prop->items[1].atom == "Reference") {
            return prop->items[2].atom;
        }
    }
    for (const auto* txt : fp.find_all("fp_text")) {
        if (txt->size() >= 3 && !txt->items[1].is_list && !txt->items[2].is_list &&
            txt->items[1].atom == "reference") {
            return txt->items[2].atom;
        }
    }
    return {};
}

// Find every target pad whose original `.kicad_pcb` representation omits the `(net ...)` clause.
std::vector<SwapPad> find_omitted_net_clause_pads(std::string_view pcb_text,
                                                  const std::vector<PinFinalAssignment>& assignments) {
    std::set<SwapPad> wanted;
    for (const auto& a : assignments) wanted.insert({a.ref, a.pad});
    if (wanted.empty() || pcb_text.empty()) return {};

    const KiCadSExpr root = parse_kicad_sexpr(pcb_text);
    // Only KiCad 10 named-net boards omit `(net ...)` on netless pads cleanly.
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto& item = root.items[i];
        if (item.is_list && item.head() == "net" && item.size() >= 3 && !item.items[1].is_list) {
            double id_num = 0.0;
            if (parse_number(item.items[1].atom, id_num)) return {};
        }
    }

    std::set<SwapPad> omitted;
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto& item = root.items[i];
        if (!item.is_list) continue;
        if (item.head() != "footprint" && item.head() != "module") continue;
        const std::string ref = footprint_reference_from_sexpr(item);
        if (ref.empty()) continue;
        for (const auto* padn : item.find_all("pad")) {
            if (padn->size() < 2 || padn->items[1].is_list) continue;
            const SwapPad key{ref, padn->items[1].atom};
            if (!wanted.contains(key)) continue;
            if (padn->find("net") == nullptr) omitted.insert(key);
        }
    }
    return {omitted.begin(), omitted.end()};
}

// Remove an empty `(net "")` clause from listed pads when restoring a KiCad 10 board
// whose original pads omitted `(net ...)`.
std::string strip_omitted_empty_net_clauses(std::string_view pcb_text, const std::vector<SwapPad>& omit_pads) {
    if (omit_pads.empty()) return std::string(pcb_text);
    const std::set<SwapPad> wanted(omit_pads.begin(), omit_pads.end());
    const KiCadSExpr root = parse_kicad_sexpr(pcb_text);

    struct EraseSpan {
        std::size_t start = 0;
        std::size_t end = 0;
    };
    std::vector<EraseSpan> spans;

    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto& item = root.items[i];
        if (!item.is_list) continue;
        if (item.head() != "footprint" && item.head() != "module") continue;
        const std::string ref = footprint_reference_from_sexpr(item);
        if (ref.empty()) continue;
        for (const auto* padn : item.find_all("pad")) {
            if (padn->size() < 2 || padn->items[1].is_list) continue;
            const SwapPad key{ref, padn->items[1].atom};
            if (!wanted.contains(key)) continue;
            const auto* netn = padn->find("net");
            if (!netn) continue;
            // Only remove when the net is actually empty.
            bool is_empty_net = false;
            if (netn->size() == 2 && !netn->items[1].is_list && netn->items[1].atom.empty()) {
                is_empty_net = true;
            } else if (netn->size() == 3 && !netn->items[2].is_list && netn->items[2].atom.empty()) {
                is_empty_net = true;
            }
            if (!is_empty_net) continue;
            std::size_t erase_start = netn->byte_start;
            if (erase_start > 0 && pcb_text[erase_start - 1] == ' ') --erase_start;
            spans.push_back({erase_start, netn->byte_end});
        }
    }

    if (spans.empty()) return std::string(pcb_text);
    std::sort(spans.begin(), spans.end(), [](const EraseSpan& a, const EraseSpan& b) {
        return std::tie(a.start, a.end) < std::tie(b.start, b.end);
    });
    std::string out;
    out.reserve(pcb_text.size());
    std::size_t cursor = 0;
    for (const auto& sp : spans) {
        if (sp.start < cursor) continue;
        out.append(pcb_text.data() + cursor, sp.start - cursor);
        cursor = sp.end;
    }
    out.append(pcb_text.data() + cursor, pcb_text.size() - cursor);
    return out;
}

template <typename Rows, typename Write>
void write_json_array(std::ostream& os, const Rows& rows, const char* indent, Write write) {
    os << "[";
    const char* sep = "\n";
    for (const auto& row : rows) {
        os << sep << indent << "  ";
        write(row);
        sep = ",\n";
    }
    if (!rows.empty()) os << "\n" << indent;
    os << "]";
}

void write_direction_json(std::ostream& os, const SwapChangeDirection& dir) {
    os << "{\n";
    os << "    \"permutation\": {\n";
    os << "      \"schema_version\": 1,\n";
    os << "      \"moves\": ";
    write_json_array(os, dir.moves, "      ", [&](const SwapMove& m) {
        os << "{\"from\": " << json_str(pad_text(m.from)) << ", \"to\": " << json_str(pad_text(m.to)) << "}";
    });
    os << "\n    },\n";
    os << "    \"final_assignments\": ";
    write_json_array(os, dir.final_assignments, "    ", [&](const PinFinalAssignment& a) {
        os << "{\"ref\": " << json_str(a.ref) << ", \"pad\": " << json_str(a.pad)
           << ", \"old_net\": " << json_str(a.old_net) << ", \"new_net\": " << json_str(a.new_net) << "}";
    });
    os << ",\n";
    os << "    \"omit_net_clause_pads\": ";
    write_json_array(os, dir.omit_net_clause_pads, "    ", [&](const SwapPad& p) {
        os << json_str(pad_text(p));
    });
    os << ",\n";
    os << "    \"was_is_ses\": " << json_str(dir.was_is_ses) << ",\n";
    os << "    \"procedure\": ";
    write_json_array(os, dir.procedure, "    ", [&](const std::string& step) {
        os << json_str(step);
    });
    os << "\n  }";
}

SwapChangeDirection parse_direction_json(const Json& value, std::string_view path) {
    object_with_keys(value, path, {"permutation", "final_assignments", "omit_net_clause_pads", "was_is_ses", "procedure"});
    SwapChangeDirection dir;

    const auto& perm = object_with_keys(field(value, path, "permutation"), std::string(path) + ".permutation",
                                        {"schema_version", "moves"});
    const auto& pver = field(perm, std::string(path) + ".permutation", "schema_version");
    if (pver.kind != Json::Kind::Number || pver.num_val != 1.0)
        bad_field(std::string(path) + ".permutation.schema_version", "expected 1");
    const auto& moves_arr = require_array(field(perm, std::string(path) + ".permutation", "moves"),
                                          std::string(path) + ".permutation.moves");
    for (std::size_t i = 0; i < moves_arr.size(); ++i) {
        const std::string mp = std::string(path) + ".permutation.moves[" + std::to_string(i) + "]";
        const auto& m = object_with_keys(moves_arr[i], mp, {"from", "to"});
        dir.moves.push_back({parse_pad_spec(require_string(field(m, mp, "from"), mp + ".from", false), mp + ".from"),
                             parse_pad_spec(require_string(field(m, mp, "to"), mp + ".to", false), mp + ".to")});
    }

    const auto& assign_arr =
        require_array(field(value, path, "final_assignments"), std::string(path) + ".final_assignments");
    for (std::size_t i = 0; i < assign_arr.size(); ++i) {
        const std::string ap = std::string(path) + ".final_assignments[" + std::to_string(i) + "]";
        const auto& a = object_with_keys(assign_arr[i], ap, {"ref", "pad", "old_net", "new_net"});
        dir.final_assignments.push_back({require_string(field(a, ap, "ref"), ap + ".ref", false),
                                         require_string(field(a, ap, "pad"), ap + ".pad", false),
                                         require_string(field(a, ap, "old_net"), ap + ".old_net", true),
                                         require_string(field(a, ap, "new_net"), ap + ".new_net", true)});
    }

    if (const auto it = value.obj_val.find("omit_net_clause_pads"); it != value.obj_val.end()) {
        const auto& omit_arr = require_array(it->second, std::string(path) + ".omit_net_clause_pads");
        for (std::size_t i = 0; i < omit_arr.size(); ++i) {
            const std::string op = std::string(path) + ".omit_net_clause_pads[" + std::to_string(i) + "]";
            dir.omit_net_clause_pads.push_back(parse_pad_spec(require_string(omit_arr[i], op, false), op));
        }
    }

    if (const auto it = value.obj_val.find("was_is_ses"); it != value.obj_val.end()) {
        dir.was_is_ses = require_string(it->second, std::string(path) + ".was_is_ses", true);
    }
    if (const auto it = value.obj_val.find("procedure"); it != value.obj_val.end()) {
        const auto& proc_arr = require_array(it->second, std::string(path) + ".procedure");
        for (std::size_t i = 0; i < proc_arr.size(); ++i) {
            const std::string pp = std::string(path) + ".procedure[" + std::to_string(i) + "]";
            dir.procedure.push_back(require_string(proc_arr[i], pp, false));
        }
    }
    return dir;
}

SwapRefusalCode parse_refusal_code_string(const std::string& code, std::string_view path) {
    for (int i = 0; i <= static_cast<int>(SwapRefusalCode::ChannelUnequal); ++i) {
        const auto c = static_cast<SwapRefusalCode>(i);
        if (code == swap_refusal_code_name(c)) return c;
    }
    bad_field(path, "unknown swap refusal code '" + code + "'");
}

bool is_unconnected_net(std::string_view net) {
    return net.empty() || net.starts_with("unconnected-(");
}

}  // namespace

std::string format_ses_pin_ref(const SwapPad& pad) {
    return quote_ses_pin_part(pad.first, "component reference") + "-" + quote_ses_pin_part(pad.second, "pin number");
}

std::string format_ses_was_is(const std::vector<SwapMove>& moves) {
    std::vector<SwapMove> canonical;
    canonical.reserve(moves.size());
    for (const auto& m : moves) {
        if (m.from != m.to) canonical.push_back(m);
    }
    if (canonical.empty()) return {};
    std::sort(canonical.begin(), canonical.end());
    canonical.erase(std::unique(canonical.begin(), canonical.end()), canonical.end());

    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "  (was_is\n";
    for (const auto& m : canonical) {
        os << "    (pins " << format_ses_pin_ref(m.from) << " " << format_ses_pin_ref(m.to) << ")\n";
    }
    os << "  )\n";
    return os.str();
}

std::vector<SwapMove> parse_ses_was_is(std::string_view ses_text) {
    const SNode root = parse_sexpr(ses_text);
    const SNode* was_is = nullptr;
    if (root.head() == "was_is" || root.head() == "WAS_IS") {
        was_is = &root;
    } else if (root.head() == "session" || root.head() == "SESSION") {
        was_is = root.find("was_is");
        if (!was_is) was_is = root.find("WAS_IS");
        if (!was_is) return {};
    } else {
        throw std::invalid_argument("expected (session ...) or (was_is ...), found (" + root.head() + " ...)");
    }

    std::vector<SwapMove> moves;
    for (std::size_t i = 1; i < was_is->size(); ++i) {
        const SNode& child = was_is->items[i];
        if (!child.is_list) {
            throw std::invalid_argument("unexpected atom inside (was_is ...) at line " + std::to_string(child.line));
        }
        if (child.head() != "pins" && child.head() != "PINS") {
            throw std::invalid_argument("unsupported clause (" + child.head() + " ...) inside (was_is ...)");
        }
        if (child.size() != 3) {
            throw std::invalid_argument("expected (pins <from> <to>) inside (was_is ...) at line " +
                                        std::to_string(child.line));
        }
        SwapMove m{parse_ses_pin_node(child.items[1]), parse_ses_pin_node(child.items[2])};
        if (m.from != m.to) moves.push_back(std::move(m));
    }
    std::sort(moves.begin(), moves.end());
    moves.erase(std::unique(moves.begin(), moves.end()), moves.end());
    return moves;
}

std::string apply_swap_direction_to_pcb_text(std::string_view pcb_text, const SwapChangeDirection& direction,
                                             bool allow_routed_pads) {
    if (direction.final_assignments.empty()) return std::string(pcb_text);
    PinSwapPlan plan;
    plan.final_assignments = direction.final_assignments;
    std::string updated = apply_pin_swaps_to_pcb_text(pcb_text, plan, nullptr, allow_routed_pads);
    if (!direction.omit_net_clause_pads.empty()) {
        updated = strip_omitted_empty_net_clauses(updated, direction.omit_net_clause_pads);
    }
    return updated;
}

SwapChangeRecord build_swap_change_record(const KiCadPcb& pcb, const SwapRecord& verified_record,
                                          std::string* updated_pcb_text_out, bool allow_routed_pads) {
    SwapChangeRecord record;
    record.board_sha256_before = pcb.raw_text.empty() ? std::string{} : input_sha256(pcb.raw_text);
    if (!verified_record.accepted) {
        record.accepted = false;
        record.refusals = verified_record.refusals;
        return record;
    }

    SwapChangeDirection fwd;
    fwd.moves = verified_record.moves;
    std::sort(fwd.moves.begin(), fwd.moves.end());
    fwd.final_assignments = verified_record.final_assignments;
    std::sort(fwd.final_assignments.begin(), fwd.final_assignments.end(),
              [](const PinFinalAssignment& a, const PinFinalAssignment& b) {
                  return std::tie(a.ref, a.pad) < std::tie(b.ref, b.pad);
              });
    fwd.was_is_ses = format_ses_was_is(fwd.moves);
    fwd.procedure = forward_procedure_steps();

    SwapChangeDirection inv;
    inv.moves = verified_record.inverse;
    std::sort(inv.moves.begin(), inv.moves.end());
    inv.final_assignments.reserve(fwd.final_assignments.size());
    for (const auto& a : fwd.final_assignments) {
        inv.final_assignments.push_back({a.ref, a.pad, a.new_net, a.old_net});
    }
    inv.omit_net_clause_pads = find_omitted_net_clause_pads(pcb.raw_text, fwd.final_assignments);
    inv.was_is_ses = format_ses_was_is(inv.moves);
    inv.procedure = inverse_procedure_steps();

    if (!pcb.raw_text.empty()) {
        const std::string swapped_text = apply_swap_direction_to_pcb_text(pcb.raw_text, fwd, allow_routed_pads);
        const std::string restored_text = apply_swap_direction_to_pcb_text(swapped_text, inv, allow_routed_pads);
        if (restored_text != pcb.raw_text) {
            record.accepted = false;
            record.refusals.push_back({SwapRefusalCode::InverseFailed, "", "board",
                                       "Applying the forward record and the inverse record did not restore the board "
                                       "file byte-for-byte."});
            return record;
        }
        record.board_sha256_after = input_sha256(swapped_text);
        if (updated_pcb_text_out) *updated_pcb_text_out = swapped_text;
    }

    record.forward = std::move(fwd);
    record.inverse = std::move(inv);
    record.accepted = true;
    return record;
}

std::string format_swap_change_record_json(const SwapChangeRecord& record) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << record.schema_version << ",\n";
    os << "  \"kicad_version\": " << json_str(record.kicad_version) << ",\n";
    os << "  \"back_annotation_method\": " << json_str(record.back_annotation_method) << ",\n";
    os << "  \"accepted\": " << (record.accepted ? "true" : "false") << ",\n";
    os << "  \"board_sha256_before\": " << json_str(record.board_sha256_before) << ",\n";
    os << "  \"board_sha256_after\": " << json_str(record.board_sha256_after) << ",\n";
    os << "  \"forward\": ";
    if (record.accepted) write_direction_json(os, record.forward);
    else os << "null";
    os << ",\n";
    os << "  \"inverse\": ";
    if (record.accepted) write_direction_json(os, record.inverse);
    else os << "null";
    os << ",\n";
    os << "  \"final_assignments\": ";
    const std::vector<PinFinalAssignment> empty_assign;
    const auto& top_assign = record.accepted ? record.forward.final_assignments : empty_assign;
    write_json_array(os, top_assign, "  ", [&](const PinFinalAssignment& a) {
        os << "{\"ref\": " << json_str(a.ref) << ", \"pad\": " << json_str(a.pad)
           << ", \"old_net\": " << json_str(a.old_net) << ", \"new_net\": " << json_str(a.new_net) << "}";
    });
    os << ",\n";
    os << "  \"refusals\": ";
    write_json_array(os, record.refusals, "  ", [&](const SwapRefusal& r) {
        os << "{\"code\": " << json_str(swap_refusal_code_name(r.code)) << ", \"group\": " << json_str(r.group)
           << ", \"object\": " << json_str(r.object) << ", \"message\": " << json_str(r.message) << "}";
    });
    os << "\n}\n";
    return os.str();
}

SwapChangeRecord parse_swap_change_record_json(std::string_view json_text) {
    Json root;
    std::string err;
    if (!detail::StrictJsonParser(json_text).parse(root, err))
        bad_field("swap change record", err);
    object_with_keys(root, "swap change record",
                     {"schema_version", "kicad_version", "back_annotation_method", "accepted",
                      "board_sha256_before", "board_sha256_after", "forward", "inverse",
                      "final_assignments", "refusals"});
    const auto& ver = field(root, "swap change record", "schema_version");
    if (ver.kind != Json::Kind::Number || ver.num_val != 1.0)
        bad_field("swap change record.schema_version", "expected 1");

    SwapChangeRecord rec;
    rec.kicad_version = require_string(field(root, "swap change record", "kicad_version"),
                                       "swap change record.kicad_version", false);
    rec.back_annotation_method = require_string(field(root, "swap change record", "back_annotation_method"),
                                                "swap change record.back_annotation_method", false);
    rec.accepted = require_bool(field(root, "swap change record", "accepted"), "swap change record.accepted");
    if (const auto it = root.obj_val.find("board_sha256_before"); it != root.obj_val.end()) {
        rec.board_sha256_before = require_string(it->second, "swap change record.board_sha256_before", true);
    }
    if (const auto it = root.obj_val.find("board_sha256_after"); it != root.obj_val.end()) {
        rec.board_sha256_after = require_string(it->second, "swap change record.board_sha256_after", true);
    }

    const auto& fwd_val = field(root, "swap change record", "forward");
    const auto& inv_val = field(root, "swap change record", "inverse");
    if (rec.accepted) {
        rec.forward = parse_direction_json(fwd_val, "swap change record.forward");
        rec.inverse = parse_direction_json(inv_val, "swap change record.inverse");
    } else {
        if (fwd_val.kind != Json::Kind::Null)
            bad_field("swap change record.forward", "expected null on a refused record");
        if (inv_val.kind != Json::Kind::Null)
            bad_field("swap change record.inverse", "expected null on a refused record");
    }

    if (const auto it = root.obj_val.find("refusals"); it != root.obj_val.end()) {
        const auto& ref_arr = require_array(it->second, "swap change record.refusals");
        for (std::size_t i = 0; i < ref_arr.size(); ++i) {
            const std::string rp = "swap change record.refusals[" + std::to_string(i) + "]";
            const auto& r = object_with_keys(ref_arr[i], rp, {"code", "group", "object", "message"});
            rec.refusals.push_back({parse_refusal_code_string(require_string(field(r, rp, "code"), rp + ".code", false),
                                                              rp + ".code"),
                                    require_string(field(r, rp, "group"), rp + ".group", true),
                                    require_string(field(r, rp, "object"), rp + ".object", true),
                                    require_string(field(r, rp, "message"), rp + ".message", true)});
        }
    }
    return rec;
}

std::vector<SwapMove> parse_swap_was_is_json(std::string_view json_text) {
    Json root;
    std::string err;
    if (!detail::StrictJsonParser(json_text).parse(root, err) || root.kind != Json::Kind::Object)
        bad_field("swap was_is", err.empty() ? "expected a JSON object" : err);

    if (root.obj_val.contains("forward")) {
        const SwapChangeRecord rec = parse_swap_change_record_json(json_text);
        if (!rec.accepted)
            throw std::invalid_argument("swap was_is: cannot emit (was_is ...) from a refused change record");
        return rec.forward.moves;
    }
    if (root.obj_val.contains("accepted") && root.obj_val.contains("permutation")) {
        // Accept Item 256 format_swap_record_json() directly as well.
        const auto& acc = field(root, "swap record", "accepted");
        if (!require_bool(acc, "swap record.accepted"))
            throw std::invalid_argument("swap was_is: cannot emit (was_is ...) from a refused swap record");
        const auto& perm = field(root, "swap record", "permutation");
        object_with_keys(perm, "swap record.permutation", {"schema_version", "moves"});
        const auto& moves_arr = require_array(field(perm, "swap record.permutation", "moves"),
                                              "swap record.permutation.moves");
        std::vector<SwapMove> moves;
        for (std::size_t i = 0; i < moves_arr.size(); ++i) {
            const std::string mp = "swap record.permutation.moves[" + std::to_string(i) + "]";
            const auto& m = object_with_keys(moves_arr[i], mp, {"from", "to"});
            moves.push_back({parse_pad_spec(require_string(field(m, mp, "from"), mp + ".from", false), mp + ".from"),
                             parse_pad_spec(require_string(field(m, mp, "to"), mp + ".to", false), mp + ".to")});
        }
        return moves;
    }
    return parse_swap_permutation_json(json_text);
}

// ---------------------------------------------------------------------------
// Post-apply schematic netlist vs board comparison
// ---------------------------------------------------------------------------

const char* schematic_board_diff_label(SchematicBoardDiffKind kind) {
    switch (kind) {
        case SchematicBoardDiffKind::NetMismatch: return "net_mismatch";
        case SchematicBoardDiffKind::OnlyInSchematic: return "only_in_schematic";
        case SchematicBoardDiffKind::OnlyInBoard: return "only_in_board";
        case SchematicBoardDiffKind::BoardPadAmbiguous: return "board_pad_ambiguous";
    }
    return "net_mismatch";
}

SchematicNetlist parse_kicad_schematic_netlist(std::string_view netlist_text) {
    const KiCadSExpr root = parse_kicad_sexpr(netlist_text);
    if (root.head() != "export") {
        throw std::invalid_argument("KiCad schematic netlist must start with (export ...), found (" + root.head() +
                                    " ...)");
    }

    SchematicNetlist out;
    if (const auto* ver = root.find("version"); ver && ver->size() >= 2 && !ver->items[1].is_list) {
        out.version = ver->items[1].atom;
    }
    if (const auto* design = root.find("design")) {
        if (const auto* src = design->find("source"); src && src->size() >= 2 && !src->items[1].is_list) {
            out.source = src->items[1].atom;
        }
        if (const auto* tool = design->find("tool"); tool && tool->size() >= 2 && !tool->items[1].is_list) {
            out.tool = tool->items[1].atom;
        }
    }

    const auto* nets = root.find("nets");
    if (!nets) throw std::invalid_argument("KiCad schematic netlist is missing the (nets ...) section");

    for (const auto* netn : nets->find_all("net")) {
        const auto* namen = netn->find("name");
        if (!namen || namen->size() < 2 || namen->items[1].is_list) {
            throw std::invalid_argument("KiCad schematic netlist has a (net ...) entry without a name");
        }
        const std::string& net_name = namen->items[1].atom;
        for (const auto* noden : netn->find_all("node")) {
            const auto* refn = noden->find("ref");
            const auto* pinn = noden->find("pin");
            if (!refn || refn->size() < 2 || refn->items[1].is_list ||
                !pinn || pinn->size() < 2 || pinn->items[1].is_list) {
                throw std::invalid_argument("KiCad schematic netlist has a (node ...) entry without ref and pin");
            }
            SchematicNetlistPin entry;
            entry.ref = refn->items[1].atom;
            entry.pin = pinn->items[1].atom;
            entry.net = net_name;
            if (const auto* fn = noden->find("pinfunction"); fn && fn->size() >= 2 && !fn->items[1].is_list) {
                entry.pinfunction = fn->items[1].atom;
            }
            if (const auto* pt = noden->find("pintype"); pt && pt->size() >= 2 && !pt->items[1].is_list) {
                entry.pintype = pt->items[1].atom;
            }
            const SwapPad key{entry.ref, entry.pin};
            const auto [it, inserted] = out.pins.emplace(key, std::move(entry));
            if (!inserted && it->second.net != net_name) {
                throw std::invalid_argument("KiCad schematic netlist assigns pin " + pad_text(key) +
                                            " to two different nets: '" + it->second.net + "' and '" + net_name + "'");
            }
        }
    }
    return out;
}

SchematicBoardComparison compare_schematic_netlist_with_board(const SchematicNetlist& schematic,
                                                              const KiCadPcb& pcb) {
    std::map<SwapPad, std::set<std::string>> board_pads;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference.empty()) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number.empty()) continue;
            board_pads[{fp.reference, pad.pad_number}].insert(pad.net_name);
        }
    }

    std::set<SwapPad> all_keys;
    for (const auto& [k, unused] : schematic.pins) {
        (void)unused;
        all_keys.insert(k);
    }
    for (const auto& [k, unused] : board_pads) {
        (void)unused;
        all_keys.insert(k);
    }

    SchematicBoardComparison cmp;
    cmp.schematic_pins = schematic.pins.size();
    cmp.board_pins = board_pads.size();

    for (const auto& key : all_keys) {
        const auto sit = schematic.pins.find(key);
        const auto bit = board_pads.find(key);
        if (sit == schematic.pins.end()) {
            const auto& bnets = bit->second;
            const bool all_unconnected =
                std::all_of(bnets.begin(), bnets.end(), [](const std::string& n) { return is_unconnected_net(n); });
            if (all_unconnected) continue;  // Mechanical or shield pad not present in schematic.
            std::string joined;
            for (const auto& n : bnets) joined += (joined.empty() ? "" : ", ") + n;
            cmp.differences.push_back({SchematicBoardDiffKind::OnlyInBoard, key.first, key.second, "", joined,
                                       "Pad " + pad_text(key) + " has net '" + joined +
                                           "' on the board, but this pin is not in the schematic netlist."});
            continue;
        }
        const std::string& sch_net = sit->second.net;
        if (bit == board_pads.end()) {
            cmp.differences.push_back({SchematicBoardDiffKind::OnlyInSchematic, key.first, key.second, sch_net, "",
                                       "Pin " + pad_text(key) + " has net '" + sch_net +
                                           "' in the schematic netlist, but the board does not have this pad."});
            continue;
        }
        const auto& bnets = bit->second;
        if (bnets.size() > 1) {
            std::string joined;
            for (const auto& n : bnets) joined += (joined.empty() ? "" : ", ") + n;
            cmp.differences.push_back({SchematicBoardDiffKind::BoardPadAmbiguous, key.first, key.second, sch_net,
                                       joined,
                                       "Board pads for " + pad_text(key) + " have different nets (" + joined +
                                           "), while the schematic netlist has '" + sch_net + "'."});
            continue;
        }
        const std::string& board_net = *bnets.begin();
        if (board_net == sch_net || (is_unconnected_net(board_net) && is_unconnected_net(sch_net))) {
            ++cmp.matched_pins;
        } else {
            cmp.differences.push_back({SchematicBoardDiffKind::NetMismatch, key.first, key.second, sch_net, board_net,
                                       "Pin " + pad_text(key) + " has net '" + sch_net +
                                           "' in the schematic netlist and net '" + board_net + "' on the board."});
        }
    }

    cmp.matched = cmp.differences.empty();
    return cmp;
}

std::string format_schematic_board_comparison_json(const SchematicBoardComparison& cmp) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": 1,\n";
    os << "  \"matched\": " << (cmp.matched ? "true" : "false") << ",\n";
    os << "  \"schematic_pins\": " << cmp.schematic_pins << ",\n";
    os << "  \"board_pins\": " << cmp.board_pins << ",\n";
    os << "  \"matched_pins\": " << cmp.matched_pins << ",\n";
    os << "  \"difference_count\": " << cmp.differences.size() << ",\n";
    os << "  \"differences\": ";
    write_json_array(os, cmp.differences, "  ", [&](const SchematicBoardDiff& d) {
        os << "{\"kind\": " << json_str(schematic_board_diff_label(d.kind))
           << ", \"ref\": " << json_str(d.ref)
           << ", \"pin\": " << json_str(d.pin)
           << ", \"schematic_net\": " << json_str(d.schematic_net)
           << ", \"board_net\": " << json_str(d.board_net)
           << ", \"message\": " << json_str(d.message) << "}";
    });
    os << "\n}\n";
    return os.str();
}

}  // namespace kr
