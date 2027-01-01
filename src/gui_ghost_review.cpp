// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_ghost_review.hpp"

#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/detour_via_explain.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/input_sha256.hpp"
#include "kr/version.hpp"
#include "teardrop_review.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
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

// Only the worker reads the snapshot. The editor can cancel at any time.
struct GuiGhostReview::Explanation {
    std::uint64_t revision;
    std::atomic<bool> cancel{false};
    std::future<SpanWitness> worker;
    std::optional<SpanWitness> result;

    Explanation(GuiSnapshot doc, SpanSelection selected) : revision(doc.revision),
        worker(std::async(std::launch::async, [this, doc, selected] {
            return explain_span(*doc.design, selected, 20000, [this] { return cancel.load(); });
        })) {}
    ~Explanation() { cancel = true; }
};

const SpanWitness* GuiGhostReview::explanation() const {
    if (!explanation_ || explanation_->cancel || explanation_->revision != board_.revision() ||
        board_.preview() || !explanation_->result) return nullptr;
    return &*explanation_->result;
}

void GuiGhostReview::explain(bool via, std::size_t index, std::uint64_t revision) {
    if (busy_ || board_.preview() || revision != board_.revision() || (explanation_ && !explanation_->result)) return;
    explanation_ = std::make_unique<Explanation>(board_.snapshot(), SpanSelection{via, index});
}

void GuiGhostReview::draw_explanation() {
    if (!explanation_) return;
    auto& job = *explanation_;
    if (job.revision != board_.revision() || board_.preview()) job.cancel = true;
    if (!job.result && job.worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        job.result = job.worker.get();
    if (ImGui::Begin("Route explanation")) {
        if (!job.result) {
            ImGui::TextUnformatted("Check the direct path and up to three other nets.");
            if (ImGui::Button("Cancel search")) job.cancel = true;
        } else {
            if (job.cancel) ImGui::TextUnformatted("Search cancelled or board changed.");
            else {
                ImGui::TextWrapped("%s", job.result->summary().c_str());
                if (job.result->replacement && ImGui::Button("Review copper swap"))
                    request(GhostDomain::Copper, *job.result->replacement);
            }
            if (ImGui::Button("Close explanation")) explanation_.reset();
        }
    }
    ImGui::End();
}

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

void GuiGhostReview::open_net(const std::string& net, std::optional<NetSweep> initial) {
    if (busy_ || board_.preview()) return;
    try {
        sweep_.emplace(board_.snapshot(), net);
        parameters_ = initial.value_or(sweep_->settings());
        sweep_->update(board_.snapshot(), parameters_, false);
    } catch (const std::exception& e) { message_ = e.what(); }
}

bool GuiGhostReview::review_net(const NetStackupPreview& session) {
    if (busy_ || board_.preview() || board_.path().empty()) return false;
    auto bytes = session.candidate(board_.snapshot());
    if (!bytes) return false;
    request(GhostDomain::Copper, std::move(*bytes));
    if (!edit_) return false;
    inputs_.limits.net_preview = std::make_shared<const NetStackupPreview>(session);
    return true;
}

void GuiGhostReview::draw_net() {
    if (!sweep_) return;
    bool open = true;
    ImGui::SetNextWindowSize({560, 540}, ImGuiCond_Appearing);
    if (ImGui::Begin("Selected net", &open)) {
        ImGui::TextWrapped("Net  %s", sweep_->net().c_str());
        ImGui::TextWrapped("Change all foils and the first dielectric. Keep the width differences on this net.");
        auto& p = parameters_;
        bool changed = ImGui::InputText("Fab profile ID", &p.fab);
        ImGui::TextWrapped("Use a supported profile such as jlcpcb_2l_standard.");
        bool dragging = false;
        const auto drag = [&](const char* name, double& x, float step) {
            changed |= ImGui::DragScalar(name, ImGuiDataType_Double, &x, step);
            dragging |= ImGui::IsItemActive();
            changed |= ImGui::IsItemDeactivatedAfterEdit();
        };
        drag("Copper (oz/ft2)", p.copper_oz, .05f);
        drag("Dielectric (um)", p.dielectric_um, 1);
        drag("Permittivity", p.epsilon_r, .01f);
        drag("Neck width (um)", p.neck_um, 1);
        drag("Required gap (um)", p.gap_um, 1);
        drag("Current (A)", p.current_a, .01f);
        drag("Via plating (um)", p.plating_um, .1f);
        const auto live = board_.snapshot();
        auto result = sweep_->result(live);
        if (changed || dragging || result.status == NetPreviewStatus::Estimate)
            result = sweep_->update(live, p, dragging);
        constexpr const char* labels[]{"Estimate", "Settled", "Violation", "StaleRevision",
                                       "MissingMaterial", "Unassessed"};
        ImGui::SeparatorText(labels[static_cast<unsigned>(result.status)]);
        if (!result.reason.empty()) ImGui::TextWrapped("%s", result.reason.c_str());
        if (result.reading) {
            const auto& r = *result.reading;
            ImGui::TextWrapped("%s  Z0 %.2f ohm, Zdiff %.2f ohm (equal tracks at the required gap)",
                               r.neck.c_str(), r.z0_ohm, r.zdiff_ohm);
            ImGui::TextWrapped("Ampacity %.3f A at %s", r.ampacity_a, r.current_limit.c_str());
            ImGui::TextWrapped("DC drop %.3f mV, largest %.3f mV at %s", r.drop_mv, r.largest_drop_mv,
                               r.drop_limit.c_str());
            const auto& c = r.clearance;
            ImGui::TextWrapped("Clearance margin %+.3f um on %s between %s and %s", r.margin_um(),
                               c.layer.c_str(), c.sides[0].object.c_str(), c.sides[1].object.c_str());
        }
        ImGui::BeginDisabled(dragging || board_.preview() || !sweep_->candidate(live));
        if (ImGui::Button("Review changes") && review_net(*sweep_)) open = false;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) open = false;
    }
    ImGui::End();
    if (!open) sweep_.reset();
}

