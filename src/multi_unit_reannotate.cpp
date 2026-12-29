// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multi_unit_reannotate.hpp"

#include "kr/schematic_editor.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace kr {
namespace {

using Node = KiCadSExpr;
using Position = std::pair<double, double>;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::invalid_argument(message);
}

const Node& one(const Node& parent, std::string_view key) {
    const auto nodes = parent.find_all(key);
    if (nodes.size() != 1) throw std::invalid_argument("Missing or ambiguous " + std::string(key));
    return *nodes.front();
}

const Node& named(const Node& parent, std::string_view key, std::string_view name) {
    const Node* found = nullptr;
    for (const auto* node : parent.find_all(key)) {
        if (node->atom_at(1) != name) continue;
        if (found) throw std::invalid_argument("Ambiguous " + std::string(name));
        found = node;
    }
    if (!found) throw std::invalid_argument("Missing " + std::string(name));
    return *found;
}

std::string prefix(const std::string& ref) {
    const auto n = ref.find_first_of("0123456789");
    require(n != std::string::npos && n > 0 &&
            ref.find_first_not_of("0123456789", n) == std::string::npos &&
            ref.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") == n,
            "Expected a numbered reference: " + ref);
    return ref.substr(0, n);
}

void check_uuid(const std::string& id) {
    require(id.size() == 36 && id != "00000000-0000-0000-0000-000000000000", "Invalid UUID");
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        require(dash ? id[i] == '-' : std::string_view("0123456789abcdef").find(id[i]) != std::string_view::npos,
                "Expected a canonical UUID");
    }
}

// Keep all spans in the original coordinate space, including cycles like U1 <-> U2.
struct Patches {
    struct Change {
        std::size_t end;
        std::string text;
    };
    std::map<std::size_t, Change> changes;

    void set(const Node& atom, const std::string& text, bool quote = true) {
        if (atom.atom == text) return;
        require(changes.emplace(atom.byte_start, Change{atom.byte_end, quote ? quote_kicad_string(text) : text}).second,
                "Duplicate edit");
    }

    void apply(std::string& source) const {
        std::string out;
        std::size_t pos = 0;
        for (const auto& [start, change] : changes) {
            out.append(source, pos, start - pos);
            out += change.text;
            pos = change.end;
        }
        out.append(source, pos);
        source.swap(out);
    }
};

struct Changes {
    Patches board;
    std::map<std::string, Patches> sheets;

    void apply(UnitProject& project) const {
        board.apply(project.pcb);
        for (const auto& [file, edits] : sheets) edits.apply(project.sheets.at(file));
    }
};

struct Terminal {
    std::string number, name, type;
    Position position;
    bool operator==(const Terminal&) const = default;
};

using Library = std::map<std::string, std::map<std::string, Terminal>>;

Library read_library(const Node& lib) {
    Library result;
    std::set<std::string> numbers;
    for (const auto* part : lib.find_all("symbol")) {
        const auto& name = part->atom_at(1);
        const auto style = name.rfind('_');
        const auto sep = name.rfind('_', style - 1);
        for (const auto* pin : part->find_all("pin")) {
            require(sep < style && style < name.size() && name.substr(style) == "_1",
                    "Unsupported unit definition");
            const auto unit = name.substr(sep + 1, style - sep - 1);
            const auto& pad = one(*pin, "number").atom_at(1);
            const auto& at = one(*pin, "at");
            require(!pad.empty() && numbers.insert(pad).second, "Pad has multiple owners: " + pad);
            result[unit].emplace(pad, Terminal{pad, one(*pin, "name").atom_at(1), pin->atom_at(1),
                                              {at.number_at(1), at.number_at(2)}});
        }
    }
    return result;
}

// Track embedded variant reference overrides alongside the base property.
// A variant-specific alias cannot be silently folded into the base reference.
using Fields = std::vector<const Node*>;

