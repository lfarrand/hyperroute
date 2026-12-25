// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ses_import_compat.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/sexpr.hpp"

namespace kr {
namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::string json_escape(std::string_view sv) {
    std::string out = "\"";
    for (unsigned char ch : sv) {
        if (ch == '"') out += "\\\"";
        else if (ch == '\\') out += "\\\\";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else if (ch < 0x20u) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(ch));
            out += hex;
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    out.push_back('"');
    return out;
}

std::string fmt_num(double v) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(12) << v;
    return os.str();
}

std::string make_location(std::string_view scope, int line) {
    std::string loc;
    if (!scope.empty()) {
        loc.append(scope);
        if (line > 0) loc += ", ";
    }
    if (line > 0) loc += "line " + std::to_string(line);
    return loc;
}

bool has_control_or_non_ascii(std::string_view s) {
    for (unsigned char ch : s) {
        if (ch < 0x20u || ch >= 0x7fu) return true;
    }
    return false;
}

bool is_valid_session_file_token(std::string_view s) {
    if (s.empty() || has_control_or_non_ascii(s)) return false;
    if (s.find('"') != std::string_view::npos) return false;
    return true;
}

// Parse Altium standard copper layer names to a stackup rank for contiguity checks.
// Returns: 0 = TopLayer, 1..30 = MidLayer1..MidLayer30, 100..115 = InternalPlane1..16, 1000 = BottomLayer, -1 = invalid.
int altium_copper_layer_rank(std::string_view name) {
    if (name == "TopLayer") return 0;
    if (name == "BottomLayer") return 1000;
    auto parse_index = [](std::string_view suffix, int min_v, int max_v) -> int {
        if (suffix.empty() || suffix.size() > 2) return -1;
        if (suffix.size() > 1 && suffix[0] == '0') return -1;
        int val = 0;
        for (char c : suffix) {
            if (c < '0' || c > '9') return -1;
            val = val * 10 + (c - '0');
        }
        return (val >= min_v && val <= max_v) ? val : -1;
    };
    if (name.rfind("MidLayer", 0) == 0) {
        const int idx = parse_index(name.substr(8), 1, 30);
        return idx > 0 ? idx : -1;
    }
    if (name.rfind("InternalPlane", 0) == 0) {
        const int idx = parse_index(name.substr(13), 1, 16);
        return idx > 0 ? (99 + idx) : -1;
    }
    return -1;
}

bool is_valid_allegro_layer_name(std::string_view name) {
    if (name.empty() || name.size() > 31) return false;
    if (name[0] < 'A' || name[0] > 'Z') return false;
    for (unsigned char ch : name) {
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (!ok) return false;
    }
    return true;
}

bool is_valid_layer_name(std::string_view name, SesImportTarget target) {
    if (target == SesImportTarget::Altium) return altium_copper_layer_rank(name) >= 0;
    return is_valid_allegro_layer_name(name);
}

bool is_wildcard_layer(std::string_view name) {
    const std::string lo = to_lower_ascii(name);
    return lo == "pcb" || lo == "signal" || lo == "power";
}

bool is_valid_padstack_name(std::string_view name, SesImportTarget target) {
    if (name.empty() || has_control_or_non_ascii(name)) return false;
    if (target == SesImportTarget::Allegro && name.size() > 255) return false;
    for (char c : name) {
        if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == '"' || c == '/' || c == '\\' || c == ';' ||
            c == ',' || c == '|' || c == '*' || c == '?') {
            return false;
        }
    }
    return true;
}

bool is_valid_net_name(std::string_view name, SesImportTarget target) {
    if (name.empty() || has_control_or_non_ascii(name)) return false;
    for (char c : name) {
        if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == '"' || c == '\\' || c == ';' || c == ',' ||
            c == '|' || c == '*' || c == '?' || c == ':' || c == '[' || c == ']') {
            return false;
        }
        if (target == SesImportTarget::Allegro && c == '/') return false;
    }
    return true;
}

bool is_supported_resolution_unit(std::string_view unit, SesImportTarget target) {
    const std::string lo = to_lower_ascii(unit);
    if (lo == "um" || lo == "mm" || lo == "mil" || lo == "inch") return true;
    if (target == SesImportTarget::Allegro && lo == "cm") return true;
    return false;
}

bool is_allegro_wire_type(std::string_view value) {
    const std::string lo = to_lower_ascii(value);
    return lo == "normal" || lo == "route" || lo == "fix" || lo == "protect" || lo == "shove_fixed";
}

