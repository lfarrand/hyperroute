// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_command_bar.hpp"

#include "gui_schematic_view.hpp"
#include "kr/ai_command_bar_actions.hpp"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace kr {
namespace {
using Kind = GuiCommandBar::Kind;
using Choices = GuiCommandBar::Choices;
using std::to_string;
constexpr ai_command_bar::Weights weights{};

std::string mm(double value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << value;
    auto s = out.str();
    while (s.ends_with('0')) s.pop_back();
    if (s.ends_with('.')) s.pop_back();
    return s;
}

Choices best(Choices choices) {
    // Native file order breaks score ties.
    Choices result;
    for (auto& choice : choices) {
        if (result.size() == 3 && choice.score <= result.back().score) continue;
        const auto pos = std::find_if(result.begin(), result.end(), [&](const auto& other) {
            return choice.score > other.score;
        });
        result.insert(pos, std::move(choice));
        if (result.size() > 3) result.pop_back();
    }
    return result;
}

int proximity(Vec2 point, Vec2 cursor, double units) {
    return static_cast<int>(100 / (1 + norm(point - cursor) / units));
}

GhostEdit copper(const KiCadPcb& board, const GuiCommandBar::Choice& c, const std::string& base) {
    auto bytes = board.raw_text;
    const bool part = c.kind == Kind::MovePart, via = c.kind == Kind::Diameter;
    const auto top = part ? board.footprints.at(c.index).top_level_index :
                     via ? board.vias.at(c.index).top_level_index : board.segments.at(c.index).top_level_index;
    const auto& node = board.root.items.at(top);
    const auto* field = node.find(part ? "at" : via ? "size" : "width");
    if (!field || node.find("locked")) throw std::invalid_argument("Check the lock and dimensions.");
    const auto replace = [&](std::size_t slot, double um) {
        const auto& atom = field->items.at(slot);
        bytes.replace(atom.byte_start, atom.byte_end - atom.byte_start, mm(um / 1000));
    };
    if (part) replace(2, c.value.y);
    replace(1, c.value.x);
    return {part ? GhostDomain::Placement : GhostDomain::Copper, base, std::move(bytes)};
}
} // namespace