std::uint64_t GuiGhostReview::sheet_revision() const {
    return sheet_.path().empty() ? 0 : sheet_.document().revision();
}

std::string GuiGhostReview::watch_sheet() const {
    if (!sheet_.path().empty() && !sheet_.pending() && sheet_.document().files().size() == 1 &&
        sheet_.path() == std::filesystem::path(board_.path()).replace_extension(".kicad_sch"))
        return sheet_.document().files().begin()->second;
    return {};
}

const ai_design::IntentFix* GuiGhostReview::verified_intent() const {
    if (!intent_fix_ || !preview_ || !preview_->can_accept() || !same_source()) return nullptr;
    return &*intent_fix_;
}

ai_design::IntentFix GuiGhostReview::verify_intent() const {
    const auto dir = board_.path().parent_path();
    const auto live = snapshot();
    return ai_design::verify_intent_fix(ai_design::IntentContract::load(dir), intent_id_, *preview_,
        live, AiRemediationLoop::stage_ghost(live, *edit_), ai_design::local_inputs(dir), solver_);
}

void GuiGhostReview::request(GhostDomain domain, std::string replacement, std::string requirement,
                             ai_design::MeasureIntent solver) {
    if (busy_) return;
    try {
        if (preview_ && preview_->state() == State::Pending) reject();
        edit_.reset();
        optimizer_.reset();
        gallery_.reset();
        replay_.reset();
        preview_.reset();
        original_studio_.reset();
        const auto live = snapshot();
        message_.clear();
        intent_fix_.reset();
        intent_id_ = std::move(requirement);
        solver_ = std::move(solver);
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
    if (project.net_preview && project.net_preview->candidate(doc) != edit.replacement)
        throw std::invalid_argument("The selected net changed. Start a new preview.");
    project.project_json = doc.design->project.value_or("");
    project.custom_rules = doc.design->rules.value_or("");
    project.enclosure = studio_.options();
    board_revision_ = doc.revision;
    sheet_revision_ = sheet_.document().revision();
    show_before_ = show_after_ = true;
    browsing_ = false;
    if (!edit_ || edit_->base_sha256 != edit.base_sha256 || edit_->replacement != edit.replacement ||
        edit_->domain != edit.domain) intent_id_.clear();
    intent_fix_.reset();
    replay_.reset();
    edit_ = edit;
    project_ = std::move(project);
    using ai_autofix_studio::AutoFix;
    preview_.reset(new GhostDiffPreview(AutoFix::preview_edit(live, edit, project_, std::move(turn), ledger_)));
    message_ = preview_->refusal();
    if (!intent_id_.empty() && preview_->can_accept()) {
        try {
            intent_fix_ = verify_intent();
            message_ = "Verified Ghost Fix for " + intent_id_;
        } catch (const std::exception& e) {
            message_ = e.what();
        }
    }
}

GhostProject GuiGhostReview::limits() const {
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
    return p;
}

void GuiGhostReview::request_optimization(pareto::Optimization options) {
    if (busy_ || (edit_ && preview_ && preview_->state() == State::Accepted)) return;
    request(GhostDomain::Placement, {});
    if (edit_) optimizer_ = std::move(options);
}

void GuiGhostReview::compare() {
    Busy guard(busy_);
    auto p = limits();
    auto doc = board_.snapshot();
    p.project_json = doc.design->project.value_or("");
    p.custom_rules = doc.design->rules.value_or("");
    p.enclosure = studio_.options();
    p.models = [deck = inputs_.decks[0], watts = heat(inputs_.loads[0])](const GhostDesign& d) {
        return GhostModels{d.sha256(), deck, watts};
    };
    auto result = pareto::optimize(snapshot(), p, *optimizer_);
    project_ = std::move(p);
    gallery_ = std::move(result);
    message_.clear();
}

void GuiGhostReview::draw_gallery() {
    const auto& g = *gallery_;
    ImGui::TextWrapped("%u verified, %u DRC refusals, %u over budget. %u steps, %u expansions.",
                       g.verified, g.pruned_drc, g.exhausted, g.steps, g.expansions);
    ImGui::TextUnformatted(g.learned_map ? "Learned congestion map" : "Physical demand map");
    if (g.front.empty()) ImGui::TextWrapped("No path met the goal and all checks.");
    for (const auto& reason : g.refusals) ImGui::TextWrapped("%s", reason.c_str());
    for (const auto& c : g.front) {
        const auto label = "Preview path " + std::to_string(c.path + 1);
        ImGui::Separator();
        if (ImGui::Button(label.c_str())) {
            check(c.edit, project_, pareto::optimization_turn(snapshot(), *optimizer_));
            const bool changed = !preview_ || preview_->delta().json() != c.evidence.json();
            if (!changed) {
                replay_ = *c.replay;
                scrub(static_cast<int>(replay_->size()));
            }
            gallery_.reset();
            if (changed) {
                reject();
                message_ = "The evidence changed. Compare the copies again.";
            }
            return;
        }
        for (const auto& step : c.steps) ImGui::TextWrapped("%s", step.c_str());
        auto row = [&](const char* name, auto field) {
            ImGui::TextWrapped("%s  %.17g -> %.17g (%+.17g)", name, double(c.baseline.*field),
                               double(c.result.*field), double(c.delta.*field));
        };
        using pareto::Score;
        row("DRC", &Score::drc_violations);
        row("Opens", &Score::unrouted_opens);
        row("Peak C", &Score::max_temp_c);
        row("EMC risk", &Score::emc_risk_score);
        row("Unassessed EMC", &Score::unassessed_emc);
        row("SI peak", &Score::si_peak);
        row("Power squares", &Score::power_squares);
        row("Bypass span mm", &Score::bypass_mm);
        row("Vias", &Score::via_count);
        row("Track mm", &Score::wirelength_mm);
        row("Cost USD", &Score::est_cost_usd);
    }
    if (ImGui::Button("Change inputs")) gallery_.reset();
}

void GuiGhostReview::check_inputs() {
    // Bind the two engineer-supplied models to these exact bytes. A proposed
    // edit cannot supply a deck, heat load, rule, attestation or verdict.
    auto live = snapshot();
    const auto after = AiRemediationLoop::stage_ghost(live, *edit_);
    GhostModels a{live.sha256(), inputs_.decks[0], heat(inputs_.loads[0])};
    GhostModels b{after.sha256(), inputs_.decks[1], heat(inputs_.loads[1])};
    auto p = limits();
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
    if (busy_ || !preview_ || !preview_->can_accept() || !ready()) return false;
    Busy guard(busy_);
    if (!current()) {
        message_ = "The design changed. Request a new preview.";
        return false;
    }
    if (!intent_id_.empty()) {
        try {
            if (!intent_fix_) return false;
            auto fresh = verify_intent();
            if (fresh.contract_sha256 != intent_fix_->contract_sha256 ||
                fresh.before.verification_sha256 != intent_fix_->before.verification_sha256 ||
                fresh.after.verification_sha256 != intent_fix_->after.verification_sha256)
                throw std::invalid_argument("The intent evidence changed. Check the copies again.");
        } catch (const std::exception& e) {
            message_ = e.what();
            return false;
        }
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
            // Keep the preset, compiled solid and camera with the original script,
            // while preserving any live 2D/3D MCAD dock session on the host studio.
            studio_.swap_code_mode(*copy);
            original_studio_ = std::move(copy);
        } else {
            board_.apply_placement(read_kicad_pcb(live.pcb), board_revision_);
        }
        if (intent_fix_) {
            try {
                auto inputs = ai_design::local_inputs(board_.path().parent_path());
                inputs.board = live.pcb;
                inputs.schematic = live.schematic;
                if (inputs.digest() != intent_fix_->after_revision || snapshot() != live)
                    throw std::invalid_argument("The project changed during the check.");
                ai_design::append_intent_eco(board_.path().parent_path(), *intent_fix_, *preview_);
            } catch (...) {
                if (edit_->domain == GhostDomain::Schematic) sheet_.undo();
                else board_.undo();
                throw;
            }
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
    replay_.reset();
    gallery_.reset();
    optimizer_.reset();
    browsing_ = false;
    message_.clear();
    return true;
}

bool GuiGhostReview::undo() {
    if (busy_ || !preview_ || preview_->state() != State::Accepted || !current()) return false;
    auto live = snapshot();
    if (!preview_->undo(live, "Local editor")) return false;
    if (edit_->domain == GhostDomain::Schematic) sheet_.undo();
    else if (edit_->domain == GhostDomain::Enclosure) {
        if (original_studio_) {
            studio_.swap_code_mode(*original_studio_);
            original_studio_.reset();
        }
    }
    else board_.undo();
    edit_.reset();
    replay_.reset();
    gallery_.reset();
    optimizer_.reset();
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
    if (d.before.contains("dielectric_um")) {
        out << std::setprecision(7);
        for (const auto& [name, value] : d.before)
            if (name.starts_with("foil_um/"))
                line((name.substr(8) + " foil (um)").c_str(), value, d.after.at(name));
        line("First dielectric (um)", d.before.at("dielectric_um"), d.after.at("dielectric_um"));
        line("Permittivity", d.before.at("dielectric_er"), d.after.at("dielectric_er"));
        out << std::setprecision(std::numeric_limits<double>::max_digits10);
    }
    line("DRC", d.drc_before, d.drc_after);
    line("HPWL (um)", d.before.at("hpwl_um"), d.after.at("hpwl_um"));
    line("ERC", d.erc_before, d.erc_after);
    line("SPICE margin (V)", d.before.at("spice_margin_v"), d.after.at("spice_margin_v"));
    line("Peak temperature (C)", d.before.at("peak_c"), d.after.at("peak_c"));
    return out.str();
}
} // namespace

void GuiGhostReview::clear_teardrops() {
    drops_.reset();
    added_.clear();
    removed_.clear();
    drop_error_.clear();
}

void GuiGhostReview::preview_teardrops(std::string_view settings) {
    clear_teardrops();
    if (board_.path().empty() || board_.preview() || (preview_ && preview_->state() == State::Pending))
        throw std::logic_error("Open a board and finish the current preview first.");
    const auto snapshot = board_.snapshot();
    const auto& design = *snapshot.design;
    auto rules = design.project ? parse_kicad_project_rules(*design.project) : KiCadDesignRules{};
    if (design.rules) rules.custom_rules = parse_kicad_dru_rules(*design.rules);
    auto options = parse_teardrop_options(settings);
    options.project_json = design.project.value_or("");
    auto result = std::make_unique<TeardropParityPreview>(
        checked_teardrop_preview(design.board, options, rules, design.rules.value_or("")));
    // Compare native objects by UUID and bytes. This also shows both sides of an update.
    auto shapes = [](const std::string& bytes) {
        const auto pcb = read_kicad_pcb(bytes, UnknownBoardToken::Preserve);
        std::map<std::string, std::pair<std::string_view, std::vector<Vec2>>> objects;
        auto add = [&](const auto& obj, std::vector<Vec2> points) {
            if (obj.uuid.empty()) return;
            objects[obj.uuid] = {std::string_view(bytes).substr(obj.byte_start, obj.byte_end - obj.byte_start),
                                 std::move(points)};
        };
        for (const auto& zone : pcb.zones) {
            auto ring = zone.outline_um;
            if (!ring.empty()) ring.push_back(ring.front());
            add(zone, std::move(ring));
        }
        for (const auto& seg : pcb.segments) add(seg, {seg.start_um, seg.end_um});
        for (const auto& arc : pcb.arcs) {
            std::vector<Vec2> line{arc.start_um};
            for (const auto& chord : arc.chords()) line.push_back(chord.end_um);
            add(arc, std::move(line));
        }
        return objects;
    };
    const auto before = shapes(result->before), after = shapes(result->after);
    const auto difference = [](const auto& from, const auto& to, auto& lines) {
        for (const auto& [id, data] : from)
            if (!to.contains(id) || to.at(id).first != data.first) lines.push_back(data.second);
    };
    difference(before, after, removed_);
    difference(after, before, added_);
    drop_revision_ = snapshot.revision;
    drops_ = std::move(result);
}

void GuiGhostReview::apply_teardrops() {
    if (!drops_ || drops_->before == drops_->after || (preview_ && preview_->state() == State::Pending))
        throw std::logic_error("Check the teardrop preview first.");
    board_.apply_placement(read_kicad_pcb(drops_->after, UnknownBoardToken::Preserve), drop_revision_);
    clear_teardrops();
}

void GuiGhostReview::teardrop_dialog() {
    if (ImGui::Button("Teardrop Properties")) drop_open_ = true;
    if (!drop_open_) return;
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 30, 0}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Teardrop Properties", &drop_open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        static const char* styles[] = {"Zone", "Arc", "Track"};
        static const char* actions[] = {"Add", "Update", "Remove"};
        bool changed = ImGui::Combo("Operation", &drop_action_, actions, 3);
        changed |= ImGui::Combo("Style", &drop_style_, styles, 3);
        ImGui::TextUnformatted("Settings (key=value,key=value)");
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::InputTextWithHint("##Settings", "adjust_to_fit=yes,net_allowlist=VIN", &drop_settings_);
        if (changed || (!drops_ && drop_error_.empty()) || (drops_ && drop_revision_ != board_.revision())) {
            try {
                const auto extra = drop_settings_.empty() ? "" : drop_settings_ + ",";
                preview_teardrops(extra + "operation=" + actions[drop_action_] + ",style=" + styles[drop_style_]);
            } catch (const std::exception& e) {
                drop_error_ = e.what();
            }
        }
        if (!drop_error_.empty()) ImGui::TextWrapped("%s", drop_error_.c_str());
        ImGui::Text("Add %zu   Remove %zu", drops_ ? drops_->added : 0, drops_ ? drops_->removed : 0);
        ImGui::BeginDisabled(!drops_ || drops_->before == drops_->after);
        if (ImGui::Button("Apply")) {
            try {
                apply_teardrops();
                drop_open_ = false;
            } catch (const std::exception& e) {
                drop_error_ = e.what();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) drop_open_ = false;
    }
    ImGui::End();
    if (!drop_open_) clear_teardrops();
}