std::vector<std::string> accepted_features_for(SesImportTarget target) {
    if (target == SesImportTarget::Altium) {
        return {
            "session header with valid base_design",
            "routes.resolution with unit um, mm, mil, or inch and positive finite value",
            "routes.parser metadata (host_cad, host_version, string_quote \", space_in_quoted_tokens, case_sensitive, constant)",
            "routes.library_out circular multi-layer padstacks (through and contiguous blind spans, uniform diameter, zero offset, attach off)",
            "routes.network_out nets with (wire (path <layer> <width> x1 y1 ...)) and declared (via <padstack> x y)",
            "standard Altium copper layer names (TopLayer, MidLayer1..30, InternalPlane1..16, BottomLayer)",
            "ASCII net and padstack identifiers without whitespace, quotes, parentheses, backslashes, or wildcards",
        };
    }
    return {
        "session header with valid base_design",
        "routes.resolution with unit um, mm, cm, mil, or inch and positive finite value",
        "routes.parser metadata (host_cad, host_version, string_quote \", space_in_quoted_tokens, case_sensitive, constant)",
        "routes.library_out circular multi-layer padstacks (uniform diameter, zero offset, attach off) matching PADPATH names",
        "routes.network_out nets with (wire (path ...)) or (wire (polyline_path ...)), optional standard (type ...), and declared (via <padstack> x y)",
        "uppercase ASCII Allegro ETCH subclass names (1 to 31 characters, [A-Z][A-Z0-9_-]*)",
        "ASCII net and padstack identifiers without whitespace, quotes, parentheses, slashes, or wildcards",
    };
}

const char* import_path_for(SesImportTarget target) {
    if (target == SesImportTarget::Altium) {
        return "Altium Designer PCB editor: File > Import > Specctra Design (or Specctra Route .rte)";
    }
    return "Cadence Allegro / OrCAD PCB Editor: File > Import > Router (command: specctra_in)";
}

}  // namespace

std::optional<SesImportTarget> parse_ses_import_target(std::string_view name) {
    const std::string lo = to_lower_ascii(name);
    if (lo == "altium") return SesImportTarget::Altium;
    if (lo == "allegro") return SesImportTarget::Allegro;
    return std::nullopt;
}

const char* ses_import_target_name(SesImportTarget target) {
    switch (target) {
        case SesImportTarget::Altium: return "altium";
        case SesImportTarget::Allegro: return "allegro";
    }
    return "altium";
}

const char* ses_import_code_name(SesImportIssueCode code) {
    switch (code) {
        case SesImportIssueCode::ParseError: return "ses.import_parse_error";
        case SesImportIssueCode::DroppedSection: return "ses.import_dropped_section";
        case SesImportIssueCode::UnsupportedWire: return "ses.import_unsupported_wire";
        case SesImportIssueCode::UnsupportedVia: return "ses.import_unsupported_via";
        case SesImportIssueCode::UnsupportedResolution: return "ses.import_unsupported_resolution";
        case SesImportIssueCode::InvalidIdentifier: return "ses.import_invalid_identifier";
    }
    return "ses.import_parse_error";
}

const char* ses_import_disposition_label(SesImportDisposition disposition) {
    switch (disposition) {
        case SesImportDisposition::Dropped: return "dropped";
        case SesImportDisposition::Altered: return "altered";
        case SesImportDisposition::Rejected: return "rejected";
    }
    return "rejected";
}