Fields reference_fields(const Node& node, const std::string& ref) {
    Fields fields{&named(node, "property", "Reference").items.at(2)};
    for (const auto* variant : node.find_all("variant")) {
        for (const auto* field : variant->find_all("field")) {
            if (one(*field, "name").atom_at(1) == "Reference")
                fields.push_back(&one(*field, "value").items.at(1));
        }
    }
    for (const auto* field : fields) require(field->atom == ref, "Reference mismatch: " + ref);
    return fields;
}

void rename(Patches& edits, const Fields& fields, const std::string& ref) {
    for (const auto* field : fields) edits.set(*field, ref);
}

struct Gate {
    const KiCadFootprint* fp;
    const SchematicComponent* component;
    const Node* symbol;
    const Node* instance;
    std::size_t unit;
    Fields references;
    bool shared;
};

struct PackageData {
    const Node* footprint;
    Fields references;
    std::string lib_id;
    Library library;
    std::map<std::string, std::string> supply;
    std::map<std::string, bool> dnp;
    std::map<std::pair<std::string, std::string>, std::string> overrides;
};

// Compare variant part choices too. A matching base part does not authorize
// a swap if an assembly substitutes a different device on one side.
void inspect_variants(const Node& node, PackageData& part, bool base_dnp) {
    for (const auto* v : node.find_all("variant")) {
        const auto& name = one(*v, "name").atom_at(1);
        bool dnp = base_dnp;
        if (v->find("dnp")) {
            const auto& flag = one(*v, "dnp");
            const auto value = flag.size() == 1 ? "yes" : flag.atom_at(1);
            require(value == "yes" || value == "no" || value == "true" || value == "false",
                    "Invalid DNP flag");
            dnp = value == "yes" || value == "true";
        }
        require(!name.empty() && part.dnp.emplace(name, dnp).second, "Invalid assembly variant");
        for (const auto* field : v->find_all("field")) {
            const auto& key = one(*field, "name").atom_at(1);
            if (key == "Reference") continue;
            const auto& value = one(*field, "value").atom_at(1);
            require(part.overrides.emplace(std::pair{name, key}, value).second, "Duplicate variant field");
        }
    }
}

struct Review {
    KiCadPcb board;
    ExtractedSchematicNetlist netlist;
    std::map<std::string, Node> sheets;
    std::map<std::pair<std::string, std::string>, Library> libraries;
    std::map<std::string, PackageData> parts;
    std::map<std::string, Gate> gates;
    // A logical terminal stays attached to its sheet instance. Its pad
    // changes only under the explicit permutation in the swap preview.
    using Pad = std::pair<std::string, std::string>;
    using Connection = std::tuple<std::string, std::string, std::string>; // path, class, net
    std::map<Pad, Connection> connections;

    explicit Review(const UnitProject& project);
    void inspect_gate(const UnitSlot& slot, const Gate& gate, PackageData& part,
                      const std::map<std::string, const KiCadPad*>& pads);
};

