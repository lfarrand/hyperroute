// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/easyeda_pro_reader.hpp"
#include "gerber_zip.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using Loss = ProFidelity;
using F = InputFact;
using S = InputState;
constexpr double unit_um = 254.0;  // V2 and V3 store 0.01 inch, independent of canvas display units.

[[noreturn]] void malformed(std::string_view reason) {
    throw std::invalid_argument("input.record: " + std::string(reason));
}

std::string_view trim(std::string_view s) {
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    while (!s.empty() && detail::is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && detail::is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

Json parse(std::string_view text) {
    Json result;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(result, error)) malformed(error);
    return result;
}

const Json& field(const Json& value, std::string_view key, std::size_t index) {
    static const Json missing;
    if (value.kind == Kind::Array && index < value.arr_val.size()) return value.arr_val[index];
    auto it = value.obj_val.find(std::string(key));
    return it == value.obj_val.end() ? missing : it->second;
}

std::string text(const Json& v) {
    if (v.is_int) return std::to_string(v.int_val);
    if (v.kind != Kind::String || v.str_val.size() > 512) malformed("expected short string or ID");
    return v.str_val;
}

double number(const Json& v) {
    if (v.kind != Kind::Number || !valid_length_um(std::abs(v.num_val) * unit_um))
        malformed("invalid coordinate or dimension");
    return v.num_val;
}

double length(const Json& v) {
    const double n = number(v) * unit_um;
    if (n <= 0) malformed("nonpositive dimension");
    return n;
}

bool flag(const Json& v) {
    if (v.kind == Kind::Bool) return v.bool_val;
    if (v.kind == Kind::Null) return false;
    if (!v.is_int || (v.int_val != 0 && v.int_val != 1)) malformed("invalid flag");
    return v.int_val != 0;
}

// A V2 row has positional fields. A V3 row has the same semantic fields by name.
struct Row {
    std::string type, id, client;
    long long ticket = 0;
    Json data;
    std::string_view raw;

    const Json& get(std::string_view key, std::size_t index) const { return field(data, key, index); }
    std::string str(const std::string& key, std::size_t index) const {
        const auto& v = get(key, index);
        return v.kind == Kind::Null ? "" : text(v);
    }
    double num(const std::string& key, std::size_t index) const {
        const auto& v = get(key, index);
        return v.kind == Kind::Null ? 0 : number(v);
    }
    Vec2 point(const std::string& prefix, std::size_t index) const {
        return Vec2{number(get(prefix + "X", index)), number(get(prefix + "Y", index + 1))} * unit_um;
    }
};

// The outer ID can itself contain the delimiter. Only a pair of bars
// outside a JSON string separates the two objects.
std::size_t separator(std::string_view line) {
    bool quoted = false;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        if (quoted && line[i] == '\\')
            ++i;
        else if (line[i] == '"')
            quoted = !quoted;
        else if (!quoted && line[i] == '|' && line[i + 1] == '|')
            return i;
    }
    malformed("missing log separator");
}

struct Document {
    std::string type;
    std::vector<Row> rows;
    std::map<std::tuple<std::string, std::string, std::string>, std::size_t> latest;
    bool deleted = false;

    static bool newer(const Row& a, const Row& b) {
        return a.ticket > b.ticket || (a.ticket == b.ticket && a.client < b.client);
    }

    void update(Row row) {
        // PAD_NET uses the component as its outer ID, one mapping per pad.
        std::string pin;
        if (row.type == "PAD_NET" && row.data.kind == Kind::Object) {
            const auto pad = row.str("padId", 4);
            pin = pad.empty() ? "n:" + row.str("padNum", 2) : "i:" + pad;
        }
        auto [it, added] = latest.emplace(std::make_tuple(row.type, row.id, pin), rows.size());
        if (added) {
            rows.push_back(std::move(row));
            return;
        }
        auto& current = rows[it->second];
        if (newer(row, current))
            current = std::move(row);
        else if (row.ticket == current.ticket && row.client == current.client && row.raw != current.raw)
            malformed("conflicting revisions");
    }

    void finish() {
        // A PAD_NET tombstone has no body. It clears all earlier mappings
        // for its component, including any that arrived after the deletion.
        for (auto& r : rows) {
            if (r.type == "PAD_NET" && r.data.kind == Kind::Object) {
                const auto it = latest.find({r.type, r.id, ""});
                if (it != latest.end() && !newer(r, rows[it->second])) r.data.kind = Kind::String;
            }
            if (r.type == "DELETE_DOC" && r.data.kind == Kind::Object) deleted = flag(r.get("isDelete", 0));
        }
        std::erase_if(rows, [](const Row& r) { return r.data.kind == Kind::String || r.type == "DELETE_DOC"; });
    }
};