GuiCommandBar::Choices GuiCommandBar::pcb_actions(const GuiPcb& view, const BoardSearchHit* hit,
                                                  Vec2 cursor, const Box& region) {
    const auto& b = view.board();
    const auto* selected = hit ? nullptr : view.selected();
    std::optional<std::size_t> part;
    std::string net, marker;
    if (hit) {
        const auto& t = hit->target;
        if (t.has_position) cursor = t.position_um;
        if (t.kind == BoardObjectKind::Net) net = b.nets.at(t.primary_index).name;
        if (t.kind == BoardObjectKind::Part || t.kind == BoardObjectKind::Pin) part = t.primary_index;
        if (t.kind == BoardObjectKind::Pin) net = b.footprints.at(*part).pads.at(t.secondary_index).net_name;
        if (t.kind == BoardObjectKind::AuditResult) marker = "DRC " + to_string(t.finding_number) + " / ";
    } else if (selected) {
        const auto i = selected->index;
        switch (selected->kind) {
        case GuiPcbKind::Part: part = i; break;
        case GuiPcbKind::Pad: part = i; net = b.footprints[i].pads[selected->pad].net_name; break;
        case GuiPcbKind::Zone: net = b.zones[i].net_name; break;
        case GuiPcbKind::Arc: net = b.arcs[i].net_name; break;
        case GuiPcbKind::Segment: net = b.segments[i].net_name; break;
        case GuiPcbKind::Via: net = b.vias[i].net_name; break;
        case GuiPcbKind::Edge: break;
        }
    }
    // Propagate the selected terminals to their nets before the action readout.
    std::map<std::string, int> messages;
    if (!net.empty()) messages[net] = weights.accumulate(0, true, false);
    if (part) {
        const auto& fp = b.footprints.at(*part);
        cursor = fp.position_um;
        for (const auto& pad : fp.pads)
            if (!pad.net_name.empty())
                messages[pad.net_name] = weights.accumulate(messages[pad.net_name], true, false);
    }
    Choices choices;
    const auto add = [&](const auto& item, std::size_t i, Vec2 at, double size, bool via) {
        if (item.locked) return;
        const bool direct = selected && selected->index == i &&
            selected->kind == (via ? GuiPcbKind::Via : GuiPcbKind::Segment);
        const auto found = messages.find(item.net_name);
        const int signal = weights.accumulate(found == messages.end() ? 0 : found->second,
                                              region.contains(at), !marker.empty());
        const int rank = 1000 * direct + 500 * region.contains(at) + 300 * (found != messages.end()) +
            150 * (!net.empty() && net == item.net_name) + proximity(at, cursor, 1000) +
            weights.residual(signal, !via && size < 127);
        const auto label = marker + item.net_name + (via ? "  Via " : "  Track ") + to_string(i+1);
        for (int n = 1; n <= 3; ++n) {
            const double target = via ? size + 50*n : std::max(127., size + 25) + 25*(n-1);
            choices.push_back({via ? Kind::Diameter : Kind::Width, i, {target, 0},
                               label + "  Widen to " + mm(target/1000) + " mm", rank + 80 - 40*n});
        }
    };
    for (std::size_t i = 0; i < b.segments.size(); ++i) {
        const auto& s = b.segments[i];
        add(s, i, (s.start_um + s.end_um)*.5, s.width_um, false);
    }
    for (std::size_t i = 0; i < b.vias.size(); ++i) {
        const auto& v = b.vias[i];
        add(v, i, v.position_um, v.size_um, true);
    }
    for (std::size_t i = 0; i < b.footprints.size(); ++i) {
        const auto& fp = b.footprints[i];
        if (fp.locked) continue;
        const auto at = fp.position_um;
        const bool connected = std::ranges::any_of(fp.pads, [&](const auto& pad) {
            return messages.contains(pad.net_name);
        });
        const int rank = 500 * region.contains(at) + 300 * connected + proximity(at, cursor, 1000) +
                         600 * (part == i && net.empty());
        const auto name = marker + "Move " + fp.reference;
        if (part && i != *part && connected && fp.reference.starts_with('C') && norm(at-cursor) > 1200) {
            const auto target = cursor + (at-cursor)*(1200/norm(at-cursor));
            choices.push_back({Kind::MovePart, i, target, name + " within 1.2 mm of " +
                               b.footprints[*part].reference, rank + 1100});
        }
        int penalty = 0;
        for (Vec2 offset : {Vec2{250, 0}, Vec2{-250, 0}, Vec2{0, 250}}) {
            choices.push_back({Kind::MovePart, i, at + offset,
                               name + "  " + (offset.y ? "down" : offset.x > 0 ? "right" : "left") +
                               " 0.25 mm", rank - penalty});
            penalty += 40;
        }
    }
    return best(std::move(choices));
}