namespace {
void pins(const replay::NativeTimeline& timeline, int cursor, const auto& pixel, ImU32 color) {
    auto* list = ImGui::GetWindowDrawList();
    for (int i = 1; i <= cursor; ++i) {
        const auto& c = *timeline.scrub(i)->callout;
        const auto p = pixel(c.anchor_um);
        const auto& b = c.bounds_um;
        if (i == cursor)
            list->AddRect(pixel({b.x0, b.y0}), pixel({b.x1, b.y1}), color, 0, 0, 2);
        const auto text = c.label();
        const auto size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 label{p.x + 10, p.y - size.y - 10};
        list->AddLine(p, label, color, 2);
        list->AddCircleFilled(p, 3, color);
        list->AddRectFilled({label.x - 3, label.y - 2}, {label.x + size.x + 3, label.y + size.y + 2},
                            IM_COL32(22, 30, 42, 255), 3);
        list->AddText(label, IM_COL32_WHITE, text.c_str());
    }
}
} // namespace

void GuiGhostReview::scrub(int step) {
    const auto frame = replay_.value().scrub(step);
    cursor_ = step;
    records_.clear();
    if (frame->callout)
        for (const auto& record : frame->callout->records) records_.push_back(record.replacement);
    dirty_ = false;
}

bool GuiGhostReview::ready() const {
    return !replay_ || (!dirty_ && replay_->ready() && static_cast<std::size_t>(cursor_) == replay_->size() &&
                        replay_->scrub(cursor_)->pcb == edit_->replacement);
}

