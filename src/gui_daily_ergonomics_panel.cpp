// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_daily_ergonomics_panel.hpp"

#include "board_shapes.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "kr/audit_report.hpp"
#include "kr/dru_rules.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/portable_from_chars.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using D = EditDimension;
namespace fs = std::filesystem;

bool pressed(ImGuiKey key) { return ImGui::IsKeyPressed(key, false); }
bool shortcut(ImGuiKey key) {
    const auto& io = ImGui::GetIO();
    return !io.WantTextInput && !ImGui::IsAnyItemActive() &&
           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
           (io.KeyCtrl || (io.ConfigMacOSXBehaviors && io.KeySuper)) && !io.KeyAlt && !io.KeyShift && pressed(key);
}

std::optional<double> measurement(const std::string& text, std::string_view unit) {
    if (text.empty()) return {};
    double n = 0;
    const auto end = text.data() + text.size();
    const auto r = from_chars_double(text.data(), end, n);
    if (r.ec == std::errc{} && r.ptr == end && std::isfinite(n)) return n;
    if ((unit == "s" || unit == "C" || unit == "MHz" || unit == "MiB") && text.ends_with(unit)) {
        const auto last = end - unit.size();
        const auto number = from_chars_double(text.data(), last, n);
        if (number.ec == std::errc{} && number.ptr == last && std::isfinite(n)) return n;
    }
    // Bare numbers use the field unit. Convert explicit units only within that dimension.
    struct Unit { std::string_view name; D kind; double scale; };
    constexpr Unit units[] = {{"um", D::length, 1}, {"mm", D::length, 1000}, {"deg", D::angle, 1},
                              {"V", D::voltage, 1}, {"mV", D::voltage, 0.001}, {"pF", D::capacitance, 1e-12}, {"ps", D::time, 1},
                              {"s", D::time, 1e12}, {"ohm", D::resistance, 1}, {"H", D::inductance, 1}};
    for (const auto& u : units) {
        if (unit != u.name) continue;
        const auto value = edit_measurement(text, u.kind);
        if (!value) return {};
        const double result = *value / u.scale;
        if (std::isfinite(result) && (result != 0 || *value == 0)) return result;
    }
    return {};
}

std::string decimal(double value) {
    char buffer[64];
    return {buffer, std::to_chars(buffer, buffer + sizeof buffer, value).ptr};
}

std::string local_module(const fs::path& project, const std::string& id) {
    const auto colon = id.find(':');
    const auto file = fs::path(id.substr(0, colon) + ".pretty") / (id.substr(colon + 1) + ".kicad_mod");
    std::vector<fs::path> roots{project, project / "footprints"};
#ifdef _WIN32
    const auto add_root = [&](const wchar_t* name, const fs::path& suffix) {
        wchar_t* raw = nullptr;
        if (_wdupenv_s(&raw, nullptr, name) != 0 || !raw) return;
        std::unique_ptr<wchar_t, decltype(&std::free)> dir(raw, &std::free);
        roots.push_back(fs::path(dir.get()) / suffix);
    };
    add_root(L"KICAD10_FOOTPRINT_DIR", {});
    add_root(L"ProgramFiles", "KiCad/10.0/share/kicad/footprints");
#else
    if (const auto* dir = std::getenv("KICAD10_FOOTPRINT_DIR")) roots.emplace_back(dir);
#ifdef __APPLE__
    roots.emplace_back("/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints");
#else
    roots.emplace_back("/usr/share/kicad/footprints");
#endif
#endif
    for (const auto& root : roots) {
        std::ifstream in(root / file, std::ios::binary);
        if (in) return {std::istreambuf_iterator<char>(in), {}};
    }
    throw std::invalid_argument("Install " + id + " in the project or set KICAD10_FOOTPRINT_DIR.");
}

