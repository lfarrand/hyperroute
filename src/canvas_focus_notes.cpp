// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/canvas_focus_notes.hpp"

#include "kr/board_input.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {

bool SelectionFilter::selects(PcbFilter type, bool locked) const {
    constexpr auto gate = PcbFilter::LockedItems;
    return type != gate && pcb_.test(static_cast<std::size_t>(type)) &&
           (!locked || pcb_.test(static_cast<std::size_t>(gate)));
}

CanvasFocus::CanvasFocus(CanvasView view) : view_(std::move(view)) {
    background(view_.background);
}

void CanvasFocus::group(LayerGroup preset) {
    for (auto& [name, visible] : view_.layers) {
        switch (preset) {
        case LayerGroup::All: visible = true; break;
        case LayerGroup::Front: visible = name.starts_with("F."); break;
        case LayerGroup::Back: visible = name.starts_with("B."); break;
        case LayerGroup::Copper: visible = name.ends_with(".Cu"); break;
        case LayerGroup::Fab: visible = name.ends_with(".Fab"); break;
        }
    }
    // Keep one layer in view if the preset hides the active layer.
    if (presentation(view_.active) == InactiveLayers::Hide) {
        for (const auto& [name, visible] : view_.layers) {
            if (visible) {
                view_.active = name;
                break;
            }
        }
    }
}

void CanvasFocus::activate(std::string name) {
    show(name, true);
    view_.active = std::move(name);
}

void CanvasFocus::show(std::string_view name, bool visible) {
    auto it = view_.layers.find(name);
    if (it == view_.layers.end()) throw std::invalid_argument("Unknown layer");
    it->second = visible;
}

InactiveLayers CanvasFocus::presentation(std::string_view name) const {
    const auto it = view_.layers.find(name);
    if (it == view_.layers.end() || !it->second) return InactiveLayers::Hide;
    return name == view_.active ? InactiveLayers::Show : view_.inactive;
}

Vec2 CanvasFocus::screen(const GuiCamera& camera, Vec2 board_um) const {
    auto pixel = camera.screen(board_um);
    if (view_.flipped) pixel.x = camera.size.x - pixel.x;
    return pixel;
}

Vec2 CanvasFocus::world(const GuiCamera& camera, Vec2 pixel) const {
    if (view_.flipped) pixel.x = camera.size.x - pixel.x;
    return camera.world(pixel);
}

void CanvasFocus::focus(std::vector<std::string> nets, std::vector<std::string> parts) {
    constexpr std::uint32_t palette[] = {0x00d9ff, 0xffb532, 0xe67bff, 0x6aff79, 0xff6682, 0x928aff};
    std::vector<FocusChip> chips;
    std::uint32_t extra = 0;
    auto add = [&](FocusChip::Kind kind, auto& names) {
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        for (auto& name : names) {
            if (name.empty()) continue;
            // Use the color sequence of GuiCrossProbe for nets.
            if (chips.size() < std::size(palette)) {
                chips.push_back({kind, std::move(name), palette[chips.size()]});
            } else {
                do {
                    extra = (extra + 0x9e3779) & 0xffffff;
                } while (extra == 0xffffff || std::find(std::begin(palette), std::end(palette), extra)
                                             != std::end(palette));
                chips.push_back({kind, std::move(name), extra});
            }
        }
    };
    add(FocusChip::Kind::Net, nets);
    add(FocusChip::Kind::Part, parts);
    if (chips.empty()) throw std::invalid_argument("Select a net or a part");
    if (!prior_) prior_ = view_;
    view_.chips = std::move(chips);
}

void CanvasFocus::background(double intensity) {
    if (!std::isfinite(intensity)) throw std::invalid_argument("Invalid background intensity");
    view_.background = std::clamp(intensity, 0.0, 1.0);
}

double CanvasFocus::intensity(std::string_view net, std::string_view part) const {
    if (!prior_) return 1.0;
    for (const auto& chip : view_.chips) {
        if (chip.name == (chip.kind == FocusChip::Kind::Net ? net : part)) return 1.0;
    }
    return view_.background;
}

