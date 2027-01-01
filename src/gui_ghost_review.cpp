// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_ghost_review.hpp"

#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/input_sha256.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using State = GhostDiffPreview::State;
struct Busy {
    bool& flag;
    explicit Busy(bool& value) : flag(value) { flag = true; }
    ~Busy() { flag = false; }
};

std::map<std::string, double> heat(const std::string& text) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    std::map<std::string, double> out;
    std::string ref;
    double watts;
    while (in >> ref)
        if (!(in >> watts) || !out.emplace(ref, watts).second)
            throw std::invalid_argument("Enter each reference and its power in watts once.");
    return out;
}
} // namespace

GuiGhostReview::GuiGhostReview(GuiDocument& b, GuiSchematicEditor& s, GuiEnclosureStudio& e)
    : board_(b), sheet_(s), studio_(e) {}

GhostDesign GuiGhostReview::snapshot() const {
    if (board_.path().empty() || board_.preview() || sheet_.pending() ||
        sheet_.path() != std::filesystem::path(board_.path()).replace_extension(".kicad_sch") ||
        sheet_.document().files().size() != 1)
        throw std::invalid_argument("Open the matching board and single root sheet. Finish all pending edits.");
    return {board_.snapshot().design->board, sheet_.document().files().begin()->second, std::string(studio_.script())};
}

bool GuiGhostReview::current() const {
    return edit_ && board_revision_ == board_.revision() && sheet_revision_ == sheet_.document().revision() &&
           !board_.preview() && !sheet_.pending() &&
           sheet_.path() == std::filesystem::path(board_.path()).replace_extension(".kicad_sch") &&
           sheet_.document().files().size() == 1 &&
           snapshot().sha256() == (preview_ && preview_->state() == State::Accepted ?
                                    preview_->delta().after_sha256 : edit_->base_sha256);
}

void GuiGhostReview::request(GhostDomain domain, std::string replacement) {
    if (busy_) return;
    try {
        const auto live = snapshot();
        if (preview_ && preview_->state() == State::Pending) reject();
        preview_.reset();
        message_.clear();
        edit_ = {domain, live.sha256(), std::move(replacement)};
        board_revision_ = board_.revision();
        sheet_revision_ = sheet_.document().revision();
        project_ = {};
        project_.thermal_cell_um = 1000;
        for (auto& deck : decks_) deck.clear();
        for (auto& load : loads_) load.clear();
    } catch (const std::exception& e) { message_ = e.what(); }
}

void GuiGhostReview::check(const GhostEdit& edit, GhostProject project, ai_provenance::ReviewTurn turn) {
    if (busy_) return;
    Busy guard(busy_);
    const auto live = snapshot();
    const auto doc = board_.snapshot();
    project.project_json = doc.design->project.value_or("");
    project.custom_rules = doc.design->rules.value_or("");
    project.enclosure = studio_.options();
    board_revision_ = doc.revision;
    sheet_revision_ = sheet_.document().revision();
    edit_ = edit;
    project_ = std::move(project);
    using ai_autofix_studio::AutoFix;
    preview_.reset(new GhostDiffPreview(AutoFix::preview_edit(live, edit, project_, std::move(turn), ledger_)));
    message_ = preview_->refusal();
}

void GuiGhostReview::check_inputs() {
    // Bind the two engineer-supplied models to these exact bytes. A proposed
    // edit cannot supply a deck, heat load, rule, attestation or verdict.
    auto live = snapshot();
    const auto after = AiRemediationLoop::stage_ghost(live, *edit_);
    GhostModels a{live.sha256(), decks_[0], heat(loads_[0])};
    GhostModels b{after.sha256(), decks_[1], heat(loads_[1])};
    auto p = project_;
    p.models = [a, b](const GhostDesign& d) { return d.sha256() == a.design_sha256 ? a : b; };
    ai_provenance::ReviewTurn turn;
    turn.runtime.board_sha256 = input_sha256(live.pcb);
    turn.runtime.model_pack_id = "native-editor";
    turn.runtime.model_pack_sha256 = input_sha256(turn.runtime.model_pack_id);
    turn.prompt_sha256 = input_sha256(edit_->replacement);
    check(*edit_, std::move(p), std::move(turn));
}