bool GuiGhostReview::revise(const std::vector<std::string>& records) {
    if (busy_ || !replay_ || !current() || preview_->state() != State::Pending) return false;
    if (!replay_->revise(cursor_, records)) return false;
    return check_replay();
}

void GuiGhostReview::rebase_replay() {
    try {
        auto source = snapshot();
        source.pcb = replay_->scrub(0)->pcb;
        if (source.sha256() != edit_->base_sha256)
            throw std::invalid_argument("The sheet or enclosure changed.");
        if (!replay_->rebase(board_.snapshot())) {
            const auto& issue = replay_->conflicts().front();
            message_ = "Step #" + std::to_string(issue.step_index) + ": " + issue.reason;
            return;
        }
        check_replay();
    } catch (const std::exception& e) { message_ = e.what(); }
}

bool GuiGhostReview::check_replay() {
    const auto live = snapshot();
    GhostEdit proposal{edit_->domain, live.sha256(), replay_->scrub(replay_->size())->pcb};
    auto turn = pareto::optimization_turn(live, *optimizer_);
    turn.prompt_sha256 = input_sha256(turn.prompt_sha256 + replay_->scrub(replay_->size())->timeline_sha256);
    auto timeline = *replay_;
    check(proposal, project_, std::move(turn));
    replay_ = std::move(timeline);
    scrub(static_cast<int>(replay_->size()));
    return preview_->can_accept();
}

