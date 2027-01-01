// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_ghost_review.hpp"

#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/input_sha256.hpp"
#include "kr/version.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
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

GuiGhostReview::~GuiGhostReview() = default;

GhostDesign GuiGhostReview::snapshot() const {
    if (board_.path().empty() || board_.preview() || sheet_.pending() ||
        sheet_.path() != std::filesystem::path(board_.path()).replace_extension(".kicad_sch") ||
        sheet_.document().files().size() != 1)
        throw std::invalid_argument("Open the matching board and single root sheet. Finish all pending edits.");
    return {board_.snapshot().design->board, sheet_.document().files().begin()->second, std::string(studio_.script())};
}

bool GuiGhostReview::same_source() const {
    return edit_ && board_revision_ == board_.revision() && sheet_revision_ == sheet_.document().revision() &&
           !board_.preview() && !sheet_.pending() &&
           sheet_.path() == std::filesystem::path(board_.path()).replace_extension(".kicad_sch") &&
           sheet_.document().files().size() == 1;
}

bool GuiGhostReview::current() const {
    return same_source() && snapshot().sha256() == (preview_ && preview_->state() == State::Accepted ?
                                    preview_->delta().after_sha256 : edit_->base_sha256);
}

void GuiGhostReview::request(GhostDomain domain, std::string replacement) {
    if (busy_) return;
    try {
        if (preview_ && preview_->state() == State::Pending) reject();
        edit_.reset();
        preview_.reset();
        original_studio_.reset();
        const auto live = snapshot();
        message_.clear();
        edit_ = {domain, live.sha256(), std::move(replacement)};
        board_revision_ = board_.revision();
        sheet_revision_ = sheet_.document().revision();
        canvas_base_.clear();
        fixed_loads_ = false;
        inputs_ = {};
        inputs_.limits.thermal_cell_um = 1000;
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
    show_before_ = show_after_ = true;
    browsing_ = false;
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
    GhostModels a{live.sha256(), inputs_.decks[0], heat(inputs_.loads[0])};
    GhostModels b{after.sha256(), inputs_.decks[1], heat(inputs_.loads[1])};
    auto p = inputs_.limits;
    std::istringstream paths(inputs_.paths);
    paths.imbue(std::locale::classic());
    while (paths >> std::ws && !paths.eof()) {
        auto& path = p.paths.emplace_back();
        if (!(paths >> std::quoted(path.positive) >> std::quoted(path.negative)
                    >> path.width_um >> path.gap_um >> path.tolerance_um >> path.impedance_ohm
                    >> path.tolerance_ohm >> path.max_skew_ps >> path.max_reflection))
            throw std::invalid_argument("Enter two net names and seven limits for each pair.");
    }
    p.models = [a, b](const GhostDesign& d) { return d.sha256() == a.design_sha256 ? a : b; };
    if (fixed_loads_) {
        if (a.spice_deck != b.spice_deck || a.watts != b.watts)
            throw std::invalid_argument("Use the same deck and heat loads for fixed loads.");
        p.models = [a](const GhostDesign& d) { return GhostModels{d.sha256(), a.spice_deck, a.watts}; };
    }
    const auto proposal = *edit_;
    evaluate(proposal, p);
    if (fixed_loads_ && preview_ && preview_->delta().complete) {
        canvas_project_ = std::move(p);
        canvas_base_ = live.sha256();
    }
}

void GuiGhostReview::evaluate(const GhostEdit& edit, GhostProject p) {
    ai_provenance::ReviewTurn turn;
    turn.runtime.board_sha256 = input_sha256(snapshot().pcb);
    turn.runtime.model_pack_id = "native-editor";
    turn.runtime.model_pack_sha256 = input_sha256(turn.runtime.model_pack_id + KR_BUILD_COMMIT);
    turn.prompt_sha256 = input_sha256(edit.replacement);
    check(edit, std::move(p), std::move(turn));
}

void GuiGhostReview::browse(const GhostEdit& edit) {
    if (busy_ || (edit_ && !browsing_)) return;
    if (browsing_) reject();
    // A host can provide a revision-aware solver. Otherwise use only the
    // fixed loads that the engineer approved for this exact source.
    evaluate(edit, canvas_base_ == edit.base_sha256 ? canvas_project_ : inputs_.limits);
    browsing_ = true;
    if (!preview_->delta().complete) preview_->outline_blocked_edit();
}

void GuiGhostReview::configure() {
    if (!browsing_ || !edit_ || busy_ || !current()) return;
    auto proposal = *edit_;
    request(proposal.domain, std::move(proposal.replacement));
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
        if (!same_source() || snapshot().sha256() != edit_->base_sha256) throw std::runtime_error("The design changed during verification.");
        if (edit_->domain == GhostDomain::Schematic) {
            auto copy = sheet_;
            copy.replace_root(live.schematic);
            sheet_ = std::move(copy);
        } else if (edit_->domain == GhostDomain::Enclosure) {
            auto copy = std::make_unique<GuiEnclosureStudio>(studio_);
            copy->edit(live.enclosure, read_kicad_pcb(live.pcb));
            if (!copy->solid() || !copy->solid()->exportable() || !copy->solid()->collisions().empty())
                throw std::runtime_error("Check the wall, mesh and component clearance.");
            // Keep the preset, compiled solid and camera with the original script.
            std::swap(studio_, *copy);
            original_studio_ = std::move(copy);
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
    browsing_ = false;
    message_.clear();
    return true;
}

bool GuiGhostReview::reject() {
    if (busy_ || !edit_ || (preview_ && preview_->state() != State::Pending)) return false;
    if (preview_ && current()) preview_->reject(snapshot(), "Local editor");
    edit_.reset();
    browsing_ = false;
    message_.clear();
    return true;
}

bool GuiGhostReview::undo() {
    if (busy_ || !preview_ || preview_->state() != State::Accepted || !current()) return false;
    auto live = snapshot();
    if (!preview_->undo(live, "Local editor")) return false;
    if (edit_->domain == GhostDomain::Schematic) sheet_.undo();
    else if (edit_->domain == GhostDomain::Enclosure) studio_ = std::move(*original_studio_);
    else board_.undo();
    edit_.reset();
    return true;
}

namespace {
using Point = std::array<double, 3>;
ImU32 ink(GhostPalette::RGBA c) { return IM_COL32(c[0], c[1], c[2], c[3]); }

void paint(const GhostDiffPreview& review, GuiThemeId theme, double scale, const auto& pixel,
           bool pcb_only, bool before, bool after) {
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
    if (after) layer(review.geometry().after, ink(review.can_accept() ? pal.after : pal.blocked));
    if (before) layer(review.geometry().before, ink(pal.before));
}

std::string readings(const VerificationDelta& d) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto line = [&](const char* name, auto a, auto b) {
        out << name << "  " << a << " -> " << b << " (" << std::showpos << b - a << std::noshowpos << ")\n";
    };
    line("DRC", d.drc_before, d.drc_after);
    line("HPWL (um)", d.before.at("hpwl_um"), d.after.at("hpwl_um"));
    line("ERC", d.erc_before, d.erc_after);
    line("SPICE margin (V)", d.before.at("spice_margin_v"), d.after.at("spice_margin_v"));
    line("Peak temperature (C)", d.before.at("peak_c"), d.after.at("peak_c"));
    return out.str();
}
} // namespace

void GuiGhostReview::overlay(const GuiPcb& pcb, Vec2 origin, GuiThemeId theme) const {
    if (!preview_ || preview_->state() != State::Pending || (!browsing_ && !preview_->delta().complete) ||
        pcb.revision() != board_revision_ || !current()) return;
    paint(*preview_, theme, pcb.camera().scale * 1000, [&](const Point& p) {
        auto v = origin + pcb.camera().screen({1000 * p[0], 1000 * p[1]});
        return ImVec2(static_cast<float>(v.x), static_cast<float>(v.y));
    }, true, show_before_, show_after_);
}

void GuiGhostReview::sheet_overlay(Vec2 origin, double scale, GuiThemeId theme) const {
    if (!browsing_ || !preview_ || !current()) return;
    paint(*preview_, theme, scale, [&](const Point& p) {
        return ImVec2(static_cast<float>(origin.x + p[0]*scale), static_cast<float>(origin.y + p[1]*scale));
    }, false, true, true);
}

void GuiGhostReview::canvas(GuiThemeId theme) {
    const auto pal = ghost_palette(theme == GuiThemeId::Dark);
    const auto key = [](auto color, const char* text, bool& visible) {
        ImGui::PushStyleColor(ImGuiCol_Text, ink(color));
        ImGui::Checkbox(text, &visible);
        ImGui::PopStyleColor();
    };
    key(pal.before, "- Before", show_before_);
    ImGui::SameLine();
    key(preview_->can_accept() ? pal.after : pal.blocked, preview_->can_accept() ? "+ After" : "+ Blocked", show_after_);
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
    }, false, show_before_, show_after_);
    dl->PopClipRect();
}