void CanvasFocus::escape() {
    if (!prior_) return;
    view_ = std::move(*prior_);
    prior_.reset();
}

namespace {

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid canvas note or anchor");
}

// Keep the local geometry and connection data. Compare the pad position separately.
// Lengths keep adjacent atoms distinct. White space between atoms has no effect.
void append_record(std::string& data, const KiCadSExpr& node, bool pad = false) {
    if (!node.is_list) {
        data += std::to_string(node.atom.size()) + ":" + node.atom;
        return;
    }
    data += '(';
    for (const auto& child : node.items) {
        if (pad && child.is_list && child.head() == "at") {
            for (std::size_t i = 3; i < child.size(); ++i) append_record(data, child.items[i]);
        } else {
            append_record(data, child);
        }
    }
    data += ')';
}

std::string digest(const std::optional<std::string>& file) {
    return file ? input_sha256(*file) : "";
}

}  // namespace

CanvasAnchors::CanvasAnchors(std::string document, const GuiDesign& design)
    : document_(std::move(document)) {
    require(!document_.empty());
    const auto board = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    const auto source = input_sha256(design.board);
    const auto project = digest(design.project);
    const auto rules = digest(design.rules);
    using Kind = CanvasAnchor::Kind;
    auto add = [&](Kind kind, const std::string& uuid, Vec2 position, const KiCadSExpr& node,
                   std::string data) {
        if (uuid.empty()) return;
        auto [it, unique] = objects_.try_emplace(uuid);
        if (!unique) {
            it->second.reset();
            return;
        }
        append_record(data, node, kind == Kind::Pad);
        it->second = CanvasAnchor{kind, document_, uuid, input_sha256(data), position, source, project, rules};
    };
    for (const auto& fp : board.footprints) {
        const auto& part = board.root.items.at(fp.top_level_index);
        const auto pads = part.find_all("pad");
        auto node = pads.begin();
        for (const auto& pad : fp.pads) {
            // The reader can skip an incomplete pad. Match the source span in this revision.
            while (node != pads.end() && (*node)->byte_start < pad.byte_start) ++node;
            require(node != pads.end() && (*node)->byte_start == pad.byte_start);
            std::string data;
            for (const auto* field : {&fp.uuid, &fp.reference, &fp.layer, &pad.net_name}) {
                data += std::to_string(field->size()) + ":" + *field;
            }
            if (const auto* at = part.find("at"); at && at->size() > 3) append_record(data, at->items[3]);
            add(Kind::Pad, pad.uuid, pad.position_um, **node, std::move(data));
        }
    }
    for (const auto& seg : board.segments) {
        add(Kind::Segment, seg.uuid, (seg.start_um + seg.end_um) * 0.5,
            board.root.items.at(seg.top_level_index), seg.net_name);
    }
}

std::size_t CanvasNotes::attach(const CanvasAnchors& board, CanvasAnchor::Kind kind,
                                std::string_view uuid, Vec2 label_um, std::string text) {
    const auto it = board.objects_.find(uuid);
    require(it != board.objects_.end() && it->second && it->second->kind == kind);
    require(!text.empty() && std::isfinite(label_um.x) && std::isfinite(label_um.y));
    notes_.push_back({*it->second, label_um, std::move(text)});
    return size();
}

void CanvasNotes::reorder(std::size_t from, std::size_t to) {
    require(from && from <= size() && to && to <= size());
    auto first = notes_.begin() + (from - 1);
    auto last = notes_.begin() + (to - 1);
    if (from < to) std::rotate(first, first + 1, last + 1);
    if (to < from) std::rotate(last, first, first + 1);
}