struct Project {
    InputBudget budget;
    std::map<std::string, Document> docs;
    std::optional<ProGeneration> generation;
    std::size_t remaining = 100000;
    std::size_t tokens = 1000000;

    void select(ProGeneration g) {
        if (generation && *generation != g) malformed("mixed project generations");
        generation = g;
    }

    template <class Consume> void lines(std::string_view bytes, Consume consume) {
        while (!bytes.empty()) {
            const auto end = bytes.find('\n');
            const auto line = trim(bytes.substr(0, end));
            bytes.remove_prefix(end == bytes.npos ? bytes.size() : end + 1);
            if (line.empty()) continue;
            budget.expand(1, 1);
            // Bound the retained JSON trees too, including nested arrays on one line.
            const auto cost = 1u + static_cast<std::size_t>(std::count_if(line.begin(), line.end(), [](char c) {
                                  return c == ',' || c == '[' || c == '{';
                              }));
            if (!remaining || line.size() > (256u << 10) || cost > tokens)
                throw std::length_error("input.limit: project record budget");
            --remaining;
            tokens -= cost;
            consume(line);
        }
    }

    void arrays(std::string_view name, std::string_view bytes) {
        select(ProGeneration::ArchiveV2);
        const auto slash = name.find('/');
        const auto kind = name.substr(0, slash);
        auto id = name.substr(slash + 1);
        if (id.ends_with(".epcb") || id.ends_with(".efoo")) id.remove_suffix(5);
        if (id.empty() || id.size() > 512 || id.find('/') != id.npos) malformed("invalid document ID");
        auto& doc = docs[std::string(id)];
        if (!doc.type.empty()) malformed("duplicate document");
        lines(bytes, [&](std::string_view line) {
            Row row;
            row.raw = line;
            row.data = parse(line);
            if (row.data.kind != Kind::Array) malformed("expected array");
            row.type = text(row.get("", 0));
            if (doc.type.empty()) {
                if (row.type != "DOCTYPE" || row.str("", 1) != kind || row.str("", 2) != "1.6")
                    throw std::invalid_argument("input.version: unsupported PCB or footprint document");
                doc.type = kind;
                return;
            }
            if (row.type == "DOCTYPE") malformed("repeated document header");
            const auto& key = row.get("", 1);
            if (key.kind == Kind::String || key.is_int) row.id = text(key);
            doc.rows.push_back(std::move(row));
        });
        if (doc.type.empty()) malformed("missing document header");
    }

    void log(std::string_view bytes) {
        select(ProGeneration::LogV3);
        Document* doc = nullptr;
        std::string client;
        lines(bytes, [&](std::string_view line) {
            const auto split = separator(line);
            const auto header = parse(line.substr(0, split));
            if (header.kind != Kind::Object) malformed("invalid log header");
            Row row;
            row.raw = line;
            row.type = text(field(header, "type", 0));
            auto body = trim(line.substr(split + 2));
            if (body.ends_with('|'))
                body.remove_suffix(1);
            else if (body != "\"\"")
                malformed("unterminated log record");
            row.data = parse(body);
            if (row.type == "DOCHEAD") {
                if (row.data.kind != Kind::Object || row.get("version", 0).kind != Kind::Null ||
                    row.get("updateTime", 0).kind != Kind::Null || row.get("yAxisDirection", 0).kind != Kind::Null)
                    throw std::invalid_argument("input.version: unsupported log generation");
                const auto uuid = text(row.get("uuid", 0));
                const auto kind = text(row.get("docType", 0));
                if (uuid.empty() || kind.empty()) malformed("empty document identity");
                doc = &docs[uuid];
                if (!doc->type.empty() && doc->type != kind) malformed("document type changed");
                doc->type = kind;
                client = text(row.get("client", 0));
                return;
            }
            if (!doc) malformed("record before DOCHEAD");
            const auto& ticket = field(header, "ticket", 0);
            if (!ticket.is_int || ticket.int_val < 0) malformed("invalid ticket");
            row.ticket = ticket.int_val;
            row.client = client;
            const auto& id = field(header, "id", 0);
            if (id.kind != Kind::Null) row.id = text(id);
            if (row.data.kind != Kind::Object && !(row.data.kind == Kind::String && row.data.str_val.empty()))
                malformed("invalid log body");
            doc->update(std::move(row));
        });
    }
};