void GuiGhostReview::draw(GuiThemeId theme, bool embedded) {
    if (browsing_ || (!edit_ && message_.empty())) return;
    const auto size = ImGui::GetMainViewport()->WorkSize;
    if (!embedded) ImGui::SetNextWindowSize({std::min(660.f, size.x * .94f), std::min(620.f, size.y * .9f)}, ImGuiCond_Appearing);
    if (embedded || ImGui::Begin("Review AI edit")) {
        const bool valid = current();
        if (edit_) {
            constexpr const char* names[]{"Placement", "Copper", "Schematic", "Enclosure"};
            const auto index = static_cast<unsigned>(edit_->domain);
            if (index < std::size(names)) ImGui::SeparatorText(names[index]);
        }
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
        if (edit_ && !valid) ImGui::TextWrapped("The design changed. Request a new preview.");
        if (valid && !preview_) {
            ImGui::Text("Candidate SHA-256   %.12s", input_sha256(edit_->replacement).c_str());
            ImGui::TextWrapped("Enter the project limits and the two SPICE and heat models. Include .probe in each deck.");
            auto& limits = inputs_.limits;
            ImGui::InputText("Probe", &limits.probe);
            ImGui::InputDouble("Minimum V", &limits.min_voltage);
            ImGui::InputDouble("Maximum V", &limits.max_voltage);
            ImGui::InputDouble("Parallel length limit (mm)", &limits.max_parallel_mm);
            ImGui::InputDouble("Parallel gap (mm)", &limits.parallel_gap_mm);
            ImGui::InputDouble("Coupling limit", &limits.max_coupling);
            ImGui::InputDouble("Thermal cell (um)", &limits.thermal_cell_um);
            ImGui::TextWrapped("Pairs (P N width gap tolerance in um, impedance tolerance in ohms, skew in ps, reflection)");
            ImGui::InputText("Pairs", &inputs_.paths);
            for (int i = 0; i < 2; ++i) {
                ImGui::PushID(i);
                ImGui::SeparatorText(i ? "After" : "Before");
                ImGui::InputTextMultiline("SPICE", &inputs_.decks[i], {-120, ImGui::GetFontSize()*5});
                ImGui::InputText("Heat (ref W)", &inputs_.loads[i]);
                ImGui::PopID();
            }
            ImGui::Checkbox("Use fixed loads for canvas commands on this revision", &fixed_loads_);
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
            const bool hidden = (!show_before_ || preview_->geometry().before.empty()) &&
                                (!show_after_ || preview_->geometry().after.empty());
            ImGui::BeginDisabled(!preview_->can_accept() || hidden);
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