// Use the local land pattern. Never infer pad dimensions from a package code.
std::string footprint(const fs::path& project, const SchematicSymbol& symbol, double x, double y) {
    const auto source = local_module(project, symbol.footprint);
    const auto mod = parse_kicad_sexpr(source);
    if (mod.head() != "footprint" || mod.find_all("pad").size() != 2)
        throw std::invalid_argument("Select a two-pad footprint.");
    std::string raw = "(footprint " + quote_kicad_string(symbol.footprint) + " (layer \"F.Cu\") (at " +
                      decimal(x) + " " + decimal(y) + ")";
    const auto property = [&](const std::string& name, const std::string& value) {
        raw += " (property " + quote_kicad_string(name) + " " + quote_kicad_string(value) +
               " (at 0 0) (layer \"F.Fab\") (hide yes))";
    };
    bool reference = false, value = false;
    for (const auto* field : mod.find_all("property")) {
        const auto& name = field->atom_at(1);
        if (name != "Reference" && name != "Value") continue;
        auto& seen = name == "Reference" ? reference : value;
        if (seen) throw std::invalid_argument("Duplicate footprint field.");
        seen = true;
        const auto& atom = field->items.at(2);
        auto bytes = source.substr(field->byte_start, field->byte_end - field->byte_start);
        bytes.replace(atom.byte_start - field->byte_start, atom.byte_end - atom.byte_start,
                      quote_kicad_string(name == "Reference" ? symbol.reference : symbol.value));
        raw += " " + bytes;
    }
    if (!reference) property("Reference", symbol.reference);
    if (!value) property("Value", symbol.value);
    for (const auto& field : symbol.extra_properties) property(field.key, field.value);
    for (const auto& item : mod.items) {
        if (!item.is_list) continue;
        const auto& key = item.head();
        if (key != "pad" && key != "attr" && key != "model" && !key.starts_with("fp_")) continue;
        if (item.find("net")) throw std::invalid_argument("The footprint already has a net.");
        auto bytes = source.substr(item.byte_start, item.byte_end - item.byte_start);
        if (const auto* uuid = item.find("uuid")) bytes.erase(uuid->byte_start - item.byte_start, uuid->byte_end - uuid->byte_start);
        raw += " " + bytes;
    }
    return raw + ")";
}

struct RuleCheck {
    KiCadDesignRules rules;
    UnifiedAuditOptions options;
    BoardGrade before;
    double gap = 0;

    RuleCheck(const GuiDesign& design, const KiCadPcb& board) {
        if (design.project) rules = parse_kicad_project_rules(*design.project);
        if (design.rules) {
            options.raw_dru_text = *design.rules;
            rules.custom_rules = parse_kicad_dru_rules(*design.rules, &rules.warnings);
        }
        DruEngineConfig config;
        config.raw_dru_text = options.raw_dru_text;
        const auto engine = DruRuleEngine::compile(board, rules, config);
        if (!engine.ok()) throw std::invalid_argument("Resolve the project rule errors first.");
        gap = std::max(engine.pair_clearance_bound_um(), rules.board_rules.min_clearance_um.value_or(0));
        before = grade_kicad_pcb(board, &rules, options);
    }

    void check(const KiCadPcb& board, const KiCadFootprint& part, const std::vector<KiCadSegment>& tracks) const {
        const auto edges = detail::read_edge_cuts(board);
        const auto contours = detail::density_contours(board);
        const auto clear = [&](Vec2 point, const Shape& copper, const std::string& layer, const std::string& net) {
            if (!edges.segments.empty()) {
                bool inside = false;
                for (const auto& ring : contours) if (point_in_polygon(point, ring)) inside = !inside;
                if (!inside) throw std::invalid_argument("Check the board outline and position.");
                for (const auto& edge : edges.segments)
                    if (dist_shape_shape(copper, Shape::capsule(edge.a, edge.b, edge.half_stroke_um)) <=
                        rules.board_rules.min_copper_edge_clearance_um.value_or(0))
                        throw std::invalid_argument("Move away from the board edge.");
            }
            for (const auto& zone : board.zones) {
                if (!zone.on_layer(layer)) continue;
                if (zone.is_keepout && dist_shape_shape(copper, zone.area()) <= kZeroGap)
                    throw std::invalid_argument("Move out of the keepout.");
                if (!net.empty() && zone.net_name == net) continue;
                for (const auto& fill : zone.filled_polygons)
                    if (fill.layer == layer && dist_shape_shape(copper, Shape::polygon(fill.pts_um)) <= gap)
                        throw std::invalid_argument("Move away from the copper fill.");
            }
        };
        for (const auto& pad : part.pads)
            for (const auto& layer : pad.copper_layers)
                clear(pad.position_um, pad.copper_shape_world(), layer, pad.net_name);
        for (const auto& track : tracks)
            clear(track.start_um, Shape::capsule(track.start_um, track.end_um, track.width_um / 2),
                  track.layer, track.net_name);
    }