void GuiGhostReview::draw_replay(GuiThemeId theme) {
    ImGui::SeparatorText("Build replay");
    int step = cursor_;
    const auto last = static_cast<int>(replay_->size());
    if (ImGui::SliderInt("Step", &step, 0, last)) scrub(step);
    if (ImGui::Button("Previous") && cursor_) scrub(cursor_ - 1);
    ImGui::SameLine();
    if (ImGui::Button("Next") && cursor_ < last) scrub(cursor_ + 1);
    const auto frame = replay_->scrub(cursor_);
    ImGui::SameLine();
    ImGui::Text("%d / %d   SHA-256 %.12s", cursor_, last, frame->board_sha256.c_str());
    const auto origin = ImGui::GetCursorScreenPos();
    ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetFontSize() * 12};
    ImGui::InvisibleButton("##Replay", size);
    const auto& b = frame->bounds_um;
    const auto scale = .8 * std::min(size.x / std::max(1., b.x1 - b.x0), size.y / std::max(1., b.y1 - b.y0));
    const auto pixel = [&](Vec2 p) {
        return ImVec2{origin.x + size.x / 2 + static_cast<float>((p.x - (b.x0 + b.x1) / 2) * scale),
                      origin.y + size.y / 2 + static_cast<float>((p.y - (b.y0 + b.y1) / 2) * scale)};
    };
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
    const auto pal = ghost_palette(theme == GuiThemeId::Dark);
    for (const auto& s : frame->copper) {
        const auto radius = std::max(1.f, static_cast<float>(s.r * scale));
        if (s.kind == Shape::Kind::Polygon) {
            std::vector<ImVec2> points;
            for (auto p : s.pts) points.push_back(pixel(p));
            list->AddConcavePolyFilled(points.data(), static_cast<int>(points.size()), ink(pal.after));
        } else if (s.kind == Shape::Kind::Circle)
            list->AddCircleFilled(pixel(s.a), radius, ink(pal.after));
        else
            list->AddLine(pixel(s.a), pixel(s.b), ink(pal.after), 2 * radius);
    }
    pins(*replay_, cursor_, pixel, ink(pal.before));
    list->PopClipRect();
    for (const auto& issue : replay_->conflicts())
        ImGui::TextWrapped("Step #%zu: %s", issue.step_index, issue.reason.c_str());
    if (!frame->callout) return;
    const auto& c = *frame->callout;
    ImGui::TextWrapped("%s  %s  (%.6f, %.6f) mm   %s. %s", c.label().c_str(), c.layer.c_str(),
                       c.anchor_um.x / 1000, c.anchor_um.y / 1000, c.rationale.c_str(), c.delta.c_str());
    if (ImGui::CollapsingHeader("Revise this decision")) {
        ImGui::TextWrapped("Edit the KiCad records. For a part, change only its position or angle.");
        for (std::size_t i = 0; i < records_.size(); ++i) {
            const auto id = "##Record" + std::to_string(cursor_) + "/" + std::to_string(i);
            if (ImGui::InputTextMultiline(id.c_str(), &records_[i], {-1, ImGui::GetFontSize() * 5})) dirty_ = true;
        }
        if (ImGui::Button("Check revision")) revise(records_);
    }
}