void Review::inspect_gate(const UnitSlot& slot, const Gate& gate, PackageData& part,
                          const std::map<std::string, const KiCadPad*>& pads) {
    const auto& symbol = *gate.symbol;
    const auto& component = *gate.component;
    const auto& fp = *gate.fp;
    const auto index = std::to_string(gate.unit);
    require(one(symbol, "unit").atom_at(1) == index && one(*gate.instance, "unit").atom_at(1) == index &&
            component.reference == fp.reference && component.value == fp.value &&
            component.footprint == fp.library_id && component.dnp == fp.dnp &&
            component.exclude_from_bom == fp.exclude_from_bom, "Package mismatch: " + slot.path);

    const auto& lib_id = one(symbol, "lib_id").atom_at(1);
    auto [entry, added] = libraries.try_emplace({component.sheetfile, lib_id});
    if (added) {
        const auto& libs = one(sheets.at(component.sheetfile), "lib_symbols");
        entry->second = read_library(named(libs, "symbol", lib_id));
    }
    const auto& library = entry->second;
    if (gate.unit == 1) {
        part.lib_id = lib_id;
        part.library = library;
    }
    require(lib_id == part.lib_id && library == part.library && library.contains(index),
            "Inconsistent unit definition: " + slot.path);
    const auto& pins = library.at(index);
    std::set<std::string> placed;
    for (const auto* pin : symbol.find_all("pin"))
        require(placed.insert(pin->atom_at(1)).second, "Duplicate symbol pin");
    require(pins.size() == component.pins.size() && placed.size() == pins.size(),
            "Incomplete unit pins: " + slot.path);
    bool power = false;
    for (const auto& pin : component.pins) {
        require(pins.contains(pin.number) && pads.contains(pin.number), "Missing pin or pad: " + pin.number);
        const auto& pad = *pads.at(pin.number);
        const auto& type = pin.electrical_type;
        require((pad.pin_type.empty() || pad.pin_type == type) && type == pins.at(pin.number).type &&
                pin.net_name == pad.net_name, "Pin class or net mismatch: " + slot.path + "/" + pin.number);
        require(placed.contains(pin.number), "Missing placed pin: " + pin.number);
        if (type == "power_in" || type == "power_out") {
            power = true;
            part.supply.emplace(pin.number, pin.net_name);
        }
        connections.emplace(Pad{fp.uuid, pin.number}, Connection{slot.path, type, pin.net_name});
    }
    require(power == slot.power && (!power || slot.swap_group.empty()), "Incorrect power unit: " + slot.path);
}

Review::Review(const UnitProject& project) : board(read_kicad_pcb(project.pcb)) {
    // Check cycles and missing files before walking the electrical hierarchy.
    const SchematicEditor hierarchy(project.root_file, project.sheets);
    netlist = extract_schematic_netlist_memory(project.root_file, project.sheets);
    require(netlist.loaded_sheets.size() == project.sheets.size(), "Unreachable sheet");
    std::map<std::string, const SchematicComponent*> instances;
    for (const auto& component : netlist.components) {
        check_uuid(component.uuid);
        require(!project.packages.contains(component.uuid), "Component and instance UUIDs coincide");
        require(instances.emplace(component.path, &component).second, "Duplicate sheet instance");
    }
    std::map<std::pair<std::string, std::string>, const Node*> symbols;
    for (const auto& [file, text] : project.sheets) {
        auto& sheet = sheets[file];
        sheet = parse_kicad_sexpr(text);
        for (const auto* symbol : sheet.find_all("symbol"))
            symbols.emplace(std::pair{file, one(*symbol, "uuid").atom_at(1)}, symbol);
    }

    std::set<std::string> refs;
    require(board.footprints.size() == project.packages.size(), "Incomplete package table");
    for (const auto& fp : board.footprints) {
        check_uuid(fp.uuid);
        prefix(fp.reference);
        require(refs.insert(fp.reference).second && project.packages.contains(fp.uuid) &&
                !parts.contains(fp.uuid), "Duplicate or unknown package: " + fp.reference);
        const auto& package = project.packages.at(fp.uuid);
        auto& part = parts[fp.uuid];
        const auto& node = board.root.items.at(fp.top_level_index);
        part.footprint = &node;
        part.references = reference_fields(node, fp.reference);
        const auto& anchor = one(node, "path").atom_at(1);
        require(one(node, "uuid").atom_at(1) == fp.uuid && one(node, "at").size() >= 3 &&
                (fp.layer == "F.Cu" || fp.layer == "B.Cu") &&
                std::isfinite(fp.position_um.x) && std::isfinite(fp.position_um.y), "Invalid placement");
        inspect_variants(node, part, fp.dnp);
        if (project.bom.contains(fp.uuid))
            require(project.bom.at(fp.uuid).dnp == fp.dnp, "Inconsistent base fittedness");
        for (const auto& [name, flag] : part.dnp) {
            const auto rows = project.variants.find(name);
            if (rows != project.variants.end() && rows->second.contains(fp.uuid))
                require(rows->second.at(fp.uuid).dnp == flag, "Inconsistent variant fittedness");
        }
        std::map<std::string, const KiCadPad*> pads;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number.empty() && pad.net_name.empty()) continue;
            require(pads.emplace(pad.pad_number, &pad).second, "Duplicate pad: " + pad.pad_number);
        }
        const auto initial = connections.size();
        bool anchored = false;
        std::size_t power_count = 0;
        std::size_t unit = 0;
        for (const auto& slot : package.slots) {
            ++unit;
            if (slot.power) ++power_count;
            anchored |= anchor == slot.path;
            require(instances.contains(slot.path) && !gates.contains(slot.path), "Missing or reused unit: " + slot.path);
            const auto* c = instances.at(slot.path);
            const auto* symbol = symbols.at({c->sheetfile, c->uuid});
            const auto& owner = one(one(*symbol, "instances"), "project");
            const auto paths = owner.find_all("path");
            const auto& file = c->sheetfile;
            require(paths.size() == hierarchy.preview(file).instances.size(), "Incomplete sheet instances");
            const auto sheet_path = "/" + netlist.root_uuid + slot.path.substr(0, slot.path.rfind('/'));
            const auto& path = named(owner, "path", sheet_path);
            const auto& ref = one(path, "reference").items.at(1);
            Fields fields{&ref};
            // The displayed property of a reused sheet belongs to one of its instances.
            const auto& displayed = named(*symbol, "property", "Reference").atom_at(2);
            if (displayed == fp.reference) {
                fields = reference_fields(*symbol, fp.reference);
                fields.push_back(&ref);
            } else {
                require(std::any_of(paths.begin(), paths.end(), [&](const Node* entry) {
                    return one(*entry, "reference").atom_at(1) == displayed;
                }), "Stale symbol reference");
            }
            auto& gate = gates.emplace(slot.path, Gate{&fp, c, symbol, &path, unit, fields, paths.size() > 1}).first->second;
            inspect_gate(slot, gate, part, pads);
        }
        require(anchored && power_count <= 1 && unit == part.library.size() &&
                connections.size() - initial == pads.size(), "Incomplete package: " + fp.reference);
    }
    require(gates.size() == instances.size(), "Unpackaged schematic instance");
    auto check_rows = [&](const UnitProject::Bom& rows) {
        for (const auto& [id, row] : rows) {
            require(parts.contains(id) && row.reference == parts.at(id).references.front()->atom,
                    "Stale BOM row: " + row.reference);
        }
    };
    require(project.bom.empty() || project.bom.size() == parts.size(), "Incomplete base BOM");
    check_rows(project.bom);
    for (const auto& [name, rows] : project.variants) {
        require(!name.empty(), "Missing variant name");
        check_rows(rows);
    }
}