bool GuiGhostReview::accept() {
    if (busy_ || !preview_ || !preview_->can_accept()) return false;
    Busy guard(busy_);
    if (!current()) {
        message_ = "The design changed. Request a new preview.";
        return false;
    }
    auto live = snapshot();
    auto p = project_;
    p.enclosure = studio_.options();
    if (!preview_->accept(live, p, "Local editor")) {
        message_ = preview_->refusal();
        return false;
    }
    // The solver can process events. Check the editors again before publication.
    try {
        if (board_.revision() != board_revision_ || sheet_.document().revision() != sheet_revision_ ||
            snapshot().sha256() != edit_->base_sha256) throw std::runtime_error("The design changed during verification.");
        if (edit_->domain == GhostDomain::Schematic) {
            auto copy = sheet_;
            copy.replace_root(live.schematic);
            sheet_ = std::move(copy);
        } else if (edit_->domain == GhostDomain::Enclosure) {
            auto copy = std::make_unique<GuiEnclosureStudio>(studio_);
            copy->edit(live.enclosure, read_kicad_pcb(live.pcb));
            if (!copy->solid() || !copy->solid()->exportable() || !copy->solid()->collisions().empty())
                throw std::runtime_error("Check the wall, mesh and component clearance.");
            studio_ = std::move(*copy);
        } else {
            board_.apply_placement(read_kicad_pcb(live.pcb), board_revision_);
        }
    } catch (const std::exception& e) {
        preview_->undo(live, "Local editor");
        message_ = e.what();
        return false;
    }
    board_revision_ = board_.revision();
    sheet_revision_ = sheet_.document().revision();
    message_.clear();
    return true;
}

bool GuiGhostReview::reject() {
    if (busy_ || !edit_ || (preview_ && preview_->state() != State::Pending)) return false;
    if (preview_ && current()) preview_->reject(snapshot(), "Local editor");
    edit_.reset();
    message_.clear();
    return true;
}

bool GuiGhostReview::undo() {
    if (busy_ || !preview_ || preview_->state() != State::Accepted || !current()) return false;
    auto live = snapshot();
    if (!preview_->undo(live, "Local editor")) return false;
    if (edit_->domain == GhostDomain::Schematic) sheet_.undo();
    else if (edit_->domain == GhostDomain::Enclosure) studio_.edit(live.enclosure, read_kicad_pcb(live.pcb));
    else board_.undo();
    edit_.reset();
    return true;
}