SesImportCompatReport check_ses_import_compat(std::string_view ses_text, SesImportTarget target) {
    SesImportCompatReport rep;
    rep.target = target;
    rep.live_vendor_verified = false;
    rep.import_path = import_path_for(target);
    rep.accepted_features = accepted_features_for(target);

    auto add_issue = [&](SesImportIssueCode code, SesImportDisposition disp, std::string feature, int line,
                         std::string_view scope, std::string object, std::string message) {
        rep.issues.push_back(SesImportIssue{
            code,
            disp,
            std::move(feature),
            line,
            make_location(scope, line),
            std::move(object),
            std::move(message),
        });
    };

    const std::string target_label =
        (target == SesImportTarget::Altium) ? "Altium Designer" : "Cadence Allegro";

    auto check_layer = [&](const SNode& tok, std::string_view scope) {
        if (tok.is_list) {
            add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "layer_name", tok.line,
                      scope, "", "The layer name is not an atom.");
            return;
        }
        if (is_wildcard_layer(tok.atom)) {
            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Altered, "layer.wildcard", tok.line,
                      scope, tok.atom,
                      target_label + " import needs explicit copper layer names and alters wildcard layer '" +
                          tok.atom + "'.");
            return;
        }
        if (!is_valid_layer_name(tok.atom, target)) {
            const std::string msg =
                (target == SesImportTarget::Altium)
                    ? ("Altium Designer import rejects non-standard copper layer name '" + tok.atom +
                       "'. Use TopLayer, MidLayer1..30, InternalPlane1..16, or BottomLayer.")
                    : ("Cadence Allegro import rejects copper subclass name '" + tok.atom +
                       "'. Use an unquoted uppercase ASCII name ([A-Z][A-Z0-9_-]*, 1 to 31 characters).");
            add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "layer_name", tok.line,
                      scope, tok.atom, msg);
        }
    };

    SNode root;
    try {
        root = parse_sexpr(ses_text);
    } catch (const ParseError& e) {
        add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "syntax", e.line(), "session", "",
                  std::string("The session file has invalid S-expression syntax: ") + e.what());
        rep.compatible = false;
        return rep;
    }

    if (!root.is_list || (root.head() != "session" && root.head() != "SESSION")) {
        add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "session", root.line, "session",
                  root.head(), "The root S-expression is not (session ...).");
        rep.compatible = false;
        return rep;
    }

    if (root.size() < 2 || root.items[1].is_list || !is_valid_session_file_token(root.items[1].atom)) {
        add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "session_name", root.line,
                  "session", root.size() >= 2 && !root.items[1].is_list ? root.items[1].atom : "",
                  "The session name is missing or contains unsupported characters.");
    } else {
        rep.summary.session_name = root.items[1].atom;
    }

    const SNode* routes_node = nullptr;
    int base_design_count = 0;
    int routes_count = 0;

    for (std::size_t i = 2; i < root.size(); ++i) {
        const SNode& child = root.items[i];
        if (!child.is_list) {
            add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "session.atom", child.line,
                      "session", child.atom,
                      target_label + " import drops the unexpected top-level token '" + child.atom + "'.");
            continue;
        }
        const std::string& h = child.head();
        if (h == "base_design") {
            ++base_design_count;
            if (base_design_count > 1) {
                add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "base_design.duplicate",
                          child.line, "session", h, "The session contains more than one (base_design ...) header.");
            }
            if (child.size() != 2 || child.items[1].is_list || !is_valid_session_file_token(child.items[1].atom)) {
                add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "base_design",
                          child.line, "session", "", "The (base_design ...) identifier is missing or invalid.");
            } else {
                rep.summary.base_design = child.items[1].atom;
            }
        } else if (h == "routes") {
            ++routes_count;
            if (routes_count == 1) {
                routes_node = &child;
            } else {
                add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "routes.duplicate",
                          child.line, "session", h, "The session contains more than one (routes ...) section.");
            }
        } else if (h == "placement") {
            const std::string msg =
                (target == SesImportTarget::Altium)
                    ? "Altium Designer route import drops the (placement ...) section and keeps the open PCB placement."
                    : "Cadence Allegro route-only import drops the (placement ...) section unless placement back-annotation runs separately.";
            add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "placement", child.line,
                      "session", h, msg);
        } else if (h == "was_is") {
            const std::string msg =
                (target == SesImportTarget::Altium)
                    ? "Altium Designer route import drops the (was_is ...) pin and gate swap section."
                    : "Cadence Allegro route-only import does not apply (was_is ...) pin and gate swaps without schematic back-annotation.";
            add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "was_is", child.line,
                      "session", h, msg);
        } else {
            add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "session." + h, child.line,
                      "session", h,
                      target_label + " import drops the unsupported top-level section '(" + h + " ...)'.");
        }
    }

    if (base_design_count == 0) {
        add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "base_design.missing", root.line,
                  "session", "", "The session does not contain a (base_design ...) header.");
    }
    if (!routes_node) {
        add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "routes.missing", root.line,
                  "session", "", "The session does not contain a (routes ...) section.");
    }

    std::set<std::string> declared_padstacks;

    if (routes_node) {
        const SNode* res_node = nullptr;
        const SNode* parser_node = nullptr;
        const SNode* lib_node = nullptr;
        const SNode* net_out_node = nullptr;
        int res_count = 0;
        int parser_count = 0;
        int lib_count = 0;
        int net_out_count = 0;

        for (std::size_t i = 1; i < routes_node->size(); ++i) {
            const SNode& child = routes_node->items[i];
            if (!child.is_list) {
                add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "routes.atom", child.line,
                          "routes", child.atom,
                          target_label + " import drops the unexpected token '" + child.atom + "' in (routes ...).");
                continue;
            }
            const std::string& h = child.head();
            if (h == "resolution") {
                ++res_count;
                if (res_count == 1) res_node = &child;
                else add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "resolution.duplicate",
                               child.line, "routes", h, "The (routes ...) section repeats (resolution ...).");
            } else if (h == "parser") {
                ++parser_count;
                if (parser_count == 1) parser_node = &child;
                else add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "parser.duplicate",
                               child.line, "routes", h, "The (routes ...) section repeats (parser ...).");
            } else if (h == "library_out") {
                ++lib_count;
                if (lib_count == 1) lib_node = &child;
                else add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "library_out.duplicate",
                               child.line, "routes", h, "The (routes ...) section repeats (library_out ...).");
            } else if (h == "network_out") {
                ++net_out_count;
                if (net_out_count == 1) net_out_node = &child;
                else add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "network_out.duplicate",
                               child.line, "routes", h, "The (routes ...) section repeats (network_out ...).");
            } else {
                add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "routes." + h, child.line,
                          "routes", h,
                          target_label + " import drops the unsupported section '(" + h + " ...)' inside (routes ...).");
            }
        }

        // 1. Validate (resolution <unit> <value>)
        if (!res_node) {
            add_issue(SesImportIssueCode::UnsupportedResolution, SesImportDisposition::Rejected, "resolution.missing",
                      routes_node->line, "routes", "",
                      "The (routes ...) section does not contain a (resolution <unit> <value>) entry.");
        } else if (res_node->size() != 3 || res_node->items[1].is_list || res_node->items[2].is_list) {
            add_issue(SesImportIssueCode::UnsupportedResolution, SesImportDisposition::Rejected, "resolution.format",
                      res_node->line, "routes", "",
                      "The (resolution ...) entry must specify one unit and one positive number.");
        } else {
            const std::string& unit = res_node->items[1].atom;
            double val = 0.0;
            const bool num_ok = parse_number(res_node->items[2].atom, val);
            rep.summary.resolution_unit = unit;
            if (num_ok) rep.summary.resolution_value = val;
            if (!is_supported_resolution_unit(unit, target)) {
                add_issue(SesImportIssueCode::UnsupportedResolution, SesImportDisposition::Rejected, "resolution.unit",
                          res_node->line, "routes", unit,
                          target_label + " import does not accept resolution unit '" + unit + "'.");
            }
            if (!num_ok || !std::isfinite(val) || val <= 0.0 || val > 1e9) {
                add_issue(SesImportIssueCode::UnsupportedResolution, SesImportDisposition::Rejected, "resolution.value",
                          res_node->line, "routes", res_node->items[2].atom,
                          "The resolution scale value must be a finite positive number up to 1e9.");
            }
        }

        // 2. Validate (parser ...)
        if (parser_node) {
            for (std::size_t i = 1; i < parser_node->size(); ++i) {
                const SNode& pitem = parser_node->items[i];
                if (!pitem.is_list) {
                    add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "parser.atom",
                              pitem.line, "parser", pitem.atom,
                              target_label + " import drops the unexpected token '" + pitem.atom + "' in (parser ...).");
                    continue;
                }
                const std::string& ph = pitem.head();
                if (ph == "string_quote") {
                    if (pitem.size() != 2 || pitem.items[1].is_list || pitem.items[1].atom != "\"") {
                        add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected,
                                  "parser.string_quote", pitem.line, "parser",
                                  pitem.size() >= 2 && !pitem.items[1].is_list ? pitem.items[1].atom : "",
                                  target_label + " import requires (string_quote \") when string_quote is set.");
                    }
                } else if (ph == "host_cad" || ph == "host_version" || ph == "space_in_quoted_tokens" ||
                           ph == "case_sensitive" || ph == "constant") {
                    // Accepted standard Specctra parser metadata.
                } else {
                    add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "parser." + ph,
                              pitem.line, "parser", ph,
                              target_label + " import drops the unsupported parser directive '(" + ph + " ...)'.");
                }
            }
        }

        // 3. Validate (library_out ...)
        if (lib_node) {
            for (std::size_t i = 1; i < lib_node->size(); ++i) {
                const SNode& item = lib_node->items[i];
                if (!item.is_list || item.head() != "padstack") {
                    const std::string tag = item.is_list ? item.head() : item.atom;
                    add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped,
                              "library_out." + tag, item.line, "library_out", tag,
                              target_label + " import drops the unsupported item '" + tag + "' in (library_out ...).");
                    continue;
                }
                ++rep.summary.padstacks_checked;
                if (item.size() < 2 || item.items[1].is_list) {
                    add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "padstack_name",
                              item.line, "library_out", "", "A (padstack ...) entry has no identifier name.");
                    continue;
                }
                const std::string& ps_name = item.items[1].atom;
                const std::string ps_scope = "padstack " + ps_name;
                if (!is_valid_padstack_name(ps_name, target)) {
                    add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "padstack_name",
                              item.items[1].line, ps_scope, ps_name,
                              target_label + " import rejects padstack name '" + ps_name +
                                  "'. Use ASCII characters without whitespace, quotes, parentheses, slashes, or wildcards.");
                }
                if (!declared_padstacks.insert(ps_name).second) {
                    add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected, "padstack.duplicate",
                              item.line, ps_scope, ps_name,
                              "The (library_out ...) section defines padstack '" + ps_name + "' more than once.");
                }

                std::set<std::string> ps_layers;
                std::vector<int> altium_ranks;
                bool have_dia = false;
                double first_dia = 0.0;
                int valid_shapes = 0;

                for (std::size_t j = 2; j < item.size(); ++j) {
                    const SNode& child = item.items[j];
                    if (!child.is_list) {
                        add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Dropped,
                                  "padstack.extension", child.line, ps_scope, child.atom,
                                  target_label + " import drops the unexpected token '" + child.atom +
                                      "' inside padstack '" + ps_name + "'.");
                        continue;
                    }
                    const std::string& ch = child.head();
                    if (ch == "shape") {
                        if (child.size() != 2 || !child.items[1].is_list) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "padstack.shape", child.line, ps_scope, ps_name,
                                      "The (shape ...) entry inside padstack '" + ps_name + "' is malformed.");
                            continue;
                        }
                        const SNode& geom = child.items[1];
                        if (geom.head() != "circle") {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "padstack.non_circular", geom.line, ps_scope, geom.head(),
                                      target_label + " import rejects non-circular padstack shape '(" + geom.head() +
                                          " ...)' in '" + ps_name + "'.");
                            continue;
                        }
                        if (geom.size() != 3 && geom.size() != 5) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "padstack.circle_format", geom.line, ps_scope, ps_name,
                                      "A padstack (circle ...) shape must give layer, diameter, and optional x y offset.");
                            continue;
                        }
                        check_layer(geom.items[1], ps_scope);
                        const std::string lname = geom.items[1].is_list ? std::string{} : geom.items[1].atom;
                        if (!lname.empty()) {
                            if (!ps_layers.insert(lname).second) {
                                add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                          "padstack.duplicate_layer", geom.line, ps_scope, lname,
                                          "Padstack '" + ps_name + "' defines layer '" + lname + "' more than once.");
                            }
                            if (target == SesImportTarget::Altium) {
                                const int r = altium_copper_layer_rank(lname);
                                if (r >= 0) altium_ranks.push_back(r);
                            }
                        }
                        double dia = 0.0;
                        if (geom.items[2].is_list || !parse_number(geom.items[2].atom, dia) || !std::isfinite(dia) ||
                            dia <= 0.0) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "padstack.diameter", geom.line, ps_scope, ps_name,
                                      "Padstack '" + ps_name + "' has a non-positive or invalid circle diameter.");
                            continue;
                        }
                        if (geom.size() == 5) {
                            double ox = 0.0;
                            double oy = 0.0;
                            if (geom.items[3].is_list || geom.items[4].is_list ||
                                !parse_number(geom.items[3].atom, ox) || !parse_number(geom.items[4].atom, oy) ||
                                !std::isfinite(ox) || !std::isfinite(oy)) {
                                add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                          "padstack.offset_circle", geom.line, ps_scope, ps_name,
                                          "Padstack '" + ps_name + "' has an invalid circle offset.");
                            } else if (std::abs(ox) > 1e-6 || std::abs(oy) > 1e-6) {
                                add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Altered,
                                          "padstack.offset_circle", geom.line, ps_scope, ps_name,
                                          target_label + " import centers via padstack '" + ps_name +
                                              "' and drops its non-zero offset.");
                            }
                        }
                        if (!have_dia) {
                            have_dia = true;
                            first_dia = dia;
                        } else if (std::abs(dia - first_dia) > 1e-6) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Altered,
                                      "padstack.non_uniform_diameter", geom.line, ps_scope, ps_name,
                                      target_label + " import alters padstack '" + ps_name +
                                          "' because its diameter changes across copper layers.");
                        }
                        ++valid_shapes;
                    } else if (ch == "attach") {
                        if (child.size() != 2 || child.items[1].is_list || to_lower_ascii(child.items[1].atom) != "off") {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Altered,
                                      "padstack.attach", child.line, ps_scope, ps_name,
                                      target_label + " import expects (attach off) in via padstack '" + ps_name + "'.");
                        }
                    } else if (ch == "microvia" || ch == "backdrill") {
                        add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                  "padstack." + ch, child.line, ps_scope, ps_name,
                                  target_label + " Specctra session import does not accept (" + ch +
                                      " ...) extensions on padstack '" + ps_name + "'.");
                    } else {
                        add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Dropped,
                                  "padstack." + ch, child.line, ps_scope, ps_name,
                                  target_label + " import drops the unsupported attribute '(" + ch +
                                      " ...)' on padstack '" + ps_name + "'.");
                    }
                }

                if (valid_shapes == 0) {
                    add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected, "padstack.empty",
                              item.line, ps_scope, ps_name,
                              "Padstack '" + ps_name + "' contains no circular copper layer shapes.");
                } else if (ps_layers.size() < 2) {
                    add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                              "padstack.single_layer", item.line, ps_scope, ps_name,
                              "Via padstack '" + ps_name + "' spans fewer than two copper layers.");
                }

                if (target == SesImportTarget::Altium && altium_ranks.size() >= 2) {
                    std::sort(altium_ranks.begin(), altium_ranks.end());
                    altium_ranks.erase(std::unique(altium_ranks.begin(), altium_ranks.end()), altium_ranks.end());
                    const bool touches_top = (altium_ranks.front() == 0);
                    const bool touches_bot = (altium_ranks.back() == 1000);
                    if (!touches_top && !touches_bot) {
                        add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Altered,
                                  "padstack.buried_via", item.line, ps_scope, ps_name,
                                  "Altium Designer Specctra route import can alter or reject buried-only via padstack '" +
                                      ps_name + "' without matching pre-configured drill pairs.");
                    }
                    // Check contiguity among MidLayerN entries when no InternalPlane sits in the span.
                    bool has_internal_plane = false;
                    std::vector<int> mid_ranks;
                    for (int r : altium_ranks) {
                        if (r >= 1 && r <= 30) mid_ranks.push_back(r);
                        else if (r >= 100 && r <= 115) has_internal_plane = true;
                    }
                    if (!has_internal_plane && !mid_ranks.empty()) {
                        if (touches_top && mid_ranks.front() != 1) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "padstack.non_contiguous_span", item.line, ps_scope, ps_name,
                                      "Padstack '" + ps_name +
                                          "' skips inner layers between TopLayer and MidLayer" +
                                          std::to_string(mid_ranks.front()) + ".");
                        }
                        for (std::size_t k = 1; k < mid_ranks.size(); ++k) {
                            if (mid_ranks[k] != mid_ranks[k - 1] + 1) {
                                add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                          "padstack.non_contiguous_span", item.line, ps_scope, ps_name,
                                          "Padstack '" + ps_name + "' skips copper layers between MidLayer" +
                                              std::to_string(mid_ranks[k - 1]) + " and MidLayer" +
                                              std::to_string(mid_ranks[k]) + ".");
                                break;
                            }
                        }
                    }
                }
            }
        }

        // 4. Validate (network_out ...)
        if (!net_out_node) {
            add_issue(SesImportIssueCode::ParseError, SesImportDisposition::Rejected, "network_out.missing",
                      routes_node->line, "routes", "",
                      "The (routes ...) section does not contain a (network_out ...) section.");
        } else {
            std::set<std::string> seen_nets;
            for (std::size_t i = 1; i < net_out_node->size(); ++i) {
                const SNode& nitem = net_out_node->items[i];
                if (!nitem.is_list || nitem.head() != "net") {
                    const std::string tag = nitem.is_list ? nitem.head() : nitem.atom;
                    add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped,
                              "network_out." + tag, nitem.line, "network_out", tag,
                              target_label + " import drops the unsupported item '" + tag + "' in (network_out ...).");
                    continue;
                }
                ++rep.summary.nets_checked;
                if (nitem.size() < 2 || nitem.items[1].is_list) {
                    add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "net_name",
                              nitem.line, "network_out", "", "A (net ...) entry has no net name.");
                    continue;
                }
                const std::string& net_name = nitem.items[1].atom;
                const std::string net_scope = "net " + net_name;
                if (!is_valid_net_name(net_name, target)) {
                    const std::string msg =
                        (target == SesImportTarget::Altium)
                            ? ("Altium Designer import rejects or alters net name '" + net_name +
                               "' because it contains whitespace, quotes, brackets, colons, or unsupported characters.")
                            : ("Cadence Allegro import rejects or alters net name '" + net_name +
                               "' because it contains whitespace, quotes, slashes, brackets, colons, or unsupported characters.");
                    add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected, "net_name",
                              nitem.items[1].line, net_scope, net_name, msg);
                }
                if (!seen_nets.insert(net_name).second) {
                    add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Altered, "net.duplicate",
                              nitem.line, net_scope, net_name,
                              "The (network_out ...) section repeats net '" + net_name + "'.");
                }

                for (std::size_t j = 2; j < nitem.size(); ++j) {
                    const SNode& child = nitem.items[j];
                    if (!child.is_list) {
                        add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "net.atom",
                                  child.line, net_scope, child.atom,
                                  target_label + " import drops the unexpected token '" + child.atom + "' in " +
                                      net_scope + ".");
                        continue;
                    }
                    const std::string& ch = child.head();
                    if (ch == "wire") {
                        ++rep.summary.wires_checked;
                        bool has_valid_geom = false;
                        bool reported_geom_error = false;
                        for (std::size_t k = 1; k < child.size(); ++k) {
                            const SNode& witem = child.items[k];
                            if (!witem.is_list) {
                                add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Dropped,
                                          "wire.atom", witem.line, net_scope, witem.atom,
                                          target_label + " import drops the unexpected token '" + witem.atom +
                                              "' inside (wire ...).");
                                continue;
                            }
                            const std::string& wh = witem.head();
                            if (wh == "path" || wh == "polyline_path") {
                                if (wh == "polyline_path" && target == SesImportTarget::Altium) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Dropped,
                                              "wire.polyline_path", witem.line, net_scope, net_name,
                                              "Altium Designer route import expects (path ...) tracks and can drop (polyline_path ...) geometry.");
                                    reported_geom_error = true;
                                    continue;
                                }
                                has_valid_geom = true;
                                if (witem.size() < 7) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                              "wire." + wh, witem.line, net_scope, net_name,
                                              "A (" + wh + " ...) track needs a layer, a width, and at least two x y points.");
                                    reported_geom_error = true;
                                    continue;
                                }
                                check_layer(witem.items[1], net_scope);
                                double width = 0.0;
                                if (witem.items[2].is_list || !parse_number(witem.items[2].atom, width) ||
                                    !std::isfinite(width) || width <= 0.0) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                              "wire.width", witem.line, net_scope, net_name,
                                              "The wire width must be a finite positive number.");
                                }
                                const std::size_t coord_count = witem.size() - 3;
                                if ((coord_count % 2) != 0) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                              "wire.coordinates", witem.line, net_scope, net_name,
                                              "The wire path contains an odd number of coordinate values.");
                                }
                                for (std::size_t ci = 3; ci < witem.size(); ++ci) {
                                    double cv = 0.0;
                                    if (witem.items[ci].is_list || !parse_number(witem.items[ci].atom, cv) ||
                                        !std::isfinite(cv)) {
                                        add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                                  "wire.coordinates", witem.items[ci].line, net_scope, net_name,
                                                  "The wire path contains a non-numeric or non-finite coordinate.");
                                        break;
                                    }
                                }
                            } else if (wh == "arc" || wh == "curve" || wh == "qarc") {
                                add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Altered,
                                          "wire." + wh, witem.line, net_scope, net_name,
                                          target_label + " import drops or alters curved wire geometry '(" + wh +
                                              " ...)'. Use straight (path ...) segments.");
                                reported_geom_error = true;
                            } else if (wh == "polygon" || wh == "rect" || wh == "circle" || wh == "window") {
                                add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Dropped,
                                          "wire." + wh, witem.line, net_scope, net_name,
                                          target_label + " route import drops filled or cutout wire shape '(" + wh +
                                              " ...)'.");
                                reported_geom_error = true;
                            } else if (wh == "type") {
                                if (target == SesImportTarget::Altium) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Dropped,
                                              "wire.type", witem.line, net_scope, net_name,
                                              "Altium Designer route import drops Specctra wire (type ...) qualifiers.");
                                } else if (witem.size() != 2 || witem.items[1].is_list ||
                                           !is_allegro_wire_type(witem.items[1].atom)) {
                                    add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                              "wire.type", witem.line, net_scope, net_name,
                                              "Cadence Allegro import rejects an unknown wire (type ...) qualifier.");
                                }
                            } else {
                                add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Dropped,
                                          "wire." + wh, witem.line, net_scope, net_name,
                                          target_label + " import drops the unsupported wire extension '(" + wh +
                                              " ...)'.");
                            }
                        }
                        if (!has_valid_geom && !reported_geom_error) {
                            add_issue(SesImportIssueCode::UnsupportedWire, SesImportDisposition::Rejected,
                                      "wire.missing_path", child.line, net_scope, net_name,
                                      "The (wire ...) entry has no supported path geometry.");
                        }
                    } else if (ch == "via") {
                        ++rep.summary.vias_checked;
                        if (child.size() < 4 || child.items[1].is_list || child.items[2].is_list ||
                            child.items[3].is_list) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "via.format", child.line, net_scope, net_name,
                                      "A (via ...) entry must specify padstack name, x, and y.");
                            continue;
                        }
                        const std::string& ps_ref = child.items[1].atom;
                        if (!is_valid_padstack_name(ps_ref, target)) {
                            add_issue(SesImportIssueCode::InvalidIdentifier, SesImportDisposition::Rejected,
                                      "padstack_name", child.items[1].line, net_scope, ps_ref,
                                      target_label + " import rejects via padstack reference '" + ps_ref + "'.");
                        } else if (declared_padstacks.count(ps_ref) == 0) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "via.undeclared_padstack", child.line, net_scope, ps_ref,
                                      target_label + " import rejects via padstack '" + ps_ref +
                                          "' because (library_out ...) does not define it.");
                        }
                        double vx = 0.0;
                        double vy = 0.0;
                        if (!parse_number(child.items[2].atom, vx) || !parse_number(child.items[3].atom, vy) ||
                            !std::isfinite(vx) || !std::isfinite(vy)) {
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Rejected,
                                      "via.coordinates", child.line, net_scope, ps_ref,
                                      "The via coordinates must be finite numbers.");
                        }
                        for (std::size_t k = 4; k < child.size(); ++k) {
                            const SNode& vext = child.items[k];
                            const std::string tag = vext.is_list ? vext.head() : vext.atom;
                            add_issue(SesImportIssueCode::UnsupportedVia, SesImportDisposition::Dropped,
                                      "via." + tag, vext.line, net_scope, ps_ref,
                                      target_label + " import drops the unsupported via extension '" + tag + "'.");
                        }
                    } else {
                        add_issue(SesImportIssueCode::DroppedSection, SesImportDisposition::Dropped, "net." + ch,
                                  child.line, net_scope, ch,
                                  target_label + " import drops the unsupported net entry '(" + ch + " ...)'.");
                    }
                }
            }
        }
    }

    std::sort(rep.issues.begin(), rep.issues.end(), [](const SesImportIssue& a, const SesImportIssue& b) {
        return std::tie(a.line, a.code, a.feature, a.object, a.message) <
               std::tie(b.line, b.code, b.feature, b.object, b.message);
    });
    rep.compatible = rep.issues.empty();
    return rep;
}