GuiCommandBar::Choices GuiCommandBar::sheet_actions(const GuiSchematicEditor& e, const GuiSchematicCoach& coach,
                                                    Vec2 cursor) {
    Choices choices;
    std::string marker;
    const auto& doc = e.document();
    if (const auto index = doc.selection()) {
        const auto& m = doc.markers().at(*index);
        cursor = {m.x_mm, m.y_mm};
        marker = "ERC " + m.type + " / ";
    }
    // Carry the selection across wire endpoints and symbol pins. Local
    // labels identify the net at the contact without a new netlist export.
    using Contact = std::pair<double, double>;
    const auto contact = [](schematic::Point p) { return Contact{p.x, p.y}; };
    std::map<Contact, std::string> labels;
    std::map<Contact, int> messages;
    for (const auto& pin : e.viewer().current().pins)
        if (e.selection().contains(pin.symbol_id)) {
            auto& value = messages[contact(pin.contact)];
            value = weights.accumulate(value, true, false);
        }
    for (const auto& o : e.objects()) {
        if (o.kind == GuiSchematicEditor::Kind::Label) labels[contact(o.a)] = o.value;
        if (e.selection().contains(o.id)) {
            for (auto point : {o.a, o.b}) {
                auto& value = messages[contact(point)];
                value = weights.accumulate(value, true, false);
            }
        }
    }
    for (std::size_t i = 0; i < coach.advice.findings.size(); ++i) {
        const auto& f = coach.advice.findings[i];
        if (!f.patch || f.patch->revision != doc.revision()) continue;
        const bool selected = std::ranges::any_of(e.objects(), [&](const auto& o) {
            return e.selection().contains(o.id) &&
                   ((!o.reference.empty() && o.reference == f.where.ref) || (!f.where.net.empty() && o.value == f.where.net));
        });
        choices.push_back({Kind::Coach, i, {}, f.code + "  " + f.where.ref + " " + f.where.net,
                           130 + 1000*selected + weights.residual(weights.accumulate(0, selected, true), true)});
    }
    for (std::size_t i = 0; i < e.objects().size(); ++i) {
        const auto& o = e.objects()[i];
        const bool hit = e.selection().contains(o.id);
        const int connected = std::max(messages[contact(o.a)], messages[contact(o.b)]);
        const int rank = 1000*hit + proximity({o.a.x, o.a.y}, cursor, 1) +
            weights.residual(weights.accumulate(connected, hit, !marker.empty()), o.segment());
        if (o.segment()) {
            auto label = labels.find(contact(o.a));
            if (label == labels.end()) label = labels.find(contact(o.b));
            const auto name = label == labels.end() ? marker : marker + label->second + "  ";
            for (int n = 1; n <= 3; ++n) {
                const auto width = std::max(.15, o.width) + .05*n;
                choices.push_back({Kind::Stroke, i, {width, 0}, name + "Set line " + to_string(i+1) +
                                   " to " + mm(width) + " mm", rank + 40 - 30*n});
            }
        } else if (o.kind == GuiSchematicEditor::Kind::Symbol || o.kind == GuiSchematicEditor::Kind::Label) {
            const auto name = o.reference.empty() ? o.value : o.reference;
            int penalty = 0;
            for (Vec2 step : {Vec2{1, 0}, Vec2{-1, 0}, Vec2{0, 1}}) {
                choices.push_back({Kind::MoveSymbol, i, step*e.grid(), marker + "Move " + name + " " +
                                   (step.y ? "down" : step.x > 0 ? "right" : "left") +
                                   " " + mm(e.grid()) + " mm", rank - penalty});
                penalty += 30;
            }
        }
    }
    return best(std::move(choices));
}

namespace {
bool blocked() {
    return ImGui::GetIO().WantTextInput || (ImGui::IsAnyItemActive() && !ImGui::IsItemActive()) ||
           ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
}

ImU32 rgb(unsigned value) {
    return IM_COL32((value >> 16) & 255, (value >> 8) & 255, value & 255, 255);
}
} // namespace

bool GuiCommandBar::shortcut() {
    const auto& io = ImGui::GetIO();
    return (io.KeyCtrl || io.KeySuper) && !io.KeyAlt && !io.KeyShift &&
           ImGui::IsKeyPressed(ImGuiKey_K, false) && !blocked();
}

void GuiCommandBar::close(GuiGhostReview& review) {
    if (open_ && review.browsing()) review.reject();
    right_down_ = false;
    open_ = false;
    shown_.reset();
    choices_.clear();
    error_.clear();
}