NoteLeader CanvasNotes::leader(std::size_t number, const CanvasAnchors& board) const {
    const auto& row = note(number);
    const auto& old = row.anchor;
    const auto it = board.objects_.find(old.uuid);
    if (old.document != board.document_ || it == board.objects_.end())
        return {AnchorState::Missing, row.label_um, {}};
    if (!it->second) return {AnchorState::Ambiguous, row.label_um, {}};
    const auto& current = *it->second;
    if (old.kind != current.kind || old.fingerprint != current.fingerprint ||
        old.project_sha256 != current.project_sha256 || old.rules_sha256 != current.rules_sha256)
        return {AnchorState::Changed, row.label_um, {}};
    const auto p = current.position_um;
    const bool moved = p.x != old.position_um.x || p.y != old.position_um.y;
    return {moved ? AnchorState::Moved : AnchorState::Current, row.label_um, p};
}

void CanvasNotes::resolve(std::size_t number, const CanvasAnchors& board) {
    require(leader(number, board).state == AnchorState::Current);
    notes_.at(number - 1).resolved = true;
}

namespace {

std::string quote(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

using Json = detail::JsonValue;
using Type = Json::Kind;

const Json& field(const Json& object, const char* key, Type type = Type::String) {
    const auto it = object.obj_val.find(key);
    require(it != object.obj_val.end() && it->second.kind == type);
    return it->second;
}

Vec2 point(const Json& row, const char* key) {
    const auto& v = field(row, key, Type::Array).arr_val;
    require(v.size() == 2 && v[0].kind == Type::Number && v[1].kind == Type::Number);
    return {v[0].num_val, v[1].num_val};
}

std::string hash_field(const Json& row, const char* key, bool optional = false) {
    const auto& s = field(row, key).str_val;
    require((optional && s.empty()) ||
            (s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos));
    return s;
}

}  // namespace

std::string CanvasNotes::save() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << R"({"schema":"hyperroute-canvas-notes","schema_version":1,"view":"pcb","notes":[)";
    auto xy = [&](Vec2 v) {
        out << '[' << (v.x == 0 ? 0 : v.x) << ',' << (v.y == 0 ? 0 : v.y) << ']';
    };
    const char* comma = "";
    for (const auto& row : notes_) {
        const auto& a = row.anchor;
        out << comma << R"({"document":)" << quote(a.document)
            << R"(,"board":)" << quote(a.board_sha256)
            << R"(,"project":)" << quote(a.project_sha256)
            << R"(,"rules":)" << quote(a.rules_sha256)
            << R"(,"kind":)" << (a.kind == CanvasAnchor::Kind::Pad ? "\"pad\"" : "\"segment\"")
            << R"(,"uuid":)" << quote(a.uuid) << R"(,"fingerprint":)" << quote(a.fingerprint)
            << R"(,"position_um":)";
        xy(a.position_um);
        out << R"(,"label_um":)";
        xy(row.label_um);
        out << R"(,"note":)" << quote(row.text)
            << R"(,"resolved":)" << std::boolalpha << row.resolved << '}';
        comma = ",";
    }
    return out.str() + "]}";
}

CanvasNotes CanvasNotes::load(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    const auto& version = field(root, "schema_version", Type::Number);
    require(root.obj_val.size() == 4 && field(root, "schema").str_val == "hyperroute-canvas-notes" &&
            version.is_int && version.int_val == 1 && field(root, "view").str_val == "pcb");
    CanvasNotes result;
    for (const auto& row : field(root, "notes", Type::Array).arr_val) {
        const auto& kind = field(row, "kind").str_val;
        require(row.obj_val.size() == 11 && (kind == "pad" || kind == "segment"));
        CanvasAnchor a{kind == "pad" ? CanvasAnchor::Kind::Pad : CanvasAnchor::Kind::Segment,
                       field(row, "document").str_val, field(row, "uuid").str_val,
                       hash_field(row, "fingerprint"), point(row, "position_um"),
                       hash_field(row, "board"), hash_field(row, "project", true),
                       hash_field(row, "rules", true)};
        const auto& text = field(row, "note").str_val;
        require(!a.document.empty() && !a.uuid.empty() && !text.empty());
        result.notes_.push_back({std::move(a), point(row, "label_um"), text,
                                 field(row, "resolved", Type::Bool).bool_val});
    }
    return result;
}

}  // namespace kr