void replace_revision(UnitProject& target, const UnitProject& expected, const UnitProject& replacement) {
    require(target == expected, "Stale project revision");
    auto next = replacement;
    static_assert(std::is_nothrow_swappable_v<UnitProject>);
    using std::swap;
    swap(target, next);
}

const UnitSlot& slot_of(const UnitProject& project, const Gate& gate) {
    return project.packages.at(gate.fp->uuid).slots.at(gate.unit - 1);
}

void check_assemblies(const UnitProject& project, const Gate& a, const Gate& b,
                      const PackageData& left, const PackageData& right) {
    require(a.fp->value == b.fp->value && a.fp->library_id == b.fp->library_id &&
            a.fp->mpn == b.fp->mpn && a.fp->dnp == b.fp->dnp &&
            a.fp->exclude_from_bom == b.fp->exclude_from_bom &&
            left.lib_id == right.lib_id && left.library == right.library &&
            left.supply == right.supply && left.dnp == right.dnp && left.overrides == right.overrides,
            "Incompatible packages or supplies");
    auto effective = [&](const Gate& gate, const UnitProject::Bom& overrides) {
        const auto& id = gate.fp->uuid;
        if (overrides.contains(id)) return overrides.at(id);
        if (project.bom.contains(id)) return project.bom.at(id);
        return UnitBomRow{gate.fp->reference, gate.fp->mpn, gate.fp->dnp};
    };
    auto compare = [&](const UnitProject::Bom& rows) {
        const auto x = effective(a, rows);
        const auto y = effective(b, rows);
        require(x.part_number == y.part_number && x.dnp == y.dnp, "Incompatible assembly overrides");
    };
    compare(project.bom);
    for (const auto& [name, rows] : project.variants) compare(rows);
}