using Members = std::map<std::string, std::string>;

Members unpack(std::string_view bytes, InputBudget& budget) {
    Members files;
    try {
        gerber_zip::read(
            bytes,
            [&](std::string name, std::string data) {
                if (!files.emplace(std::move(name), std::move(data)).second)
                    throw std::invalid_argument("input.corrupt: duplicate archive member");
            },
            [&](std::string_view, unsigned size) { budget.member(size, size); });
    } catch (const gerber_zip::Error& error) {
        using Reason = gerber_zip::Error::Kind;
        const std::string message = error.what();
        switch (error.kind) {
        case Reason::Encrypted:
            throw std::invalid_argument("input.encrypted: " + message);
        case Reason::Unsupported:
            throw std::invalid_argument("input.unsupported: " + message);
        case Reason::Path:
            throw std::invalid_argument("input.path: " + message);
        case Reason::Limit:
            throw std::length_error("input.limit: " + message);
        case Reason::Corrupt:
            throw std::invalid_argument("input.corrupt: " + message);
        }
    }
    return files;
}

Shape oblong(const Json& spec) {
    const double w = length(field(spec, "", 1));
    const double h = spec.arr_val.size() > 2 ? length(field(spec, "", 2)) : w;
    if (text(field(spec, "", 0)) == "RECT") return Shape::rect(-w / 2, -h / 2, w / 2, h / 2);
    if (w == h) return Shape::circle({}, w / 2);
    const Vec2 end{std::max(0.0, (w - h) / 2), std::max(0.0, (h - w) / 2)};
    return Shape::capsule(end * -1, end, std::min(w, h) / 2);
}

std::vector<Vec2> polygon(const Json& path) {
    const auto& a = path.arr_val;
    if (a.size() < 7 || a[2].str_val != "L" || a.size() % 2 == 0) return {};
    std::vector<Vec2> points{{number(a[0]) * unit_um, number(a[1]) * unit_um}};
    for (std::size_t i = 3; i < a.size(); i += 2) {
        if (a[i].kind == Kind::String) return {};
        points.push_back(Vec2{number(a[i]), number(a[i + 1])} * unit_um);
    }
    return points;
}

struct Projection {
    Board board;
    EasyEdaProBoard native;
    InputFacts& facts = board.input.emplace();
    std::map<std::string, int> layers, nets;
    std::string multi, outline;
    std::map<std::pair<std::string, std::string>, std::string> attrs, pin_nets;
    std::map<std::string, std::vector<const Row*>> footprints;
    InputBudget& budget;

    explicit Projection(InputBudget& b) : budget(b) {}

    void audit(const std::string& doc, const Row& r, Loss loss, std::string detail = {}) {
        native.audit.push_back({doc, r.type, r.id, loss, std::move(detail), std::string(r.raw)});
        if (loss == Loss::Unsupported)
            facts.issues.push_back({F::Geometry, S::Unsupported, r.id, native.audit.back().detail});
    }

    int net(const std::string& name) {
        if (name.empty()) return -1;
        auto [it, added] = nets.emplace(name, static_cast<int>(board.nets.size()));
        if (added) {
            board.nets.emplace_back().name = name;
            facts.issues.push_back({F::Nets, S::Unknown, name, "Undeclared net"});
        }
        return it->second;
    }

