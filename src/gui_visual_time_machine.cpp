// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_visual_time_machine.hpp"

#include "file_set.hpp"
#include "gui_runner.hpp"
#include "project_files.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr {
namespace fs = std::filesystem;
using namespace history;
namespace {
constexpr ImU32 blue = IM_COL32(74, 154, 255, 255);
constexpr ImU32 green = IM_COL32(45, 221, 131, 255);
constexpr ImU32 red = IM_COL32(255, 88, 96, 255);
constexpr ImU32 amber = IM_COL32(255, 191, 78, 255);
constexpr ImU32 ink = IM_COL32(177, 196, 210, 255);
constexpr ImU32 background = IM_COL32(19, 29, 42, 255);
constexpr const char* domains[] = {"All", "Schematic", "PCB", "Setup"};
constexpr const char* actors[] = {"Everyone", "You", "Local AI"};

std::string label(const Version& version, std::size_t dot) {
    constexpr const char* events[] = {"Git", "Edit", "Undo", "Redo", "Restore"};
    return "#" + std::to_string(dot) + " " + events[static_cast<int>(version.event)] + " " +
           version.commit.substr(0, 10);
}
} // namespace

void GuiVisualTimeMachine::observe(const GuiDocument& board, const GuiSchematicEditor& sheet, bool ai) {
    if (history_ && history_->board() != board.path()) {
        history_.reset();
        lanes_.reset();
        review_.reset();
        comments_.clear();
        message_.clear();
        filter_ = {};
        pair_ = {};
        refs_ = {};
        split_ = false;
        file_.clear();
        trace_.clear();
        note_.clear();
    }
    if (board.path().extension() != ".kicad_pcb") return;
    const auto path = fs::path(board.path()).replace_extension(".kicad_sch");
    const auto current = sheet.path() == path ? path : fs::path{};
    const auto revision = current.empty() ? 0 : sheet.document().revision();
    if (history_ && board.revision() == board_revision_ && current == sheet_path_ &&
        revision == sheet_revision_)
        return;
    std::optional<std::string> bytes;
    if (!project_files::local(path)) throw std::invalid_argument("Select a local schematic without links.");
    if (current.empty())
        bytes = detail::FileUpdate(path).original;
    else
        bytes = sheet.document().files().at(gui_path_text(path.filename()));
    auto project = Project::capture(board.snapshot(), std::move(bytes));
    if (!history_) {
        history_.emplace(board.path(), std::move(project));
        file_ = gui_path_text(fs::path(board.path()).replace_extension(".review.html"));
    } else {
        auto event = Event::Edit;
        if (board.revision() != board_revision_) {
            history_->observe(board.last_build());
            if (board.last_action() == GuiDocument::Action::Undo) event = Event::Undo;
            if (board.last_action() == GuiDocument::Action::Redo) event = Event::Redo;
        } else {
            const auto action = sheet.last_action();
            if (action == GuiSchematicEditor::Action::Undo) event = Event::Undo;
            if (action == GuiSchematicEditor::Action::Redo) event = Event::Redo;
            if (action == GuiSchematicEditor::Action::Coach) ai = true;
        }
        Attribution by;
        if (ai) by.actor = Actor::LocalAI;
        history_->observe(std::move(project), event, by);
    }
    board_revision_ = board.revision();
    sheet_revision_ = revision;
    sheet_path_ = current;
    lanes_.reset();
    review_.reset();
}

void GuiVisualTimeMachine::select(std::size_t dot) {
    history_->scrub(dot);
    split_ = false;
    review_.reset();
    const auto changed = history_->changes().domains;
    if (filter_.domain != Domain::All)
        schematic_ = filter_.domain == Domain::Schematic;
    else if (changed.size() == 1)
        schematic_ = changed.contains(Domain::Schematic);
}

void GuiVisualTimeMachine::filters() {
    if (!lanes_) lanes_ = history_->lanes(filter_);
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        auto name = std::string(domains[i]);
        if (i) name += " " + std::to_string(lanes_->dots[i - 1].size());
        if (ImGui::RadioButton(name.c_str(), int(filter_.domain) == i)) {
            filter_.domain = Domain(i);
            lanes_ = history_->lanes(filter_);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::RadioButton(actors[i], int(filter_.actor) == i)) {
            filter_.actor = Actor(i);
            lanes_ = history_->lanes(filter_);
        }
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Undo & redo", &filter_.include_undo_redo)) lanes_ = history_->lanes(filter_);
}