namespace {
using Point = std::array<double, 3>;
ImU32 ink(GhostPalette::RGBA c) { return IM_COL32(c[0], c[1], c[2], c[3]); }

void paint(const GhostDiffPreview& review, GuiThemeId theme, double scale, const auto& pixel, bool pcb_only) {
    const auto pal = ghost_palette(theme == GuiThemeId::Dark);
    auto* list = ImGui::GetWindowDrawList();
    auto layer = [&](const auto& shapes, ImU32 color) {
        for (const auto& s : shapes) {
            if (s.points_mm.empty() || (pcb_only && s.layer.empty())) continue;
            const auto a = pixel(s.points_mm.front());
            const auto b = pixel(s.points_mm.back());
            const auto thickness = std::max(1.5f, static_cast<float>(scale * s.width_mm));
            const auto radius = static_cast<float>(scale * s.radius_mm);
            if (s.kind == GhostKind::Label) list->AddText(a, color, s.object.c_str());
            else if (s.kind == GhostKind::Via) {
                list->AddCircleFilled(a, std::max(2.f, radius), color);
                list->AddCircle(a, thickness / 2, IM_COL32(0, 0, 0, 200));
            } else if (radius > 0) {
                if (s.start_rad == s.end_rad) list->AddCircle(a, radius, color, 0, thickness);
                else {
                    list->PathArcTo(a, radius, static_cast<float>(s.start_rad), static_cast<float>(s.end_rad));
                    list->PathStroke(color, 0, thickness);
                }
            } else if (s.kind == GhostKind::Surface) {
                const auto mid = pixel(s.points_mm[1]);
                list->AddTriangleFilled(a, mid, b, (color & ~IM_COL32_A_MASK) | (24u << IM_COL32_A_SHIFT));
                list->AddTriangle(a, mid, b, color);
            } else if (s.kind == GhostKind::Component || (s.kind == GhostKind::Courtyard && s.points_mm.size() == 2)) {
                list->AddRectFilled(a, b, (color & ~IM_COL32_A_MASK) | (40u << IM_COL32_A_SHIFT));
                list->AddRect(a, b, color, 0, 0, 2);
                if (s.kind == GhostKind::Component) list->AddText(a, color, s.object.c_str());
            } else if (s.kind != GhostKind::Bounds) {
                for (std::size_t i = 1; i < s.points_mm.size(); ++i)
                    list->AddLine(pixel(s.points_mm[i - 1]), pixel(s.points_mm[i]), color, thickness);
                if (s.kind == GhostKind::Courtyard) list->AddLine(a, b, color, thickness);
            }
        }
    };
    // Draw the old width last so that both edges of a wider trace stay visible.
    layer(review.geometry().after, ink(review.can_accept() ? pal.after : pal.blocked));
    layer(review.geometry().before, ink(pal.before));
}

std::string readings(const VerificationDelta& d) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto line = [&](const char* name, auto a, auto b) {
        out << name << "  " << a << " -> " << b << " (" << std::showpos << b - a << std::noshowpos << ")\n";
    };
    line("DRC", d.drc_before, d.drc_after);
    line("ERC", d.erc_before, d.erc_after);
    line("SPICE margin (V)", d.before.at("spice_margin_v"), d.after.at("spice_margin_v"));
    line("Peak temperature (C)", d.before.at("peak_c"), d.after.at("peak_c"));
    return out.str();
}
} // namespace

void GuiGhostReview::overlay(const GuiPcb& pcb, Vec2 origin, GuiThemeId theme) const {
    if (!preview_ || preview_->state() != State::Pending || !preview_->delta().complete ||
        pcb.revision() != board_revision_ || !current()) return;
    paint(*preview_, theme, pcb.camera().scale * 1000, [&](const Point& p) {
        auto v = origin + pcb.camera().screen({1000 * p[0], 1000 * p[1]});
        return ImVec2(static_cast<float>(v.x), static_cast<float>(v.y));
    }, true);
}