    void declarations(const Document& pcb) {
        std::string front, back;
        std::vector<std::pair<std::string, Layer>> stack;
        std::set<std::string> ids;
        for (const auto& r : pcb.rows) {
            if (r.type == "LAYER") {
                const auto type = r.str("layerType", 2);
                if (r.id.empty() || !ids.insert(r.id).second) malformed("duplicate or empty layer ID");
                const auto& status = r.get("status", 4);
                if (status.is_int && !(status.int_val & 1)) {
                    audit(native.pcb_id, r, Loss::PreservedUneditable, "Disabled layer");
                    continue;
                }
                auto assign = [&](std::string& id) {
                    if (!id.empty()) malformed("duplicate layer role");
                    id = r.id;
                };
                if (type == "MULTI")
                    assign(multi);
                else if (type == "OUTLINE")
                    assign(outline);
                else if (type == "TOP")
                    assign(front);
                else if (type == "BOTTOM")
                    assign(back);
                else if (type == "SIGNAL" || type == "PLANE") {
                    const auto name = "In" + std::to_string(stack.size() + 1) + ".Cu";
                    stack.push_back({r.id, {name, type == "PLANE"}});
                } else {
                    audit(native.pcb_id, r, Loss::PreservedUneditable, "Non-copper or unknown layer");
                    continue;
                }
            } else if (r.type == "NET") {
                if (r.id.empty() || !nets.emplace(r.id, static_cast<int>(board.nets.size())).second)
                    malformed("duplicate or empty net");
                board.nets.emplace_back().name = r.id;
            } else if (r.type == "ATTR") {
                const auto key = r.data.kind == Kind::Array && r.get("", 5).kind == Kind::String ? 5u : 7u;
                auto name = r.str("key", key);
                if (name == "DESIGNATOR") name = "Designator";
                if (name == "Footprint" || name == "Designator")
                    attrs[{r.str("parentId", 3), name}] = r.str("value", key + 1);
            } else if (r.type == "PAD_NET") {
                const auto pin = r.str("padId", 4);
                const auto key = pin.empty() ? "n:" + r.str("padNum", 2) : "i:" + pin;
                pin_nets[{r.id, key}] = r.str("padNet", 3);
            } else
                continue;
            audit(native.pcb_id, r, Loss::Exact);
        }
        if (!front.empty()) stack.insert(stack.begin(), {front, {"F.Cu"}});
        if (!back.empty()) stack.push_back({back, {"B.Cu"}});
        if (stack.size() > 64) throw std::length_error("input.limit: copper layer count");
        for (const auto& [id, layer] : stack) {
            layers[id] = static_cast<int>(board.layers.size());
            board.layers.push_back(layer);
        }
        facts.states[F::Layers] = layers.empty() ? S::Absent : S::Supplied;
        facts.states[F::Nets] = nets.empty() ? S::Absent : S::Supplied;
    }

    bool pad(const Row& r, const ProComponent& part) {
        if (board.pads.size() >= 100000) throw std::length_error("input.limit: placed pads");
        budget.expand(1, 1 + layers.size());
        const auto& spec = r.get("defaultPad", 10);
        const auto& hole = r.get("hole", 9);
        const auto& shape = field(spec, "", 0).str_val;
        const auto& drill = field(hole, "", 0).str_val;
        if ((shape != "ROUND" && shape != "RECT") ||
            (shape == "RECT" && spec.arr_val.size() > 3 && number(spec.arr_val[3]) != 0) ||
            (hole.kind != Kind::Null && drill != "ROUND" && drill != "RECT") ||
            !r.get("specialPad", 11).arr_val.empty() ||
            (r.data.kind == Kind::Object && !r.get("unusedInnerLayers", 0).arr_val.empty()))
            return false;
        const auto layer = r.str("layerId", 4);
        int index = -1;
        if (layer.empty()) return false;
        if (layer != multi && !(layer == "0" && !layers.contains(layer))) {
            if (!layers.contains(layer)) return false;
            index = layers.at(layer);
            if (part.placement.mirror_x) index = static_cast<int>(layers.size()) - 1 - index;
        }
        const auto pin = r.str("num", 5);
        std::string name = r.str("netName", 3);
        if (!part.id.empty()) {
            auto it = pin_nets.find({part.id, "i:" + r.id});
            if (it == pin_nets.end()) it = pin_nets.find({part.id, "n:" + pin});
            name = it != pin_nets.end() ? it->second : "";
        }
        const auto id = part.id.empty() ? r.id : part.id + "/" + r.id;
        const Transform local{r.point("center", 6), r.num("padAngle", 8)};
        Pad pad{part.designator, pin, net(name), part.placement.apply(local.offset), {}};
        if (!valid_length_um(std::abs(pad.pos.x)) || !valid_length_um(std::abs(pad.pos.y)))
            malformed("placed pad outside coordinate range");
        pad.copper.push_back({index, part.placement.apply(local.apply(oblong(spec)))});
        const bool plated = flag(r.get("plated", 15));
        double diameter = 0;
        if (hole.kind != Kind::Null) {
            const Transform offset{{r.num("padOffsetX", 12) * unit_um, r.num("padOffsetY", 13) * unit_um},
                                   r.num("relativeAngle", 14)};
            const auto cut = oblong(hole);
            const auto box = cut.bbox();
            diameter = std::min(box.x1 - box.x0, box.y1 - box.y0);
            const bool slot = cut.kind == Shape::Kind::Capsule;
            board.pad_clearances.push_back(
                {id, pad.net, 0, pad.copper, {part.placement.apply(local.apply(offset.apply(cut)))}, !plated && slot});
        }
        if (pad.net >= 0)
            board.nets[static_cast<std::size_t>(pad.net)].pads.push_back(static_cast<int>(board.pads.size()));
        board.pads.push_back(std::move(pad));
        native.pads.push_back({id, diameter, plated, part.placement.mirror_x});
        return true;
    }