bool GuiCommandBar::start(GuiGhostReview& review) {
    if (blocked() || (!review.available() && !review.browsing())) {
        close(review);
        return false;
    }
    const auto& io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(1)) right_down_ = ImGui::IsItemClicked(1);
    const bool right = right_down_ && ImGui::IsItemHovered() && ImGui::IsMouseReleased(1) &&
                       io.MouseDragMaxDistanceSqr[1] < io.MouseDragThreshold*io.MouseDragThreshold &&
                       ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (!right && !shortcut()) return false;
    close(review);
    if (!review.available()) return false;
    open_ = true;
    radial_ = right;
    index_ = 0;
    anchor_ = right ? io.MousePos : ImGui::GetItemRectMin();
    base_.clear();
    try { base_ = review.snapshot().sha256(); }
    catch (const std::exception& e) { error_ = e.what(); }
    return true;
}

bool GuiCommandBar::pcb(GuiGhostReview& review, GuiPcb& view, std::optional<BoardSearchHit>& hit,
                        ImVec2 origin, GuiThemeId theme) {
    const auto& cam = view.camera();
    const auto world = [&](ImVec2 p) { return cam.world({p.x-origin.x, p.y-origin.y}); };
    const auto& io = ImGui::GetIO();
    if (view.revision() != revision_) {
        revision_ = view.revision();
        region_ = {};
        search_.clear();
    }
    const auto selection = hit ? hit->object_key : std::string{};
    bool changed = !open_ && (selection != search_ || ImGui::IsItemClicked());
    search_ = selection;
    if (changed) region_ = {};
    if (!open_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(0) && !ImGui::IsKeyDown(ImGuiKey_Space))
        ImGui::GetWindowDrawList()->AddRect(io.MouseClickedPos[0], io.MousePos, ImGui::GetColorU32(ImGuiCol_Text));
    if (!open_ && ImGui::IsItemHovered() && ImGui::IsMouseReleased(0) &&
        io.MouseDragMaxDistanceSqr[0] >= io.MouseDragThreshold*io.MouseDragThreshold &&
        !ImGui::IsKeyDown(ImGuiKey_Space)) {
        changed = true;
        region_ = {};
        region_.add(world(io.MouseClickedPos[0]));
        region_.add(world(io.MousePos));
        view.clear_selection();
        hit.reset();
        search_.clear();
    }
    const bool opening = start(review);
    if (changed || opening) {
        const auto point = opening && radial_ ? world(anchor_) : cam.center;
        const bool on_marker = hit && hit->target.has_position &&
            norm(point - hit->target.position_um)*cam.scale <= 10;
        if (opening && radial_ && !on_marker && !region_.contains(point)) {
            region_ = {};
            hit.reset();
            view.pick({anchor_.x-origin.x, anchor_.y-origin.y});
        }
        choices_ = pcb_actions(view, hit ? &*hit : nullptr, point, region_);
    }
    if (!open_) return false;
    if (ImGui::IsKeyPressed(ImGuiKey_P, false) || ImGui::IsKeyPressed(ImGuiKey_I, false)) {
        focus_ = ImGui::IsKeyPressed(ImGuiKey_I, false);
        properties = focus_ || !properties;
        close(review);
        return false;
    }
    return draw(review, theme, [&](const Choice& c) { return copper(view.board(), c, base_); },
                [&] { review.overlay(view, {origin.x, origin.y}, theme); }, true);
}

void GuiCommandBar::sheet(GuiGhostReview& review, GuiSchematicEditor& e, const GuiSchematicCoach& coach,
                          Vec2 origin, GuiThemeId theme) {
    const auto scale = e.sheet().camera.scale;
    const bool opening = start(review);
    const auto marker = e.document().selection();
    if (opening || (!open_ && (marker != marker_ || (ImGui::IsItemHovered() && ImGui::IsMouseReleased(0))))) {
        marker_ = marker;
        const auto cursor = opening && radial_ ? (Vec2{anchor_.x, anchor_.y} - origin)*(1/scale) :
                                     Vec2{e.sheet().camera.center.x, e.sheet().camera.center.y};
        if (opening && radial_) e.click({cursor.x, cursor.y}, std::clamp(7/scale, .08, 1.25));
        choices_ = sheet_actions(e, coach, cursor);
    }
    if (!open_) return;
    draw(review, theme, [&](const Choice& c) {
        if (c.kind == Kind::Coach)
            return GhostEdit{GhostDomain::Schematic, base_,
                             e.prepare_coach(coach.intent, coach.advice.findings.at(c.index).patch.value())};
        auto copy = e;
        auto object = copy.objects().at(c.index);
        copy.selected_ = {object.id};
        if (c.kind == Kind::Stroke) {
            object.width = c.value.x;
            copy.edit(object);
        } else copy.move({c.value.x, c.value.y});
        return GhostEdit{GhostDomain::Schematic, base_, copy.document().files().begin()->second};
    }, [&] { review.sheet_overlay(origin, scale, theme); });
}