void GuiGhostReview::overlay(const GuiPcb& pcb, Vec2 origin, GuiThemeId theme) const {
    if (drops_ && drop_revision_ == board_.revision() && pcb.revision() == board_.revision() &&
        !board_.preview() && (!preview_ || preview_->state() != State::Pending)) {
        auto* draw = ImGui::GetWindowDrawList();
        const auto palette = ghost_palette(theme == GuiThemeId::Dark);
        const auto outline = [&](const auto& rings, auto color) {
            for (const auto& ring : rings) {
                for (auto point : ring) {
                    const auto pixel = origin + pcb.camera().screen(point);
                    draw->PathLineTo({static_cast<float>(pixel.x), static_cast<float>(pixel.y)});
                }
                draw->PathStroke(ink(color), 0, 2.f);
            }
        };
        outline(removed_, palette.before);
        outline(added_, palette.after);
    }
    if (!preview_ || preview_->state() != State::Pending || (!browsing_ && !preview_->delta().complete) ||
        pcb.revision() != board_revision_ || !current()) return;
    if (replay_) {
        pins(*replay_, cursor_, [&](Vec2 p) {
            const auto q = origin + pcb.camera().screen(p);
            return ImVec2(static_cast<float>(q.x), static_cast<float>(q.y));
        }, ink(ghost_palette(theme == GuiThemeId::Dark).before));
        if (!ready()) return;
    }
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
    if (board_.path().empty()) sweep_.reset();
    if (!embedded) {
        draw_explanation();
        draw_net();
    }
    if (browsing_ || (!edit_ && message_.empty())) return;
    const auto size = ImGui::GetMainViewport()->WorkSize;
    if (!embedded) ImGui::SetNextWindowSize({std::min(660.f, size.x * .94f), std::min(620.f, size.y * .9f)}, ImGuiCond_Appearing);
    if (embedded || ImGui::Begin("Review AI edit")) {
        const bool valid = current();
        if (edit_ && optimizer_ && !preview_) ImGui::SeparatorText("Optimize My Board");
        else if (edit_) {
            constexpr const char* names[]{"Placement", "Copper", "Schematic", "Enclosure"};
            const auto index = static_cast<unsigned>(edit_->domain);
            if (index < std::size(names)) ImGui::SeparatorText(names[index]);
        }
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
        if (edit_ && !valid) ImGui::TextWrapped("The design changed. Request a new preview.");
        if (!valid && edit_ && replay_ && preview_ && preview_->state() == State::Pending &&
            ImGui::Button("Check with current board")) rebase_replay();
        if (valid && !preview_ && gallery_) draw_gallery();
        else if (valid && !preview_) {
            if (optimizer_) {
                auto& o = *optimizer_;
                int goal = static_cast<int>(o.limits.goal);
                constexpr const char* goals[]{"Optimize Power & EMC", "Close Remaining Opens", "Reduce Thermal Hotspots"};
                if (ImGui::Combo("Goal", &goal, goals, 3)) o.limits.goal = static_cast<pareto::Goal>(goal);
                ImGui::InputText("Supply net", &o.supply);
                ImGui::InputText("Return net", &o.ground);
                ImGui::InputDouble("USD per via", &o.via_usd);
                ImGui::InputDouble("USD per square mm", &o.copper_usd_per_mm2);
                ImGui::InputScalar("Step limit", ImGuiDataType_U32, &o.limits.max_steps);
                ImGui::InputScalar("Expansion limit", ImGuiDataType_U32, &o.limits.max_expansions);
                ImGui::InputTextMultiline("Local weights (optional)", &o.weights);
                ImGui::InputText("Approved SHA-256", &o.approved_sha256);
                ImGui::TextWrapped("Use one fixed SPICE deck and heat load for all copies. Include .probe.");
            } else {
                ImGui::Text("Candidate SHA-256   %.12s", input_sha256(edit_->replacement).c_str());
                ImGui::TextWrapped("Enter the project limits and the two SPICE and heat models. Include .probe in each deck.");
            }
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
            for (int i = 0; i < (optimizer_ ? 1 : 2); ++i) {
                ImGui::PushID(i);
                ImGui::SeparatorText(optimizer_ ? "Fixed inputs" : i ? "After" : "Before");
                ImGui::InputTextMultiline("SPICE", &inputs_.decks[i], {-120, ImGui::GetFontSize()*5});
                ImGui::InputText("Heat (ref W)", &inputs_.loads[i]);
                ImGui::PopID();
            }
            if (!optimizer_) ImGui::Checkbox("Use fixed loads for canvas commands on this revision", &fixed_loads_);
            if (ImGui::Button(optimizer_ ? "Compare copies" : "Check on CPU")) {
                try { if (optimizer_) compare(); else check_inputs(); }
                catch (const std::exception& e) { message_ = e.what(); }
            }
        }
        if (valid && preview_ && preview_->state() == State::Pending) {
            const bool stack_only = project_.net_preview && preview_->geometry().before.empty() &&
                                    preview_->geometry().after.empty();
            if (replay_) draw_replay(theme);
            if (preview_->delta().complete && ready()) {
                if (!replay_ && !stack_only) canvas(theme);
                ImGui::TextWrapped("%s", readings(preview_->delta()).c_str());
            }
            const bool hidden = !stack_only && (!show_before_ || preview_->geometry().before.empty()) &&
                                (!show_after_ || preview_->geometry().after.empty());
            ImGui::BeginDisabled(!preview_->can_accept() || hidden || (!intent_id_.empty() && !intent_fix_) || !ready());
            if (ImGui::Button(project_.net_preview ? "Apply" : "Accept")) accept();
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