    void component(const Row& r) {
        auto attr = [&](const std::string& key) {
            auto it = attrs.find({r.id, key});
            if (it != attrs.end()) return it->second;
            const auto& value = field(r.get("attrs", 7), key, 0);
            return value.kind == Kind::Null ? std::string{} : text(value);
        };
        const auto layer = r.str("layerId", 3);
        const auto side = layers.find(layer);
        const auto face = side == layers.end() ? "" : board.layers[static_cast<std::size_t>(side->second)].name;
        ProComponent part{r.id,
                          attr("Designator"),
                          attr("Footprint"),
                          {r.point("position", 4), r.num("angle", 6), face == "B.Cu"},
                          flag(r.get("locked", 8)),
                          false};
        auto it = footprints.find(part.footprint);
        if (it != footprints.end() && (face == "F.Cu" || face == "B.Cu")) {
            part.resolved = true;
            for (auto* p : it->second)
                if (!pad(*p, part)) part.resolved = false;
        }
        if (part.resolved)
            audit(native.pcb_id, r, Loss::Exact);
        else
            audit(native.pcb_id, r, Loss::Unsupported, "Missing local footprint, layer or pad geometry");
        native.components.push_back(std::move(part));
    }

    void track(const Row& r, int layer) {
        const bool arc = r.type != "LINE";
        const auto a = r.point("start", 5), b = r.point("end", 7);
        FixedWire wire{net(r.str("netName", 3)),
                       layer,
                       length(r.get("width", arc ? 10 : 9)),
                       {a},
                       flag(r.get("locked", arc ? 11 : 10))};
        if (arc) {
            const double angle = r.num("angle", 9);
            const double sweep = angle * std::numbers::pi / 180;
            if (!sweep || std::abs(sweep) >= 2 * std::numbers::pi || norm(b - a) == 0)
                malformed("invalid arc sweep or endpoints");
            const Vec2 center = (a + b) * 0.5 + Vec2{a.y - b.y, b.x - a.x} * (0.5 / std::tan(sweep / 2));
            const double radius = norm(a - center);
            if (!valid_length_um(radius)) malformed("invalid arc radius");
            const int n = arc_chord_count(radius, sweep, kArcChordErrorUm, 2);
            budget.expand(static_cast<std::size_t>(n), 1);
            for (int i = 1; i < n; ++i) wire.pts.push_back(center + rotate(a - center, angle * i / n));
            audit(native.pcb_id, r, Loss::Approximated, "Circular track represented by chords");
        } else
            audit(native.pcb_id, r, Loss::Exact);
        wire.pts.push_back(b);
        board.fixed_wires.push_back(std::move(wire));
    }

    void primitive(const Row& r) {
        if (r.type == "LAYER" || r.type == "NET" || r.type == "ATTR" || r.type == "PAD_NET") return;
        if (r.type == "COMPONENT") return component(r);
        if (r.type == "PAD") {
            if (pad(r, {})) return audit(native.pcb_id, r, Loss::Exact);
        } else if (r.type == "LINE" || r.type == "ARC" || r.type == "CARC") {
            auto it = layers.find(r.str("layerId", 4));
            if (it != layers.end()) return track(r, it->second);
        } else if (r.type == "POLY" && !outline.empty() && r.str("layerId", 4) == outline) {
            auto points = polygon(r.get("path", 6));
            if (!points.empty()) {
                board.boundaries.push_back(std::move(points));
                facts.states[F::Outline] = S::Supplied;
                return audit(native.pcb_id, r, Loss::Exact);
            }
        } else if (r.type == "POUR") {
            auto it = layers.find(r.str("layerId", 4));
            if (it != layers.end()) {
                ProPour pour{r.id, r.str("netName", 3), it->second, {}};
                for (const auto& ring : r.get("path", 8).arr_val) {
                    auto points = polygon(ring);
                    if (points.empty()) return audit(native.pcb_id, r, Loss::Unsupported, "Unsupported pour contour");
                    pour.rings_um.push_back(std::move(points));
                }
                if (pour.rings_um.empty()) malformed("missing pour path");
                native.pours.push_back(std::move(pour));
                return audit(native.pcb_id, r, Loss::PreservedUneditable, "Pour boundary is not verified copper");
            }
        } else if (r.type.starts_with("RULE")) {
            facts.states[F::Rules] = S::Unknown;
            return audit(native.pcb_id, r, Loss::PreservedUneditable, "Rule semantics unverified");
        } else if (r.type == "HEAD" || r.type == "META" || r.type == "CANVAS" || r.type == "POURED" ||
                   r.type == "VIA" || r.type == "STRING") {
            return audit(native.pcb_id, r, Loss::PreservedUneditable, "Source record only");
        }
        audit(native.pcb_id, r, Loss::Unsupported, "Unsupported primitive, shape or layer");
    }
};