bool GuiCommandBar::draw(GuiGhostReview& review, GuiThemeId theme,
                         const std::function<GhostEdit(const Choice&)>& prepare,
                         const std::function<void()>& overlay, bool pcb_menu) {
    const auto& io = ImGui::GetIO();
    const auto owner = ImGui::GetID("##CanvasCommands");
    const auto key = [&](ImGuiKey k) {
        const bool pressed = ImGui::IsKeyPressed(k, ImGuiInputFlags_None, owner);
        ImGui::SetKeyOwner(k, owner, ImGuiInputFlags_LockThisFrame);
        return pressed;
    };
    if (key(ImGuiKey_Escape)) {
        close(review);
        return false;
    }
    auto* list = ImGui::GetWindowDrawList();
    const auto low = list->GetClipRectMin(), high = list->GetClipRectMax();
    const float em = ImGui::GetFontSize();
    const float wheel = radial_ ? 6*em : 0;
    const float w = std::min(high.x-low.x, wheel + 28*em), h = (pcb_menu ? 11.3f : 10.f)*em;
    if (w < wheel + 10*em || high.y-low.y < h) {
        list->AddText(low, ImGui::GetColorU32(ImGuiCol_Text), "Enlarge the canvas.");
        return false;
    }
    const float x = std::clamp(anchor_.x-wheel/2, low.x, high.x-w);
    const float y = std::clamp(anchor_.y-3*em, low.y, high.y-h);
    const ImVec2 center{x+wheel/2, y+3*em};
    const auto pal = theme == GuiThemeId::Dark ? ai_command_bar::dark : ai_command_bar::light;
    const auto text = rgb(pal.text), focus = rgb(pal.focus), bg = rgb(pal.fill);
    const auto n = choices_.size();
    const auto mouse = io.MousePos;
    std::optional<std::size_t> hover;
    const float dx = mouse.x-center.x, dy = mouse.y-center.y;
    const float radius = std::hypot(dx, dy);
    constexpr float sector = 2*IM_PI/3;
    if (ImGui::IsItemHovered()) {
        if (mouse.x >= x+wheel && mouse.x < x+w && mouse.y >= y && mouse.y < y+6*em)
            hover = static_cast<std::size_t>((mouse.y-y)/(2*em));
        if (radial_ && radius > .65f*em && radius < 2.8f*em)
            hover = static_cast<std::size_t>((std::atan2(dx,-dy) + 3.5f*sector)/sector)%3;
    }
    const bool click = ImGui::IsMouseClicked(0);
    if (click && (!hover || *hover >= n)) {
        close(review);
        return false;
    }
    if (hover && *hover < n && (click || io.MouseDelta.x || io.MouseDelta.y)) index_ = *hover;
    if (n) {
        if (key(ImGuiKey_UpArrow)) index_ = radial_ ? 0 : (index_+n-1)%n;
        if (key(ImGuiKey_DownArrow)) index_ = (index_+1)%n;
        if (key(ImGuiKey_Tab)) index_ = (index_+(io.KeyShift ? n-1 : 1))%n;
        if (key(ImGuiKey_LeftArrow)) index_ = radial_ ? n-1 : (index_+n-1)%n;
        if (key(ImGuiKey_RightArrow)) index_ = radial_ ? 1%n : (index_+1)%n;
        for (std::size_t i = 0; i < n; ++i)
            if (key(static_cast<ImGuiKey>(ImGuiKey_1 + i))) index_ = i;
    }
    if (n && !base_.empty() && shown_ != index_) {
        if (review.browsing()) review.reject();
        shown_ = index_;
        try {
            if (review.snapshot().sha256() != base_) throw std::invalid_argument("The selection is stale.");
            review.browse(prepare(choices_[index_]));
            error_.clear();
        } catch (const std::exception& e) {
            if (review.browsing()) review.reject();
            error_ = e.what();
        }
    }
    const auto* preview = review.browsing() ? review.preview() : nullptr;
    const bool enter = key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter) || click;
    if (preview && enter) {
        if (!preview->delta().complete) {
            review.configure();
            close(review);
            return false;
        }
        if (review.accept()) {
            close(review);
            return true;
        }
    }
    overlay();
    // Leave the centre of the wheel clear so the change stays visible at the cursor.
    list->AddRectFilled({x+wheel,y}, {x+w,y+h}, bg, .45f*em);
    list->AddRect({x+wheel,y}, {x+w,y+h}, focus, .45f*em);
    const auto line = [&](float left, float top, ImU32 color, const std::string& s) {
        list->PushClipRect({left,top}, {x+w-.3f*em,top+1.2f*em}, true);
        list->AddText({left,top}, color, s.c_str());
        list->PopClipRect();
    };
    for (std::size_t i = 0; i < n; ++i) {
        const float top = y + static_cast<float>(i)*2*em;
        const auto number = to_string(i+1);
        const auto color = i == index_ ? focus : text;
        if (i == index_)
            list->AddRect({x+wheel+.2f*em,top+.15f*em}, {x+w-.2f*em,top+1.85f*em}, focus, .3f*em, 0, .13f*em);
        line(x+wheel+.5f*em, top+.5f*em, color, number + "  " + choices_[i].label);
        if (radial_) {
            const float angle = -IM_PI/2 + static_cast<float>(i)*sector;
            const auto arc = [&](float r, ImU32 ink, float thickness) {
                list->PathArcTo(center, r*em, angle-sector/2+.04f, angle+sector/2-.04f);
                list->PathStroke(ink, 0, thickness*em);
            };
            arc(1.725f, focus, 2.15f);
            if (i != index_) arc(1.725f, bg, 1.94f);
            list->AddText({center.x + (1.75f*std::cos(angle)-.25f)*em, center.y + (1.75f*std::sin(angle)-.5f)*em},
                          i == index_ ? bg : text, number.c_str());
        }
    }
    std::string state = error_.empty() ? "No editable object." : error_;
    if (preview) {
        const auto& d = preview->delta();
        state = review.message();
        if (d.complete) {
            line(x+wheel+.5f*em, y+6.1f*em, text, "DRC " + to_string(d.drc_before) + " -> " + to_string(d.drc_after) +
                 "    ERC " + to_string(d.erc_before) + " -> " + to_string(d.erc_after));
            std::ostringstream reading;
            reading.imbue(std::locale::classic());
            reading << std::showpos << "HPWL " << (d.after.at("hpwl_um")-d.before.at("hpwl_um"))/1000
                    << " mm    Peak " << d.thermal_delta_c << " C";
            line(x+wheel+.5f*em, y+7.3f*em, text, reading.str());
            if (preview->can_accept() && state.empty()) state = "Enter  Apply     Tab  Next     Esc  Close";
        } else {
            line(x+wheel+.5f*em, y+6.1f*em, text, "Unverified edit");
            state = "Enter  Set project inputs     Esc  Close";
        }
    }
    line(x+wheel+.5f*em, y+8.6f*em, focus, state);
    if (pcb_menu) line(x+wheel+.5f*em, y+9.9f*em, text, "P  Properties     I  Focus inspector");
    return false;
}
} // namespace kr