    void verify(const GuiDesign& preview) const {
        const auto board = read_kicad_pcb(preview.board, UnknownBoardToken::Preserve);
        const auto after = grade_kicad_pcb(board, &rules, options);
        if (!after.dru_reader_errors.empty() || !std::includes(before.violation_ids.begin(), before.violation_ids.end(),
                                                              after.violation_ids.begin(), after.violation_ids.end()))
            throw std::invalid_argument("The preview fails the project rule check.");
    }
};

void place(GuiDocument& doc, const KiCadPcb& board, SchematicSymbol symbol, double x, double y) {
    if (std::abs(x) > 2147.483647 || std::abs(y) > 2147.483647)
        throw std::invalid_argument("Enter coordinates in the KiCad range.");
    const RuleCheck check(*doc.snapshot().design, board);
    const auto prefix = symbol.reference.substr(0, 1);
    int number = 1;
    do { symbol.reference = prefix + std::to_string(number++); } while (board.find_footprint(symbol.reference));
    GuiCommand command;
    command.base_revision = doc.revision();
    command.edits.append_raw_elements.push_back(footprint(doc.path().parent_path(), symbol, x, y));
    doc.stage(command);
    try {
        const auto added = read_kicad_pcb(doc.preview()->board, UnknownBoardToken::Preserve);
        preview_pose(added, doc.revision(), symbol.reference, 0, {}, [&](const auto& part, const auto& tracks) {
            check.check(added, part, tracks);
            return true;
        }, check.gap);
        check.verify(*doc.preview());
        doc.accept();
    } catch (...) {
        doc.cancel();
        throw;
    }
}
}  // namespace

bool MeasurementFields::input(const char* label, double& value, std::string_view unit, const std::string& key, bool whole) {
    const std::string id = key.empty() ? label : key;
    auto text = drafts.contains(id) ? drafts.at(id) : decimal(value);
    const bool enter = ImGui::InputText(label, &text, ImGuiInputTextFlags_EnterReturnsTrue |
                                                     ImGuiInputTextFlags_AutoSelectAll);
    const bool submit = enter || ImGui::IsItemDeactivatedAfterEdit();
    if (!submit && !ImGui::IsItemEdited() && !drafts.contains(id)) return false;
    if (ImGui::IsItemDeactivated() && pressed(ImGuiKey_Escape)) {
        drafts.erase(id);
        return false;
    }
    auto parsed = measurement(text, unit);
    if (whole && parsed && (std::trunc(*parsed) != *parsed || *parsed < std::numeric_limits<int>::min() ||
                            *parsed > std::numeric_limits<int>::max())) parsed.reset();
    if (parsed && submit) {
        drafts.erase(id);
        value = *parsed;
        return true;
    }
    drafts[id] = text;
    if (!parsed) ImGui::TextWrapped("Invalid number or unit. Use %s.", unit.empty() ? "a number" : std::string(unit).c_str());
    return false;
}

void MeasurementFields::integer(const char* label, int& value, std::string_view unit, const std::string& key) {
    double number = value;
    if (input(label, number, unit, key, true)) value = static_cast<int>(number);
}

bool MeasurementFields::option(const GuiOptionSpec& spec, double& value) {
    const auto width = ImGui::GetFrameHeight();
    const auto gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::max(width, ImGui::CalcItemWidth() - 2 * (width + gap)));
    bool changed = input("##Dbl", value, spec.unit, spec.id);
    ImGui::BeginDisabled(drafts.contains(spec.id));
    const double step = spec.id == "ai_guide_alpha" ? 0.05 : spec.unit == "mm" ? 0.5 : spec.unit == "um" ? 10.0 : 1.0;
    for (const auto sign : {-1, 1}) {
        ImGui::SameLine(0, gap);
        if (ImGui::Button(sign < 0 ? "-" : "+", {width, width})) {
            value += sign * step * (ImGui::GetIO().KeyCtrl ? 10 : 1);
            changed = true;
        }
    }
    ImGui::EndDisabled();
    return changed;
}

void DailyEdits::schematic(GuiSchematicEditor& editor) {
    quick_place(nullptr, nullptr, &editor);
}