SesImportCompatReport check_ses_import_compat_file(const std::string& path, SesImportTarget target) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) throw std::runtime_error("cannot open '" + path + "'");
    std::ostringstream ss;
    ss << ifs.rdbuf();
    if (!ifs.eof() && ifs.fail()) throw std::runtime_error("read failed for '" + path + "'");
    return check_ses_import_compat(ss.str(), target);
}

std::string format_ses_import_compat_json(const SesImportCompatReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << report.schema_version << ",\n";
    os << "  \"target\": " << json_escape(ses_import_target_name(report.target)) << ",\n";
    os << "  \"compatible\": " << (report.compatible ? "true" : "false") << ",\n";
    os << "  \"live_vendor_verified\": " << (report.live_vendor_verified ? "true" : "false") << ",\n";
    os << "  \"import_path\": " << json_escape(report.import_path) << ",\n";
    os << "  \"summary\": {\n";
    os << "    \"session_name\": " << json_escape(report.summary.session_name) << ",\n";
    os << "    \"base_design\": " << json_escape(report.summary.base_design) << ",\n";
    os << "    \"resolution_unit\": " << json_escape(report.summary.resolution_unit) << ",\n";
    os << "    \"resolution_value\": " << fmt_num(report.summary.resolution_value) << ",\n";
    os << "    \"padstacks_checked\": " << report.summary.padstacks_checked << ",\n";
    os << "    \"nets_checked\": " << report.summary.nets_checked << ",\n";
    os << "    \"wires_checked\": " << report.summary.wires_checked << ",\n";
    os << "    \"vias_checked\": " << report.summary.vias_checked << "\n";
    os << "  },\n";
    os << "  \"accepted_features\": [";
    for (std::size_t i = 0; i < report.accepted_features.size(); ++i) {
        if (i > 0) os << ",";
        os << "\n    " << json_escape(report.accepted_features[i]);
    }
    os << (report.accepted_features.empty() ? "],\n" : "\n  ],\n");
    os << "  \"issues\": [";
    for (std::size_t i = 0; i < report.issues.size(); ++i) {
        const auto& iss = report.issues[i];
        if (i > 0) os << ",";
        os << "\n    {\n";
        os << "      \"code\": " << json_escape(ses_import_code_name(iss.code)) << ",\n";
        os << "      \"disposition\": " << json_escape(ses_import_disposition_label(iss.disposition)) << ",\n";
        os << "      \"feature\": " << json_escape(iss.feature) << ",\n";
        os << "      \"line\": " << iss.line << ",\n";
        os << "      \"location\": " << json_escape(iss.location) << ",\n";
        os << "      \"object\": " << json_escape(iss.object) << ",\n";
        os << "      \"message\": " << json_escape(iss.message) << "\n";
        os << "    }";
    }
    os << (report.issues.empty() ? "]\n" : "\n  ]\n");
    os << "}\n";
    return os.str();
}

}  // namespace kr