void resolve(Project& project, Projection& out) {
    const Document* pcb = nullptr;
    for (auto& [uuid, doc] : project.docs) {
        if (project.generation == ProGeneration::LogV3) doc.finish();
        if (doc.deleted) continue;
        if (doc.type != "PCB" && doc.type != "FOOTPRINT") continue;
        std::set<std::pair<std::string, std::string>> identities;
        for (const auto& r : doc.rows) {
            if (r.type == "PAD" || r.type == "COMPONENT" || r.type == "LINE" || r.type == "ARC" || r.type == "CARC" ||
                r.type == "POUR" || r.type == "POLY") {
                if (r.id.empty() || !identities.emplace(r.type, r.id).second)
                    malformed("missing or duplicate primitive identity");
            }
        }
        if (doc.type == "PCB") {
            if (pcb) throw std::invalid_argument("input.unsupported: multiple live PCBs");
            pcb = &doc;
            out.native.pcb_id = uuid;
        } else {
            for (const auto& r : doc.rows) {
                if (r.type == "PAD") {
                    out.footprints[uuid].push_back(&r);
                    out.audit(uuid, r, Loss::Exact, "Local pad definition");
                } else
                    out.audit(uuid, r, Loss::PreservedUneditable, "Footprint source record only");
            }
        }
    }
    if (!pcb) throw std::invalid_argument("input.unsupported: no live PCB document");
    out.native.generation = *project.generation;
    out.board.name = out.native.pcb_id;
    out.facts.unit = "0.01 inch";
    out.facts.states = {{F::Units, S::Supplied}, {F::Geometry, S::Supplied}, {F::Outline, S::Absent},
                        {F::Spans, S::Unknown},  {F::Locks, S::Unknown},     {F::Rules, S::Absent},
                        {F::Fills, S::Unknown},  {F::Materials, S::Absent}};
    out.declarations(*pcb);
    for (const auto& r : pcb->rows) out.primitive(r);
    out.facts.issues.push_back(
        {F::Rules, out.facts.states[F::Rules], out.native.pcb_id,
         out.facts.states[F::Rules] == S::Absent ? "Missing routing rules" : "Unverified routing rules"});
}

}  // namespace

bool is_easyeda_pro_log(std::string_view prefix) {
    prefix = trim(prefix);
    const auto first = prefix.substr(0, prefix.find('\n'));
    return first.starts_with('{') && first.find("\"DOCHEAD\"") != first.npos && first.find("||") != first.npos;
}

BoardInput read_easyeda_pro_input(std::string_view bytes, std::string source, InputBudget budget) {
    if (bytes.size() > gerber_zip::max_archive) throw std::length_error("input.limit: project bytes");
    budget.member(bytes.size(), bytes.size());
    Project project;
    Members files;
    if (bytes.starts_with("PK")) {
        files = unpack(bytes, budget);
        project.budget = budget;
        for (const auto& [name, data] : files) {
            if (is_easyeda_pro_log(data))
                project.log(data);
            else if (name.starts_with("PCB/") || name.starts_with("FOOTPRINT/"))
                project.arrays(name, data);
        }
    } else if (bytes.starts_with("SQLite format 3")) {
        throw std::invalid_argument("input.unsupported: SQLite project database, supply an exported log");
    } else if (is_easyeda_pro_log(bytes)) {
        project.budget = budget;
        project.log(bytes);
    } else
        throw std::invalid_argument("input.format: expected Pro ZIP or DOCHEAD log");

    Projection out(project.budget);
    resolve(project, out);
    out.facts.source = {std::move(source), input_sha256(bytes),
                        out.native.generation == ProGeneration::ArchiveV2 ? "easyeda_pro_v2" : "easyeda_pro_v3"};
    return {std::move(out.board), std::move(out.native)};
}

}  // namespace kr