void DailyEdits::quick_place(GuiDocument* document, const GuiPcb* pcb, GuiSchematicEditor* editor) {
    constexpr auto title = "Quick-Place";
    if (ImGui::Button(title) || shortcut(ImGuiKey_P)) {
        focus_ = true;
        input_.clear();
        error_.clear();
        coordinates_ = {};
        if (pcb) {
            x_ = pcb->camera().center.x / 1000;
            y_ = pcb->camera().center.y / 1000;
        }
        ImGui::OpenPopup(title);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quick-Place  %s+P", ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl");
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("10k 0603   /   100nF 0402 50V   /   4.7uH 4020");
    if (std::exchange(focus_, false)) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(20 * ImGui::GetFontSize());
    ImGui::InputText("Part", &input_);
    if (pcb) {
        coordinates_.input("X (mm)", x_, "mm");
        coordinates_.input("Y (mm)", y_, "mm");
    }
    const bool cancel = pressed(ImGuiKey_Escape);
    const bool apply = ImGui::Button(editor ? "Start placement" : "Place") || pressed(ImGuiKey_Enter);
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || cancel) ImGui::CloseCurrentPopup();
    else if (apply && coordinates_.valid()) {
        try {
            auto part = parse_quick_place(input_);
            if (editor) editor->choose_quick_part(std::move(part.symbol));
            else place(*document, pcb->board(), std::move(part.symbol), x_, y_);
            ImGui::CloseCurrentPopup();
        } catch (const std::exception& e) { error_ = e.what(); }
    }
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    ImGui::EndPopup();
}

void DailyEdits::edit_values(GuiDocument& document, const GuiPcb& pcb) {
    constexpr auto title = "Edit values";
    if (ImGui::Button(title) || shortcut(ImGuiKey_E)) {
        selection_.clear();
        error_.clear();
        tabs_.reset();
        if (const auto* item = pcb.selected(); item && (item->kind == GuiPcbKind::Pad || item->kind == GuiPcbKind::Part))
            selection_.push_back(pcb.board().footprints.at(item->index).reference);
        ImGui::OpenPopup(title);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Edit values  %s+E", ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl");
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool cancel = pressed(ImGuiKey_Escape);
    try {
        if (!tabs_) {
            ImGui::TextUnformatted("Select parts to edit together.");
            ImGui::BeginChild("Parts", {23 * ImGui::GetFontSize(), 10 * ImGui::GetTextLineHeightWithSpacing()});
            for (const auto& part : pcb.board().footprints) {
                if (part.locked || part.reference.empty()) continue;
                const auto& ref = part.reference;
                bool selected = std::find(selection_.begin(), selection_.end(), ref) != selection_.end();
                if (ImGui::Checkbox(ref.c_str(), &selected)) {
                    if (selected) selection_.push_back(ref);
                    else std::erase(selection_, ref);
                }
            }
            ImGui::EndChild();
            if (ImGui::Button("Select all")) {
                selection_.clear();
                for (const auto& part : pcb.board().footprints)
                    if (!part.locked && !part.reference.empty()) selection_.push_back(part.reference);
            }
            ImGui::SameLine();
            if (ImGui::Button("Edit") || pressed(ImGuiKey_Enter)) {
                tabs_.emplace(document.snapshot(), selection_);
                input_ = tabs_->current_value();
                error_.clear();
                focus_ = true;
            }
        } else {
            const std::string ref(tabs_->current());
            ImGui::TextUnformatted("Tab for next. Shift+Tab for previous.");
            ImGui::PushID(ref.c_str());
            if (std::exchange(focus_, false)) ImGui::SetKeyboardFocusHere();
            ImGui::InputText("Value", &input_, ImGuiInputTextFlags_AutoSelectAll);
            ImGui::PopID();
            const auto* original = pcb.board().find_footprint(ref);
            ImGui::Text("Preview  %s   %s -> %s", ref.c_str(), original ? original->value.c_str() : "", input_.c_str());
            const bool step = pressed(ImGuiKey_Tab);
            const bool back = ImGui::Button("Previous") || (step && ImGui::GetIO().KeyShift);
            ImGui::SameLine();
            const bool next = ImGui::Button("Next") || step;
            ImGui::SameLine();
            const bool apply = ImGui::Button("Apply") || pressed(ImGuiKey_Enter);
            if (!cancel && (back || next || apply)) {
                if (apply) {
                    // Keep the draft editable if a disk conflict stops Apply.
                    auto draft = *tabs_;
                    draft.tab(input_);
                    while (!draft.current().empty()) draft.tab(draft.current_value());
                    draft.commit(document);
                    tabs_.reset();
                    ImGui::CloseCurrentPopup();
                } else {
                    tabs_->tab(input_);
                    // tab() advances past the saved field. Stop at either end.
                    if (back || tabs_->current().empty()) tabs_->previous();
                    if (back) tabs_->previous();
                    input_ = tabs_->current_value();
                    focus_ = true;
                }
                error_.clear();
            }
        }
    } catch (const std::exception& e) { error_ = e.what(); }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || cancel) {
        tabs_.reset();
        ImGui::CloseCurrentPopup();
    }
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    ImGui::EndPopup();
}