struct ScanPoint {
    bool second_side;
    double line, along;
    std::string prefix;
    const KiCadFootprint* fp;
};

bool reserved(const UnitProject& project, const KiCadFootprint& fp, const PackageData& part,
              bool fix_dnp) {
    if (fp.locked || project.packages.at(fp.uuid).fixed_reference) return true;
    if (!fix_dnp) return false;
    if (fp.dnp) return true;
    for (const auto& [name, flag] : part.dnp) if (flag) return true;
    for (const auto& [name, rows] : project.variants)
        if (rows.contains(fp.uuid) && rows.at(fp.uuid).dnp) return true;
    return false;
}

}  // namespace

void UnitEdit::apply(UnitProject& project) const { replace_revision(project, before_, after_); }
void UnitEdit::undo(UnitProject& project) const { replace_revision(project, after_, before_); }

void MultiUnitPackager::validate(const UnitProject& project) {
    (void)Review(project);
}

UnitEdit MultiUnitPackager::preview_swap(const UnitProject& project, const std::string& first_path,
                                         const std::string& second_path) {
    const Review review(project);
    require(first_path != second_path && review.gates.contains(first_path) && review.gates.contains(second_path),
            "Select two distinct unit paths");
    const auto& a = review.gates.at(first_path);
    const auto& b = review.gates.at(second_path);
    const auto& first = slot_of(project, a);
    const auto& second = slot_of(project, b);
    require(!a.shared && !b.shared && !first.swap_group.empty() && first.swap_group == second.swap_group,
            "Units are shared or not interchangeable");
    check_assemblies(project, a, b, review.parts.at(a.fp->uuid), review.parts.at(b.fp->uuid));

    UnitEdit edit(project);
    Changes changes;
    auto expected = review.connections;
    std::set<std::string> routed;
    auto collect = [&](const auto& items) {
        for (const auto& item : items) routed.insert(item.net_name);
    };
    collect(review.board.segments);
    collect(review.board.arcs);
    collect(review.board.vias);
    collect(review.board.zones);

    auto move = [&](const Gate& from, const Gate& to) {
        const auto& src = *from.component;
        const auto& dst = *to.component;
        auto& sheet = changes.sheets[src.sheetfile];
        rename(sheet, from.references, dst.reference);
        for (const auto* node : {from.symbol, from.instance})
            sheet.set(one(*node, "unit").items.at(1), std::to_string(to.unit), false);

        auto& package = edit.after_.packages.at(to.fp->uuid);
        package.slots.at(to.unit - 1).path = src.path;
        const auto& target = review.parts.at(to.fp->uuid);
        const auto& board_node = *target.footprint;
        const auto& path = one(board_node, "path").items.at(1);
        if (path.atom == dst.path) {
            changes.board.set(path, src.path);
            if (const auto* file = board_node.find("sheetfile")) changes.board.set(file->items.at(1), src.sheetfile);
            if (const auto* name = board_node.find("sheetname")) changes.board.set(name->items.at(1), src.sheetname);
        }

        // Match by local pin position, never by enumeration order. The
        // physical pad and net may change, the logical role may not.
        const auto& inputs = target.library.at(std::to_string(from.unit));
        const auto& outputs = target.library.at(std::to_string(to.unit));
        std::map<Position, const Terminal*> positions;
        for (const auto& [pad, terminal] : outputs)
            require(positions.emplace(terminal.position, &terminal).second, "Ambiguous stacked pins");
        require(inputs.size() == outputs.size(), "Unequal pin counts");
        for (const auto& [number, pin] : inputs) {
            require(positions.contains(pin.position), "Unequal pin positions");
            const auto& other = *positions.at(pin.position);
            require(other.type == pin.type && other.name == pin.name &&
                    pin.type != "unspecified" && pin.type != "no_connect", "Incompatible pin roles");
            const Review::Pad old_pad{from.fp->uuid, number};
            const Review::Pad new_pad{to.fp->uuid, other.number};
            const auto& net = std::get<2>(review.connections.at(old_pad));
            expected.at(new_pad) = review.connections.at(old_pad);
            edit.moves_.push_back({src.path, pin.type, net, from.fp->uuid, number, to.fp->uuid, other.number});
            sheet.set(named(*from.symbol, "pin", number).items.at(1), other.number);
            if (net == std::get<2>(review.connections.at(new_pad))) continue;
            const auto& pad = named(board_node, "pad", other.number);
            const auto& field = one(pad, "net");
            require(!net.empty() && !routed.contains(net) && field.size() == 2 && field.items[1].quoted,
                    "Swap needs unrouted named pad nets");
            changes.board.set(field.items[1], net);
        }
    };
    move(a, b);
    move(b, a);
    changes.apply(edit.after_);
    require(Review(edit.after_).connections == expected, "Unexpected netlist change during unit swap");
    return edit;
}