void GuiVisualTimeMachine::timeline() {
    auto& h = *history_;
    const bool tracks = ImGui::BeginTabBar("History");
    if (!tracks) return;
    if (ImGui::BeginTabItem("Timeline")) {
        for (int i = 0; i < 3; ++i) {
            constexpr const char* names[] = {"SCHEMATIC", "PCB", "SETUP"};
            const auto& dots = lanes_->dots[i];
            const auto pos = ImGui::GetCursorScreenPos();
            const float height = ImGui::GetFrameHeight(), y = pos.y + height / 2;
            const float left = pos.x + ImGui::CalcTextSize("SCHEMATIC   ").x;
            const float right = std::max(left + 1, pos.x + ImGui::GetContentRegionAvail().x - 8);
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddText(pos, ink, names[i]);
            draw->AddLine({left, y}, {right, y}, ink);
            const auto x = [&](std::size_t dot) {
                return left + (right - left) * float(dot) / float(std::max<std::size_t>(h.head(), 1));
            };
            ImGui::InvisibleButton(names[i], {std::max(1.f, ImGui::GetContentRegionAvail().x), height});
            if (filter_.domain != Domain::All && int(filter_.domain) != i + 1) continue;
            for (auto dot : dots) {
                const bool ai = h.version(dot).by.actor == Actor::LocalAI;
                draw->AddCircleFilled({x(dot), y}, 4, ai ? amber : blue);
                if (dot == h.selected()) draw->AddCircle({x(dot), y}, 7, ink);
            }
            if (!dots.empty() && (ImGui::IsItemHovered() || ImGui::IsItemActive())) {
                const auto distance = [&](auto dot) { return std::abs(x(dot) - ImGui::GetIO().MousePos.x); };
                const auto dot = *std::min_element(dots.begin(), dots.end(),
                                                   [&](auto a, auto b) { return distance(a) < distance(b); });
                ImGui::SetTooltip("%s", h.step(dot, Domain(i + 1)).summary.c_str());
                if (ImGui::IsItemActive() && (h.selected() != dot || split_ || schematic_ != (i == 0))) {
                    select(dot);
                    schematic_ = i == 0;
                }
            }
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Versions")) {
        if (ImGui::BeginChild("Revisions", {0, 0}, ImGuiChildFlags_Borders)) {
            for (auto card = lanes_->cards.rbegin(); card != lanes_->cards.rend(); ++card) {
                for (auto it = card->dots.rbegin(); it != card->dots.rend(); ++it) {
                    const auto& v = h.version(*it);
                    const auto name = label(v, *it) + "  " + actors[int(v.by.actor)];
                    if (ImGui::Selectable(name.c_str(), h.selected() == *it)) select(*it);
                    ImGui::TextWrapped("%s", h.step(*it, filter_.domain).summary.c_str());
                }
            }
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
        ImGui::EndTabBar();
        return;
    }
    ImGui::EndTabBar();
    if (ImGui::BeginChild("Cards", {0, 0}, ImGuiChildFlags_Borders)) {
        std::size_t edits = 0;
        std::uint64_t elapsed = 0;
        for (const auto& card : lanes_->cards) {
            edits += card.by.edits;
            elapsed += card.by.elapsed_ms;
        }
        ImGui::Text("%zu turns / %zu edits / %llu ms", lanes_->cards.size(), edits,
                    static_cast<unsigned long long>(elapsed));
        for (auto it = lanes_->cards.rbegin(); it != lanes_->cards.rend(); ++it) {
            const auto& c = *it;
            const auto dot = c.dots.back();
            ImGui::PushID(int(dot));
            ImGui::Separator();
            ImGui::TextColored(c.by.actor == Actor::LocalAI ? ImVec4(1, .76f, .32f, 1)
                                                            : ImVec4(.38f, .7f, 1, 1),
                               "%s  %s", actors[int(c.by.actor)], label(h.version(dot), dot).c_str());
            ImGui::TextWrapped("%s", c.summary.c_str());
            if (ImGui::Button("View")) select(dot);
            ImGui::SameLine();
            ImGui::Text("%zu edits / %llu ms", c.by.edits, static_cast<unsigned long long>(c.by.elapsed_ms));
            if (c.dots.size() > 1 && ImGui::TreeNode("Steps", "%s (%zu)", c.by.turn.c_str(), c.dots.size())) {
                for (auto step : c.dots) {
                    auto text = label(h.version(step), step) + " " + h.step(step, filter_.domain).summary;
                    if (ImGui::Selectable(text.c_str(), step == h.selected())) select(step);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void GuiVisualTimeMachine::controls() {
    auto& h = *history_;
    if (ImGui::Checkbox("Before / After", &split_)) {
        if (split_) {
            indices_ = {h.selected() ? h.selected() - 1 : 0, h.selected()};
            pair_ = {h.version(*indices_[0]), h.view()};
            refs_ = {};
        }
        review_.reset();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Schematic view", &schematic_)) review_.reset();
    ImGui::SameLine();
    ImGui::Checkbox("Changes", &changes_);
    if (split_) {
        for (int side = 0; side < 2; ++side) {
            ImGui::PushID(side);
            auto& ref = refs_[side];
            const auto& pane = pair_[side];
            const auto index = indices_[side];
            const auto title = index ? label(pane, *index) : pane.commit.substr(0, 10);
            ImGui::TextUnformatted(side ? "After " : "Before");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(155);
            if (ImGui::BeginCombo("##Checkpoint", title.c_str())) {
                for (auto dot : h.versions()) {
                    const auto& v = h.version(dot);
                    if (ImGui::Selectable(label(v, dot).c_str(), dot == index)) {
                        indices_[side] = dot;
                        pair_[side] = v;
                        ref.clear();
                        review_.reset();
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(145);
            ImGui::InputTextWithHint("##Ref", "Branch or commit", &ref);
            ImGui::SameLine();
            if (ImGui::Button("Read Git"))
                attempt([&] {
                    pair_[side] = h.resolve(ref);
                    indices_[side].reset();
                    review_.reset();
                });
            ImGui::PopID();
        }
    }
}

void GuiVisualTimeMachine::prepare() {
    auto& h = *history_;
    Version empty{std::make_shared<Revision>(Project{}), {}, Event::Edit, {}};
    auto before = split_ ? pair_[0] : h.selected() ? h.version(h.selected() - 1) : empty;
    auto after = split_ ? pair_[1] : h.view();
    Review review(before, after, schematic_ ? Domain::Schematic : Domain::Pcb);
    const auto notes = comments_.find({before.snapshot, after.snapshot});
    if (notes != comments_.end()) review.comments = notes->second;
    for (int i = split_ ? 0 : 1; i < 2; ++i) {
        auto& scene = scenes_[i];
        scene = {};
        const auto& p = review.panes[i].snapshot->bytes;
        if (schematic_ && p.schematic)
            scene.sheet =
                schematic::resolve_sheet(parse_kicad_sexpr(*p.schematic), gui_path_text(h.board().stem()));
        if (!schematic_ && p.board)
            scene.pcb.load(GuiDocument::inspect({*p.board, p.project, p.rules, {}}), true);
    }
    camera_.fit(extent(review));
    review_.emplace(std::move(review));
}

void GuiVisualTimeMachine::paint(int side, float x, float y) {
    const auto& scene = scenes_[side];
    const auto view = camera_.viewport();
    auto* draw = ImGui::GetWindowDrawList();
    const auto pixel = [&](Point p) {
        const auto q = view.world_to_screen(p);
        return ImVec2{x + float(q.x), y + float(q.y)};
    };
    const auto scale = float(view.world_to_screen({1000000, 0}).x - view.world_to_screen({}).x);
    if (schematic_) {
        const auto project = [&](schematic::Point p) {
            return pixel({std::llround(p.x * 1e6), std::llround(p.y * 1e6)});
        };
        for (const auto& s : scene.sheet.strokes) {
            if (s.points.empty()) continue;
            if (s.radius > 0) {
                const auto center = project(s.points.front());
                if (s.start == s.end)
                    draw->AddCircle(center, float(s.radius) * scale, ink);
                else {
                    draw->PathArcTo(center, float(s.radius) * scale, float(s.start), float(s.end), 48);
                    draw->PathStroke(ink, 0, 1);
                }
            } else
                for (std::size_t i = 1; i < s.points.size(); ++i)
                    draw->AddLine(project(s.points[i - 1]), project(s.points[i]), ink,
                                  std::max(1.f, float(s.width) * scale));
        }
        for (const auto& text : scene.sheet.texts)
            draw->AddText(project(text.at), ink, text.value.c_str());
    } else {
        const auto project = [&](Vec2 p) {
            return pixel({std::llround(p.x * 1000), std::llround(p.y * 1000)});
        };
        for (auto id : scene.pcb.draw_order()) {
            const auto& obj = scene.pcb.object(id);
            const auto& s = obj.shape;
            if (s.kind == Shape::Kind::Polygon) {
                const auto ring = [&](const auto& pts) {
                    for (std::size_t i = 0; i < pts.size(); ++i)
                        draw->AddLine(project(pts[i]), project(pts[(i + 1) % pts.size()]), ink);
                };
                ring(s.pts);
                for (const auto& hole : s.holes)
                    ring(hole.pts);
            } else {
                const float radius = std::max(.75f, float(s.r * .001) * scale);
                draw->AddCircleFilled(project(s.a), radius, ink);
                if (s.kind == Shape::Kind::Capsule) {
                    draw->AddLine(project(s.a), project(s.b), ink, radius * 2);
                    draw->AddCircleFilled(project(s.b), radius, ink);
                }
            }
        }
    }
    for (const auto& [key, obj] : review_->panes[side].snapshot->objects)
        if (obj.domain == review_->domain && obj.part() && obj.anchor)
            draw->AddText(pixel(*obj.anchor), IM_COL32_WHITE, obj.name.c_str());
    if (!changes_) return;
    const auto& diff = review_->diff;
    for (const auto& o : diff.overlays) {
        if (!o.bounds) continue;
        const auto color = o.change == Change::Moved     ? blue
                           : o.change == Change::Added   ? green
                           : o.change == Change::Removed ? red
                                                         : amber;
        const auto& source = review_->panes[o.change == Change::Removed ? 0 : 1];
        const auto& object = source.snapshot->objects.at(o.key);
        if (object.kind == "segment" || object.kind == "wire" || object.kind == "bus") {
            const float width = std::max(2.f, scale * float(object.width_nm * 1e-6));
            for (std::size_t i = 1; i < object.path.size(); ++i)
                draw->AddLine(pixel(object.path[i - 1]), pixel(object.path[i]), color, width);
        }
        const auto a = pixel(o.bounds->min), b = pixel(o.bounds->max);
        draw->AddRect({a.x - 3, a.y - 3}, {b.x + 3, b.y + 3}, color, 3, 0, 2);
        if (o.change == Change::Moved) {
            const auto from = pixel(*o.from), to = pixel(*o.to);
            draw->AddLine(from, to, blue, 2);
            draw->AddCircleFilled(to, 4, blue);
            const auto delta =
                std::to_string(o.to->x - o.from->x) + ", " + std::to_string(o.to->y - o.from->y) + " nm";
            draw->AddText({from.x, from.y + 4}, blue, delta.c_str());
        }
    }
    if (diff.cursor) {
        const auto p = pixel(*diff.cursor);
        draw->AddTriangleFilled(p, {p.x + 11, p.y + 4}, {p.x + 4, p.y + 11}, IM_COL32_WHITE);
        draw->AddText({p.x + 12, p.y + 5}, amber, diff.cursor_label.c_str());
    }
}

void GuiVisualTimeMachine::canvas() {
    const auto& r = *review_;
    ImGui::TextWrapped("%s", r.diff.summary.c_str());
    if (ImGui::Button("Fit all")) camera_.fit(extent(r));
    ImGui::SameLine();
    auto changed = r.diff.zoom_to_change(0);
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button("Zoom") && changed) camera_.fit(*changed);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("Drag to pan / Wheel to zoom");
    if (split_) {
        ImGui::SetNextItemWidth(-126);
        ImGui::InputTextWithHint("##Note", "Local review comment", &note_);
        ImGui::SameLine();
        if (ImGui::Button("Add comment") && !note_.empty()) {
            review_->comments.push_back({schematic_ ? "Schematic" : "PCB", note_});
            comments_[{r.panes[0].snapshot, r.panes[1].snapshot}] = r.comments;
            note_.clear();
        }
        ImGui::SetNextItemWidth(-126);
        ImGui::InputText("##Output", &file_);
        ImGui::SameLine();
        if (ImGui::Button("Export HTML"))
            attempt([&] {
                export_review(r, gui_path(file_));
                message_ = "Saved " + file_;
            });
        for (const auto& comment : r.comments)
            ImGui::TextWrapped("%s / %s", comment.key.c_str(), comment.text.c_str());
    }
    const auto counts = r.part_counts();
    const auto area = ImGui::GetContentRegionAvail();
    const float width = std::max(1.f, split_ ? (area.x - 8) * .5f : area.x);
    const float height = std::max(80.f, area.y - ImGui::GetTextLineHeightWithSpacing() - 2);
    camera_.resize({width, height});
    if (split_) {
        ImGui::Text("Before: %zu parts", counts[0]);
        ImGui::SameLine(width + 8);
    }
    ImGui::Text("%s: %zu parts", split_ ? "After" : schematic_ ? "Schematic" : "PCB", counts[1]);
    const auto start = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##Review", {std::max(area.x, 1.f), height});
    const auto& io = ImGui::GetIO();
    const bool drag = ImGui::IsItemActive() && ImGui::IsMouseDragging(0);
    if (drag || (ImGui::IsItemHovered() && io.MouseWheel)) {
        float x = io.MousePos.x - start.x;
        if (split_ && x > width) x -= width + 8;
        camera_.navigate({x, io.MousePos.y - start.y},
                         drag ? inspect::Pixel{io.MouseDelta.x, io.MouseDelta.y} : inspect::Pixel{},
                         io.MouseWheel);
    }
    auto* draw = ImGui::GetWindowDrawList();
    for (int side = split_ ? 0 : 1; side < 2; ++side) {
        const ImVec2 p{start.x + (side && split_ ? width + 8 : 0), start.y};
        const ImVec2 end{p.x + width, p.y + height};
        draw->AddRectFilled(p, end, background);
        draw->PushClipRect(p, end, true);
        paint(side, p.x, p.y);
        draw->PopClipRect();
    }
}

bool GuiVisualTimeMachine::draw(GuiDocument& board, GuiSchematicEditor& sheet, bool assisted) {
    try {
        observe(board, sheet, assisted);
    } catch (const std::exception& e) {
        message_ = e.what();
        if (!open) return false;
        ImGui::Begin("Design history", &open);
        ImGui::TextWrapped("%s", message_.c_str());
        ImGui::End();
        return false;
    }
    if (!open || !history_) return false;
    bool reload = false;
    ImGui::SetNextWindowSize({1100, 680}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Design history", &open)) {
        auto& h = *history_;
        const auto load = [&](std::string_view trace) {
            h.load_git(trace);
            pair_ = {};
            lanes_.reset();
            select(h.head());
        };
        if (ImGui::Button("Load Git history")) attempt([&] { load({}); });
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200);
        ImGui::InputTextWithHint("##Trace", "git_history_trace.py JSON", &trace_);
        ImGui::SameLine();
        if (ImGui::Button("Load trace"))
            attempt([&] {
                const auto path = gui_path(trace_);
                if (!project_files::local(path)) throw std::invalid_argument("Select a local trace.");
                const auto data = detail::FileUpdate(path).original;
                if (!data || data->empty()) throw std::invalid_argument("Select a trace file.");
                load(*data);
            });
        ImGui::Separator();
        const bool blocked = board.dirty() || board.preview() || sheet.dirty() || sheet.pending();
        const auto publish = [&](Event event) {
            attempt([&] {
                h.publish(event, lock_);
                lanes_.reset();
                select(h.head());
                reload = true;
            });
        };
        ImGui::TextColored(h.earlier_version() ? ImVec4(1, .76f, .32f, 1) : ImVec4(.4f, .9f, .7f, 1),
                           "%s  #%zu", h.earlier_version() ? "EARLIER VERSION" : "NOW", h.selected());
        ImGui::SameLine();
        ImGui::BeginDisabled(blocked || split_);
        if (h.earlier_version()) {
            if (ImGui::Button("Restore this version")) publish(Event::Restore);
        } else {
            ImGui::BeginDisabled(!h.can_undo());
            if (ImGui::Button("Undo restore")) publish(Event::Undo);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!h.can_redo());
            if (ImGui::Button("Redo restore")) publish(Event::Redo);
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Back to now")) select(h.head());
        if (blocked) ImGui::TextDisabled("Save or discard pending edits before Restore.");
        if (!message_.empty()) ImGui::TextWrapped("%s", message_.c_str());
        if (ImGui::BeginChild("History index", {390, 0})) {
            filters();
            timeline();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("Inspection", {0, 0}, 0, ImGuiWindowFlags_NoScrollWithMouse)) {
            controls();
            if (!review_) {
                try {
                    prepare();
                } catch (const std::exception& e) {
                    ImGui::TextWrapped("%s", e.what());
                }
            }
            if (review_) canvas();
        }
        ImGui::EndChild();
    }
    ImGui::End();
    return reload;
}
} // namespace kr