void DailyEdits::rotate(GuiDocument& document, GuiPcb& pcb) {
    constexpr auto title = "Rotate";
    if (ImGui::Button(title) || shortcut(ImGuiKey_R)) {
        try {
            const auto* item = pcb.selected();
            if (!item || (item->kind != GuiPcbKind::Part && item->kind != GuiPcbKind::Pad))
                throw std::invalid_argument("Select a footprint or pad first.");
            const auto& board = pcb.board();
            const auto check = std::make_shared<RuleCheck>(*document.snapshot().design, board);
            rotation_ = std::make_unique<GuiRotationCard>(document, board.footprints.at(item->index).reference, 100,
                [check, &pcb](const auto& part, const auto& tracks) {
                    check->check(pcb.board(), part, tracks);
                    return true;
                }, check->gap);
            verify_ = [check](const GuiDesign& design) { check->verify(design); };
            input_ = "0";
            focus_ = true;
            error_.clear();
        } catch (const std::exception& e) { error_ = e.what(); }
        ImGui::OpenPopup(title);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rotate  %s+R", ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl");
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x - 16, viewport->WorkPos.y + 32},
                            ImGuiCond_Appearing, {1, 0});
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool cancel = pressed(ImGuiKey_Escape);
    if (rotation_) {
        ImGui::TextUnformatted("Angle from the initial position");
        const bool first = std::exchange(focus_, false);
        if (first) ImGui::SetKeyboardFocusHere();
        const bool changed = ImGui::InputText("Degrees", &input_, ImGuiInputTextFlags_AutoSelectAll);
        ImGui::TextUnformatted("Leave the field to nudge by 0.1 mm.");
        using Arrow = GuiRotationCard::Arrow;
        std::optional<Arrow> arrow;
        const auto nudge = [&](const char* label, ImGuiKey key, Arrow direction) {
            if (ImGui::Button(label) || (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(key))) arrow = direction;
        };
        nudge("Left", ImGuiKey_LeftArrow, Arrow::Left);
        ImGui::SameLine();
        nudge("Right", ImGuiKey_RightArrow, Arrow::Right);
        ImGui::SameLine();
        nudge("Up", ImGuiKey_UpArrow, Arrow::Up);
        ImGui::SameLine();
        nudge("Down", ImGuiKey_DownArrow, Arrow::Down);
        if (!cancel && (first || changed || arrow)) {
            try {
                const auto angle = measurement(input_, "deg");
                if (!angle) throw std::invalid_argument("Enter an angle in degrees or radians.");
                if (!arrow || !error_.empty()) rotation_->rotate(*angle);
                if (arrow) rotation_->nudge(*arrow);
                verify_(*document.preview());
                pcb.load({document.revision(), document.preview_handle().lock()}, false);
                error_.clear();
            } catch (const std::exception& e) {
                error_ = e.what();
                rotation_->discard_preview();
                pcb.load(document.snapshot(), false);
            }
        }
        if (error_.empty()) ImGui::TextUnformatted("DRC preview passed.");
        ImGui::BeginDisabled(!error_.empty());
        const bool apply = ImGui::Button("Apply") || pressed(ImGuiKey_Enter);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (!cancel && apply && error_.empty()) {
            try {
                rotation_->commit();
                rotation_.reset();
                verify_ = {};
                ImGui::CloseCurrentPopup();
            } catch (const std::exception& e) { error_ = e.what(); }
        }
    }
    if (ImGui::Button("Cancel") || cancel) {
        rotation_.reset();
        verify_ = {};
        pcb.load(document.snapshot(), false);
        ImGui::CloseCurrentPopup();
    }
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    ImGui::EndPopup();
}

void DailyEdits::board(GuiDocument& document, GuiPcb& pcb) {
    if (document.preview() && !rotation_) return;
    quick_place(&document, &pcb, nullptr);
    edit_values(document, pcb);
    rotate(document, pcb);
}

}  // namespace kr