UnitEdit GeoReannotator::preview(const UnitProject& project, GeoScan scan) {
    const Review review(project);
    UnitEdit edit(project);
    std::set<std::string> assigned;
    std::vector<ScanPoint> points;
    for (const auto& fp : review.board.footprints) {
        if (reserved(project, fp, review.parts.at(fp.uuid), scan.fix_dnp)) {
            assigned.insert(fp.reference);
            edit.renames_.emplace(fp.uuid, RefDesRename{fp.reference, fp.reference});
            continue;
        }
        double x = fp.position_um.x * (scan.reverse_x ? -1 : 1);
        double y = fp.position_um.y * (scan.reverse_y ? -1 : 1);
        if (scan.along == GeoScan::Axis::Y) std::swap(x, y);
        points.push_back({(fp.layer == "B.Cu") != scan.bottom_first, y, x, prefix(fp.reference), &fp});
    }
    // Group exact coordinates first. Reverse the traversal coordinate only,
    // keeping prefix and UUID ties ascending even on a return pass.
    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) {
        return std::tie(a.second_side, a.line) < std::tie(b.second_side, b.line);
    });
    std::map<std::string, std::size_t> counters;
    bool reverse = false;
    for (auto begin = points.begin(); begin != points.end();) {
        const auto end = std::find_if(begin, points.end(), [&](const auto& p) {
            return p.second_side != begin->second_side || p.line != begin->line;
        });
        std::sort(begin, end, [reverse](const auto& a, const auto& b) {
            if (a.along != b.along) return reverse ? a.along > b.along : a.along < b.along;
            return std::tie(a.prefix, a.fp->uuid) < std::tie(b.prefix, b.fp->uuid);
        });
        for (auto it = begin; it != end; ++it) {
            std::string next;
            do {
                next = it->prefix + std::to_string(++counters[it->prefix]);
            } while (!assigned.insert(next).second);
            edit.renames_.emplace(it->fp->uuid, RefDesRename{it->fp->reference, next});
        }
        reverse = scan.snake && !reverse && end != points.end() && end->second_side == begin->second_side;
        begin = end;
    }

    Changes changes;
    for (const auto& [id, mapping] : edit.renames_) {
        const auto& ref = mapping.new_ref;
        rename(changes.board, review.parts.at(id).references, ref);
        for (const auto& slot : project.packages.at(id).slots) {
            const auto& gate = review.gates.at(slot.path);
            rename(changes.sheets[gate.component->sheetfile], gate.references, ref);
        }
        if (!edit.after_.bom.empty()) edit.after_.bom.at(id).reference = ref;
        for (auto& [name, rows] : edit.after_.variants)
            if (rows.contains(id)) rows.at(id).reference = ref;
    }
    changes.apply(edit.after_);
    require(Review(edit.after_).connections == review.connections, "Netlist drift during re-annotation");
    return edit;
}

}  // namespace kr