void GuiGhostReview::canvas(GuiThemeId theme) {
    const auto pal = ghost_palette(theme == GuiThemeId::Dark);
    auto key = [](auto color, const char* text) {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ink(color)), "%s", text);
    };
    key(pal.before, "- Before");
    ImGui::SameLine();
    key(preview_->can_accept() ? pal.after : pal.blocked, preview_->can_accept() ? "+ After" : "+ Blocked");
    const bool solid = edit_->domain == GhostDomain::Enclosure;
    if (solid) {
        ImGui::SameLine();
        ImGui::TextUnformatted("Drag to rotate");
    }
    const auto start = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetFontSize() * 14};
    const ImVec2 end{start.x + size.x, start.y + size.y};
    ImGui::InvisibleButton("##GhostCanvas", size);
    if (solid && ImGui::IsItemActive()) yaw_ += ImGui::GetIO().MouseDelta.x * .01;
    const auto project = [&](const Point& p) {
        if (!solid) return Vec2{p[0], p[1]};
        const auto c = std::cos(yaw_), s = std::sin(yaw_);
        return Vec2{c*p[0] - s*p[1], .6*(s*p[0] + c*p[1]) - .8*p[2]};
    };
    Box bounds;
    for (auto* shapes : {&preview_->geometry().before, &preview_->geometry().after})
        for (const auto& shape : *shapes)
            for (const auto& p : shape.points_mm) {
                auto q = project(p);
                bounds.add(Box{q.x, q.y, q.x, q.y}.inflated(shape.radius_mm + shape.width_mm * .5));
            }
    if (bounds.empty()) return;
    const auto scale = .78 * std::min(size.x / std::max(.1, bounds.x1 - bounds.x0),
                                      size.y / std::max(.1, bounds.y1 - bounds.y0));
    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(start, end, theme == GuiThemeId::Dark ? IM_COL32(19, 26, 36, 255) : IM_COL32(249, 251, 255, 255));
    dl->PushClipRect(start, end, true);
    paint(*preview_, theme, scale, [&](const Point& p) {
        const auto v = (project(p) - Vec2{(bounds.x0 + bounds.x1)*.5, (bounds.y0 + bounds.y1)*.5}) * scale;
        return ImVec2(start.x + size.x/2 + static_cast<float>(v.x), start.y + size.y/2 + static_cast<float>(v.y));
    }, false);
    dl->PopClipRect();
}

void GuiGhostReview::draw(GuiThemeId theme, bool embedded) {
    if (!edit_ && message_.empty()) return;
    const auto size = ImGui::GetMainViewport()->WorkSize;
    if (!embedded) ImGui::SetNextWindowSize({std::min(660.f, size.x * .94f), std::min(620.f, size.y * .9f)}, ImGuiCond_Appearing);
    if (embedded || ImGui::Begin("Review AI edit")) {
        const bool valid = current();
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
        if (edit_ && !valid) ImGui::TextWrapped("The design changed. Request a new preview.");
        if (valid && !preview_) {
            ImGui::TextWrapped("Enter the project limits and the two SPICE and heat models. Include .probe in each deck.");
            ImGui::InputText("Probe", &project_.probe);
            ImGui::InputDouble("Minimum V", &project_.min_voltage);
            ImGui::InputDouble("Maximum V", &project_.max_voltage);
            ImGui::InputDouble("Parallel length limit (mm)", &project_.max_parallel_mm);
            ImGui::InputDouble("Parallel gap (mm)", &project_.parallel_gap_mm);
            ImGui::InputDouble("Coupling limit", &project_.max_coupling);
            ImGui::InputDouble("Thermal cell (um)", &project_.thermal_cell_um);
            for (int i = 0; i < 2; ++i) {
                ImGui::PushID(i);
                ImGui::SeparatorText(i ? "After" : "Before");
                ImGui::InputTextMultiline("SPICE", &decks_[i], {-120, ImGui::GetFontSize()*5});
                ImGui::InputText("Heat (ref W)", &loads_[i]);
                ImGui::PopID();
            }
            if (ImGui::Button("Check on CPU")) {
                try { check_inputs(); }
                catch (const std::exception& e) { message_ = e.what(); }
            }
        }
        if (valid && preview_ && preview_->state() == State::Pending) {
            if (preview_->delta().complete) {
                canvas(theme);
                ImGui::TextWrapped("%s", readings(preview_->delta()).c_str());
            }
            ImGui::BeginDisabled(!preview_->can_accept());
            if (ImGui::Button("Accept")) accept();
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (valid && preview_ && preview_->state() == State::Accepted) {
            if (ImGui::Button("Undo")) undo();
            ImGui::SameLine();
            if (ImGui::Button("Done")) edit_.reset();
        } else if (edit_ && (!preview_ || preview_->state() == State::Pending)) {
            if (ImGui::Button("Reject")) reject();
        } else if (ImGui::Button("Close")) {
            edit_.reset();
            message_.clear();
        }
    }
    if (!embedded) ImGui::End();
}
} // namespace kr
